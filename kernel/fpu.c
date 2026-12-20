#include "fpu.h"

#define CPUID_LEAF_FEATURES 1U
#define CPUID_FPU    (1U << 0)
#define CPUID_FXSR   (1U << 24)
#define CPUID_SSE    (1U << 25)
#define CPUID_SSE2   (1U << 26)
#define FPU_STATE_COOKIE 0x46505531U
#define FPU_DEFAULT_FCW 0x037fU
#define FPU_DEFAULT_MXCSR 0x00001f80U

struct fpu_fxsave_image {
    uint16_t fcw;
    uint16_t fsw;
    uint8_t ftw;
    uint8_t reserved0;
    uint16_t fop;
    uint64_t fip;
    uint64_t fdp;
    uint32_t mxcsr;
    uint32_t mxcsr_mask;
    uint8_t st_space[128];
    uint8_t xmm_space[256];
    uint8_t reserved1[96];
} __attribute__((packed, aligned(ZEROOS_FPU_STATE_ALIGNMENT)));

_Static_assert(sizeof(struct fpu_fxsave_image)==ZEROOS_FPU_STATE_BYTES,
               "FXSAVE64 image must be exactly 512 bytes");
_Static_assert(__builtin_offsetof(struct fpu_fxsave_image,mxcsr)==24,
               "FXSAVE64 MXCSR offset must match the architectural layout");
_Static_assert(__builtin_offsetof(struct fpu_fxsave_image,xmm_space)==160,
               "FXSAVE64 XMM offset must match the architectural layout");

static struct fpu_fxsave_image default_image
    __attribute__((aligned(ZEROOS_FPU_STATE_ALIGNMENT)))={
        .fcw=FPU_DEFAULT_FCW,
        .mxcsr=FPU_DEFAULT_MXCSR,
    };
static volatile uint32_t fpu_ready;

static int fpu_cpu_has_legacy_state(void) {
    uint32_t eax,ebx,ecx,edx;
    eax=CPUID_LEAF_FEATURES;
    ecx=0;
    __asm__ volatile("cpuid"
                     : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx)
                     :
                     : "memory");
    return (edx&(CPUID_FPU|CPUID_FXSR|CPUID_SSE|CPUID_SSE2))==
           (CPUID_FPU|CPUID_FXSR|CPUID_SSE|CPUID_SSE2);
}

int fpu_system_init(void) {
    if (!fpu_cpu_has_legacy_state())
        return -1;

    /* Publish the immutable reset image before any AP can be started. */
    __atomic_store_n(&fpu_ready,1U,__ATOMIC_RELEASE);
    if (fpu_cpu_init()!=0) {
        __atomic_store_n(&fpu_ready,0U,__ATOMIC_RELEASE);
        return -1;
    }
    return 0;
}

__attribute__((noinline))
int fpu_cpu_init(void) {
    if (!__atomic_load_n(&fpu_ready,__ATOMIC_ACQUIRE) ||
        !fpu_cpu_has_legacy_state())
        return -1;

    /* CR0/CR4 are prepared by the BSP and AP trampoline before this point.
     * Start each logical processor from the same clean architectural state. */
    __asm__ volatile("fxrstor64 %0" : : "m"(default_image) : "memory");
    return 0;
}

int fpu_state_valid(const struct fpu_state *state) {
    return state &&
           (((uintptr_t)state&(ZEROOS_FPU_STATE_ALIGNMENT-1U))==0) &&
           state->cookie==FPU_STATE_COOKIE && state->reserved==0;
}

int fpu_state_reset(struct fpu_state *state) {
    if (!state || !__atomic_load_n(&fpu_ready,__ATOMIC_ACQUIRE) ||
        (((uintptr_t)state&(ZEROOS_FPU_STATE_ALIGNMENT-1U))!=0))
        return -1;

    for (uint32_t i=0;i<ZEROOS_FPU_STATE_BYTES;++i)
        state->bytes[i]=((const uint8_t *)&default_image)[i];
    state->reserved=0;
    __atomic_store_n(&state->cookie,FPU_STATE_COOKIE,__ATOMIC_RELEASE);
    return 0;
}

void fpu_state_clear(struct fpu_state *state) {
    if (!state || (((uintptr_t)state&(ZEROOS_FPU_STATE_ALIGNMENT-1U))!=0))
        return;

    volatile uint8_t *bytes=state->bytes;
    for (uint32_t i=0;i<ZEROOS_FPU_STATE_BYTES;++i)
        bytes[i]=0;
    state->reserved=0;
    __atomic_store_n(&state->cookie,0U,__ATOMIC_RELEASE);
}

__attribute__((noinline))
int fpu_task_switch(struct fpu_state *outgoing,
                    const struct fpu_state *incoming) {
    if (!__atomic_load_n(&fpu_ready,__ATOMIC_ACQUIRE) ||
        !fpu_state_valid(outgoing) || !fpu_state_valid(incoming))
        return -1;
    if (outgoing==incoming)
        return 0;

    /* The kernel is otherwise compiled general-register-only. These two
     * instructions are the sole production-kernel ownership boundary for
     * x87/MMX/SSE state; callers keep interrupts disabled across the pair. */
    __asm__ volatile("fxsave64 %0" : "=m"(outgoing->bytes) : : "memory");
    __asm__ volatile("fxrstor64 %0" : : "m"(incoming->bytes) : "memory");
    return 0;
}
