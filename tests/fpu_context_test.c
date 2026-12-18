#include "fpu.h"
#include <stdio.h>
#include <string.h>

static uint64_t read_xmm0(void) {
    uint64_t value;
    __asm__ volatile("movq %%xmm0,%0" : "=r"(value) : : "memory");
    return value;
}

static void write_xmm0(uint64_t value) {
    __asm__ volatile("movq %0,%%xmm0" : : "r"(value) : "memory");
}

static uint16_t read_x87_control(void) {
    uint16_t value;
    __asm__ volatile("fnstcw %0" : "=m"(value) : : "memory");
    return value;
}

static void write_x87_control(uint16_t value) {
    __asm__ volatile("fldcw %0" : : "m"(value) : "memory");
}

static uint32_t read_mxcsr(void) {
    uint32_t value;
    __asm__ volatile("stmxcsr %0" : "=m"(value) : : "memory");
    return value;
}

static void write_mxcsr(uint32_t value) {
    __asm__ volatile("ldmxcsr %0" : : "m"(value) : "memory");
}

static void push_x87_integer(int64_t value) {
    __asm__ volatile("fildq %0" : : "m"(value) : "memory");
}

static int64_t pop_x87_integer(void) {
    int64_t value;
    __asm__ volatile("fistpq %0" : "=m"(value) : : "memory");
    return value;
}

#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fprintf(stderr,"FAIL: %s\n",message); \
        ++failures; \
    } \
} while (0)

int main(void) {
    struct fpu_state task_a;
    struct fpu_state task_b;
    uint8_t unaligned_storage[sizeof(struct fpu_state)+16U];
    const uint64_t xmm_a=0x0123456789abcdefULL;
    const uint64_t xmm_b=0xfedcba9876543210ULL;
    const int64_t x87_a=1234567;
    const int64_t x87_b=-7654321;
    const uint16_t cw_default=0x037fU;
    const uint16_t cw_a=0x077fU;
    const uint16_t cw_b=0x0b7fU;
    const uint32_t mxcsr_default=0x00001f80U;
    const uint32_t mxcsr_a=0x00003f80U;
    const uint32_t mxcsr_b=0x00005f80U;
    int failures=0;

    CHECK(fpu_system_init()==0,"host must expose the required x87/FXSR/SSE2 baseline");
    CHECK(fpu_state_reset(&task_a)==0,"initialize task A state");
    CHECK(fpu_state_reset(&task_b)==0,"initialize task B state");
    CHECK(fpu_state_valid(&task_a),"task A state cookie/alignment");
    CHECK(fpu_state_valid(&task_b),"task B state cookie/alignment");
    CHECK((uintptr_t)task_a.bytes%ZEROOS_FPU_STATE_ALIGNMENT==0,
          "FXSAVE image alignment");
    CHECK(fpu_state_reset((struct fpu_state *)(void *)(unaligned_storage+1U))==-1,
          "reject unaligned FXSAVE image");

    CHECK(read_xmm0()==0,"CPU starts from cleared XMM state");
    CHECK(read_x87_control()==cw_default,"CPU starts from the architectural x87 control word");
    CHECK(read_mxcsr()==mxcsr_default,"CPU starts from the architectural SSE control state");

    /* Suspend task A with live XMM, x87 stack, and control-word state. */
    write_xmm0(xmm_a);
    write_x87_control(cw_a);
    write_mxcsr(mxcsr_a);
    push_x87_integer(x87_a);
    CHECK(fpu_task_switch(&task_a,&task_b)==0,"switch A -> B");
    CHECK(read_xmm0()==0,"new task receives clean XMM state");
    CHECK(read_x87_control()==cw_default,"new task receives default x87 control state");
    CHECK(read_mxcsr()==mxcsr_default,"new task receives default SSE control state");

    /* Give task B distinct state and prove the saved A image remains isolated. */
    write_xmm0(xmm_b);
    write_x87_control(cw_b);
    write_mxcsr(mxcsr_b);
    push_x87_integer(x87_b);
    CHECK(fpu_task_switch(&task_b,&task_a)==0,"switch B -> A");
    CHECK(read_xmm0()==xmm_a,"restore task A XMM register");
    CHECK(read_x87_control()==cw_a,"restore task A x87 control word");
    CHECK(read_mxcsr()==mxcsr_a,"restore task A SSE control state");
    CHECK(pop_x87_integer()==x87_a,"restore task A x87 data stack");
    push_x87_integer(x87_a);

    CHECK(fpu_task_switch(&task_a,&task_b)==0,"switch A -> B");
    CHECK(read_xmm0()==xmm_b,"restore task B XMM register");
    CHECK(read_x87_control()==cw_b,"restore task B x87 control word");
    CHECK(read_mxcsr()==mxcsr_b,"restore task B SSE control state");
    CHECK(pop_x87_integer()==x87_b,"restore task B x87 data stack");

    fpu_state_clear(&task_a);
    CHECK(!fpu_state_valid(&task_a),"cleared state cannot be restored");
    CHECK(fpu_task_switch(&task_a,&task_b)==-1,
          "reject stale/corrupt saved state before FXRSTOR");
    CHECK(fpu_state_reset(&task_a)==0,"reset a reused task slot");
    CHECK(fpu_state_valid(&task_a),"reused task state is valid");

    if (failures==0)
        puts("fpu-context-test: PASS (alignment, clean init, x87, XMM, MXCSR, isolation, reset)");
    return failures ? 1 : 0;
}
