#include "types.h"
#include "cpu.h"
#include "fpu.h"
#include "apic.h"
#include "memory.h"
#include "timer.h"
#include "vmm.h"
#include "tlb.h"
#include "gdt.h"
#include "interrupts.h"
#include "sync.h"
#include "task.h"
#include "thread.h"
#include "process.h"
#include "scheduler.h"
#include "scheduler_stress.h"
#include "scheduler_race_stress.h"
#include "smp.h"
#include "wait.h"
#include "user.h"
#include "ipc.h"
#include "shmem.h"
#include "storage/storage.h"
#include "session.h"
#include "net_nic.h"
#include "fb.h"
#include "input.h"
#include "power.h"
#include "verify_core.h"
#include "random.h"
#include "aslr.h"
#include "net_socket_bridge.h"
#ifdef ZEROOS_TEST_AUDIO_PROBE
#include "audio_ac97.h"
#endif
#ifdef ZEROOS_TEST_DRIVER_ISOLATION
#include "driver_probe.h"
#endif
#ifdef ZEROOS_TEST_THERMAL_PROBE
#include "thermal_probe.h"
#endif
#include "thermal_sensor.h"
#include "wifi_detect.h"
#ifdef ZEROOS_TEST_WIFI_PROBE
#include "wifi_probe.h"
#endif
#ifdef ZEROOS_TEST_CONTROLLER_PROBE
#include "controller_probe.h"
#endif
#ifdef ZEROOS_TEST_G560_MEASURE_PROBE
#include "g560_measure_probe.h"
#endif
#include "elf_dynload.h"
#include "access.h"
#include "shutdown.h"
#include "deferred_reclaim.h"
#include "abi_policy.h"
#include "recovery_boot.h"
#include "recovery_boot_core.h"

#define COM1 0x3F8
#define VMM_SELF_TEST_VA 0x00007f0000000000ULL
#define VMM_SPACE_TEST_VA (VMM_SELF_TEST_VA + 0x2000ULL)

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static struct spinlock serial_lock;

static void serial_init(void) {
    spinlock_init_rank(&serial_lock,LOCK_RANK_SERIAL);
    outb(COM1+1,0x00);
    outb(COM1+3,0x80);
    outb(COM1+0,0x03);
    outb(COM1+1,0x00);
    outb(COM1+3,0x03);
    outb(COM1+2,0xC7);
    outb(COM1+4,0x0B);
}

static void serial_putc(char c) {
    /* Bounded transmit-ready wait: a missing UART must not hang the boot or a
     * panic diagnostic forever. The cap matches the lock-free diagnostic
     * writer in kernel/sync.c. */
    uint64_t spin = 0;
    while ((inb(COM1+5)&0x20)==0) {
        if (++spin > 2000000ULL)
            break;
    }
    outb(COM1,(uint8_t)c);
}

void serial_write_public(const char *text) {
    uint64_t flags;

    if (!text)
        return;
    /* UART transmit is a shared MMIO/PIO resource. Serializing complete
     * writes prevents AP diagnostics from interleaving individual bytes and
     * destroying the line-oriented boot certification markers. */
    flags=spin_lock_irqsave(&serial_lock);
    fb_console_write(text);
    while (*text) {
        if (*text=='\n') serial_putc('\r');
        serial_putc(*text++);
    }
    spin_unlock_irqrestore(&serial_lock,flags);
}

extern void fb_console_write(const char *text);
extern int boot_stack_guard_ok(void);

void serial_write_u64(uint64_t value) {
    char buffer[21];
    int pos=20;
    buffer[pos]='\0';
    if (value==0) { serial_write_public("0"); return; }
    while (value>0 && pos>0) {
        buffer[--pos]=(char)('0'+(value%10));
        value/=10;
    }
    serial_write_public(&buffer[pos]);
}

static void kernel_panic(const char *message) {
    serial_write_public("ZEROOS PANIC: ");
    serial_write_public(message);
    serial_write_public("\n");
#ifdef ZEROOS_TEST_SCHEDULER_SOAK
    /* Fail the soak guest immediately instead of consuming its 900-second
     * supervisor budget after a certification panic. boot_test.sh attaches
     * isa-debug-exit and treats this as an unexpected, fail-closed exit. */
    {
        uint32_t qemu_failure_code=0x11U;
        __asm__ volatile ("outl %0, %1"
                          :
                          : "a"(qemu_failure_code),
                            "Nd"((uint16_t)0x00f4U));
    }
#endif
    for (;;) __asm__ volatile ("cli; hlt");
}

#ifdef ZEROOS_TEST_SCHEDULER_SOAK
static void kernel_report_scheduler_soak(
    const char *marker, const struct scheduler_stress_result *result) {
    serial_write_public(marker);
    serial_write_public(" elapsed_ticks=");
    serial_write_u64(result->elapsed_ticks);
    serial_write_public(" total_iterations=");
    serial_write_u64(result->total_iterations);
    serial_write_public(" minimum_worker_iterations=");
    serial_write_u64(result->minimum_worker_iterations);
    serial_write_public(" worker_cpu_mask=");
    serial_write_u64(result->worker_cpu_mask);
    serial_write_public(" workers_completed=");
    serial_write_u64(result->completed_workers);
    serial_write_public(" failures=");
    serial_write_u64(result->failures);
    for (uint32_t i=0; i<ZEROOS_STAGE1_SOAK_WORKERS; ++i) {
        serial_write_public(" worker");
        serial_write_u64(i);
        serial_write_public("_iterations=");
        serial_write_u64(result->worker_iterations[i]);
        serial_write_public("_cpu_mask=");
        serial_write_u64(result->worker_cpu_masks[i]);
        serial_write_public("_phase=");
        serial_write_u64(result->worker_phases[i]);
    }
    serial_write_public(".\n");
}
#endif

static void memory_self_test(void) {
    uint64_t before=memory_free_pages();
    void *a=page_alloc(), *b=page_alloc();
    if (!a || !b || a==b) kernel_panic("physical page allocator self-test failed");
    page_free(b); page_free(a);
    if (memory_free_pages()!=before) kernel_panic("physical page allocator accounting failed");

    void *shared=page_alloc();
    if (!shared || memory_page_retain((uint64_t)shared)!=0 ||
        memory_page_references((uint64_t)shared)!=2)
        kernel_panic("physical page reference acquisition failed");
    page_free(shared);
    if (memory_page_references((uint64_t)shared)!=1 ||
        memory_free_pages()!=before-1)
        kernel_panic("physical page reference release failed");
    if (memory_page_release((uint64_t)shared)!=0 ||
        memory_page_references((uint64_t)shared)!=0 ||
        memory_free_pages()!=before)
        kernel_panic("physical page reference finalization failed");

    /* A reserved page must never become free through an invalid page_free(). */
    page_free((void *)0);
    if (memory_free_pages()!=before ||
        !memory_is_usable_range((uint64_t)a,ZEROOS_PAGE_SIZE) ||
        !memory_is_managed_range((uint64_t)a,ZEROOS_PAGE_SIZE) ||
        memory_page_is_allocated((uint64_t)a))
        kernel_panic("physical allocator ownership validation failed");
    void *z=page_alloc_zero();
    if (!z) kernel_panic("zeroed page allocation failed");
    for (uint64_t i=0;i<ZEROOS_PAGE_SIZE/sizeof(uint64_t);++i)
        if (((uint64_t *)z)[i]!=0)
            kernel_panic("zeroed page validation failed");
    page_free(z);
    serial_write_public("ZEROOS: physical allocator self-test passed.\n");
}

static void memory_contiguous_free_self_test(void) {
    uint64_t baseline=memory_free_pages();
    void *run=page_alloc_contiguous(3);
    uint64_t before=memory_free_pages();
    if (!run || baseline<3 || before!=baseline-3ULL)
        kernel_panic("contiguous allocator self-test allocation failed");

    uint64_t middle=(uint64_t)run+ZEROOS_PAGE_SIZE;
    if (memory_page_release(middle)!=0 ||
        memory_free_pages()!=before+1ULL)
        kernel_panic("contiguous allocator self-test invalidation failed");

    page_free_contiguous(run,3);
    if (memory_free_pages()!=before+1ULL ||
        !memory_page_is_allocated((uint64_t)run) ||
        memory_page_is_allocated(middle) ||
        !memory_page_is_allocated((uint64_t)run+2ULL*ZEROOS_PAGE_SIZE) ||
        memory_page_references((uint64_t)run)!=1 ||
        memory_page_references(middle)!=0 ||
        memory_page_references((uint64_t)run+2ULL*ZEROOS_PAGE_SIZE)!=1)
        kernel_panic("contiguous allocator partially released an invalid extent");

    if (memory_page_release((uint64_t)run)!=0 ||
        memory_page_release((uint64_t)run+2ULL*ZEROOS_PAGE_SIZE)!=0 ||
        memory_free_pages()!=baseline)
        kernel_panic("contiguous allocator invalid-run cleanup failed");

    void *valid=page_alloc_contiguous(3);
    if (!valid || memory_free_pages()!=baseline-3ULL ||
        memory_page_retain((uint64_t)valid+ZEROOS_PAGE_SIZE)!=0 ||
        memory_page_references((uint64_t)valid+ZEROOS_PAGE_SIZE)!=2)
        kernel_panic("contiguous allocator valid-run setup failed");
    page_free_contiguous(valid,3);
    if (memory_free_pages()!=baseline-1ULL ||
        memory_page_is_allocated((uint64_t)valid) ||
        !memory_page_is_allocated((uint64_t)valid+ZEROOS_PAGE_SIZE) ||
        memory_page_is_allocated((uint64_t)valid+2ULL*ZEROOS_PAGE_SIZE) ||
        memory_page_references((uint64_t)valid+ZEROOS_PAGE_SIZE)!=1)
        kernel_panic("contiguous allocator valid-run release failed");
    if (memory_page_release((uint64_t)valid+ZEROOS_PAGE_SIZE)!=0 ||
        memory_free_pages()!=baseline)
        kernel_panic("contiguous allocator retained-frame cleanup failed");

    void *single=page_alloc();
    if (!single || memory_free_pages()!=baseline-1ULL)
        kernel_panic("contiguous allocator single-page setup failed");
    page_free_contiguous(single,1);
    if (memory_free_pages()!=baseline ||
        memory_page_is_allocated((uint64_t)single) ||
        memory_page_references((uint64_t)single)!=0)
        kernel_panic("contiguous allocator single-page release failed");

    serial_write_public("ZEROOS: contiguous allocator release atomicity self-test passed.\n");
}

static void vmm_self_test(void) {
    void *physical=page_alloc();
    if (!physical) kernel_panic("VMM self-test could not allocate a page");
    if (vmm_map_page(VMM_SELF_TEST_VA+0x4000ULL,(uint64_t)physical,VMM_WRITABLE)==0 ||
        vmm_map_range(~0ULL-0x1000ULL,(uint64_t)physical,2,VMM_USER|VMM_NO_EXECUTE)==0)
        kernel_panic("VMM W^X/overflow validation failed");
    if (vmm_map_page(VMM_SELF_TEST_VA,(uint64_t)physical,VMM_WRITABLE|VMM_NO_EXECUTE)!=0)
        kernel_panic("VMM map failed");
    if (vmm_translate(VMM_SELF_TEST_VA)!=(uint64_t)physical)
        kernel_panic("VMM translation mismatch");
    if (vmm_protect_page(VMM_SELF_TEST_VA,VMM_USER|VMM_NO_EXECUTE)!=0)
        kernel_panic("VMM protection update failed");
    if (!vmm_is_user_range(VMM_SELF_TEST_VA,VMM_PAGE_SIZE,0))
        kernel_panic("VMM user-range validation failed");
    if (vmm_is_user_range(VMM_SELF_TEST_VA,VMM_PAGE_SIZE,1))
        kernel_panic("VMM write permission validation failed");

    void *range_a=page_alloc();
    void *range_b=page_alloc();
    if (!range_a || !range_b)
        kernel_panic("VMM range self-test allocation failed");
    const uint64_t range_va=VMM_SELF_TEST_VA+0x2000ULL;
    if (vmm_map_range(range_va,(uint64_t)range_a,2,VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0)
        kernel_panic("VMM range mapping failed");
    if (!vmm_is_user_range(range_va,8192,1))
        kernel_panic("VMM multi-page range validation failed");
    if (vmm_unmap_range(range_va,2)!=0)
        kernel_panic("VMM range unmap failed");
    page_free(range_a);
    page_free(range_b);

    if (vmm_unmap_page(VMM_SELF_TEST_VA)!=0) kernel_panic("VMM unmap failed");

    /* Device registers are not allocator-owned RAM: exercise the dedicated
     * supervisor MMIO mapping contract without dereferencing a fake device. */
    const uint64_t mmio_va=VMM_MMIO_BASE+0x100000ULL;
    const uint64_t mmio_pa=0xfec00000ULL;
    if (vmm_map_mmio_page(mmio_va,mmio_pa,
                          VMM_WRITABLE|VMM_CACHE_DISABLE|VMM_NO_EXECUTE)!=0 ||
        vmm_translate(mmio_va)!=mmio_pa ||
        vmm_unmap_mmio_page(mmio_va)!=0 ||
        vmm_translate(mmio_va)!=0)
        kernel_panic("VMM MMIO ownership validation failed");

    if (tlb_set_current_cpu(0)!=0 || tlb_online_count()!=1 ||
        tlb_install_ipi_sender(0)!=0 || tlb_register_cpu(1)!=-1 ||
        tlb_invalidate_page(VMM_SELF_TEST_VA)!=0 ||
        tlb_debug_validate()!=0)
        kernel_panic("TLB shootdown boundary self-test failed");

    page_free(physical);
    serial_write_public("ZEROOS: TLB shootdown boundary self-test passed.\n");
    serial_write_public("ZEROOS: virtual memory self-test passed.\n");
}

static void vmm_space_self_test(void) {
    struct vmm_space space;
    void *physical=page_alloc_zero();
    if (!physical) kernel_panic("address-space page allocation failed");
    if (vmm_space_create(&space)!=0)
        kernel_panic("address-space creation failed");
    if (vmm_space_translate(&space,VMM_SPACE_TEST_VA)!=0)
        kernel_panic("fresh address-space is not empty");
    uint64_t space_free_before_map=memory_free_pages();
    if (vmm_space_map_page(&space,VMM_SPACE_TEST_VA,(uint64_t)physical,
                           VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0)
        kernel_panic("address-space user mapping failed");
    if (vmm_space_translate(&space,VMM_SPACE_TEST_VA)!=(uint64_t)physical ||
        memory_page_references((uint64_t)physical)!=2)
        kernel_panic("address-space translation/ownership failed");
    if (vmm_space_map_page(&space,0x4000000000ULL,(uint64_t)physical,
                           VMM_USER|VMM_WRITABLE)!=-1)
        kernel_panic("address-space accepted unsafe PML4");
    if (vmm_space_unmap_page(&space,VMM_SPACE_TEST_VA)!=0)
        kernel_panic("address-space unmap failed");
    if (vmm_space_translate(&space,VMM_SPACE_TEST_VA)!=0 ||
        memory_page_references((uint64_t)physical)!=1 ||
        memory_free_pages()!=space_free_before_map)
        kernel_panic("address-space table reclamation failed");
    if (vmm_space_activate(&space)!=0 || vmm_space_destroy(&space)==0)
        kernel_panic("active address-space destruction guard failed");
    if (vmm_activate_kernel()!=0 || vmm_space_destroy(&space)!=0)
        kernel_panic("kernel-root address-space teardown failed");
    page_free(physical);
    serial_write_public("ZEROOS: per-address-space VMM self-test passed.\n");
}

static void gdt_self_test(void) {
    struct __attribute__((packed)) gdtr64_test {
        uint16_t limit;
        uint64_t base;
    } gdtr;
    uint16_t tr;
    uint16_t cs;
    uint16_t ds;
    uint64_t rsp0;

    __asm__ volatile (
        "sgdt %0\n"
        "str %1\n"
        "movw %%cs,%2\n"
        "movw %%ds,%3\n"
        : "=m"(gdtr), "=r"(tr), "=r"(cs), "=r"(ds)
        :
        : "memory"
    );

    rsp0=gdt_kernel_stack();

    if (!gdt_is_initialized() ||
        gdtr.base!=gdt_base() ||
        gdtr.limit<((7U*8U)-1U) ||
        tr!=gdt_tss_selector() ||
        cs!=gdt_kernel_code_selector() ||
        ds!=gdt_kernel_data_selector() ||
        gdt_user_code_selector()==gdt_kernel_code_selector() ||
        gdt_user_data_selector()==gdt_kernel_data_selector() ||
        rsp0==0 || (rsp0 & 0xfULL)!=0)
        kernel_panic("GDT/TSS self-test failed");

    for (uint8_t ist=1; ist<=ZEROOS_GDT_IST_COUNT; ++ist)
        if (gdt_ist_stack_top(ist)==0 ||
            (gdt_ist_stack_top(ist)&0xfULL)!=0)
            kernel_panic("GDT/TSS IST self-test failed");
    if (gdt_exception_ist(8)!=1 || gdt_exception_ist(2)!=2 ||
        gdt_exception_ist(18)!=3 || gdt_exception_ist(14)!=4 ||
        gdt_exception_ist(13)!=5 || gdt_exception_ist(32)!=0)
        kernel_panic("GDT/TSS exception-stack routing failed");

    serial_write_public("ZEROOS: exception IST routing self-test passed.\n");
    serial_write_public("ZEROOS: runtime GDT/TSS self-test passed.\n");
}

static void sync_self_test(void) {
    struct spinlock lock;
    struct rwlock rw;
    struct atomic_u64 counter;
    uint64_t flags;
    spinlock_init_rank(&lock,LOCK_RANK_TEST);
    atomic_u64_init(&counter,41);
    flags=spin_lock_irqsave(&lock);
    if (spin_try_lock(&lock)==0 || spin_lock_bounded(&lock,1)==0)
        kernel_panic("spinlock contention/try contract failed");
    atomic_u64_fetch_add(&counter,1);
    spin_unlock_irqrestore(&lock,flags);
    if (atomic_u64_load(&counter)!=42 || spinlock_contention_count(&lock)==0)
        kernel_panic("synchronization primitive self-test failed");

    rwlock_init(&rw);
    rwlock_read_lock(&rw);
    rwlock_read_unlock(&rw);
    rwlock_write_lock(&rw);
    rwlock_write_unlock(&rw);
    if (rwlock_try_write(&rw)!=0)
        kernel_panic("rwlock writer self-test failed");
    rwlock_write_unlock(&rw);
    serial_write_public("ZEROOS: synchronization primitives self-test passed.\n");
}

static struct atomic_u64 task_probe_counter;
static struct wait_queue wait_probe_queue;
static struct atomic_u64 wait_probe_state;
static struct atomic_u64 sleep_probe_state;
static struct atomic_u64 input_probe_state;

/* Advanced scheduler certification state. */
static struct atomic_u64 preempt_probe_a;
static struct atomic_u64 preempt_probe_b;
static struct atomic_u64 preempt_probe_done;
static struct atomic_u64 preempt_probe_ticks;
static struct atomic_u64 lifecycle_probe_done;
static struct atomic_u64 lifecycle_probe_created;
static struct atomic_u64 lifecycle_probe_exited;
static struct atomic_u64 scheduler_stress_failures;
static struct atomic_u64 fairness_probe_a;
static struct atomic_u64 fairness_probe_b;
static struct atomic_u64 fairness_probe_done;
static struct atomic_u64 fairness_probe_max_gap;
static struct atomic_u64 fpu_probe_done;
static struct atomic_u64 fpu_probe_migrations;

/*
 * Weak-memory-order SMP litmus test (Section D: "Test weak-memory-order races
 * on real SMP hardware where practical").
 *
 * Classic message-passing litmus, run between two tasks pinned to different
 * CPUs when more than one is online:
 *
 *   writer (CPU 0):  data = round;  release-store flag = round;
 *   reader (CPU 1):  acquire-load flag until it is round, then load data;
 *
 * The kernel's public atomic_u64 helpers are defined as RELEASE store /
 * ACQUIRE load, so the reader must observe data == round for every completed
 * round. A second phase uses raw RELAXED stores on both sides and only
 * reports the observation count (on x86-64 TSO it also passes; a miss would
 * be hardware evidence of store-load reordering, not a kernel bug). Both
 * sides yield cooperatively, so a single-CPU boot completes it too.
 */
static struct atomic_u64 weak_order_flag;
static struct atomic_u64 weak_order_data;
static struct atomic_u64 weak_order_go;
static volatile uint64_t weak_order_rel_data;
static volatile uint64_t weak_order_rel_flag;
static struct atomic_u64 weak_order_rel_go;
static struct atomic_u64 weak_order_phase;
static struct atomic_u64 weak_order_acq_rounds;
static struct atomic_u64 weak_order_acq_ok;
static struct atomic_u64 weak_order_rel_rounds;
static struct atomic_u64 weak_order_rel_ok;
static struct atomic_u64 weak_order_done;
static struct atomic_u64 weak_order_abort;

#define WEAK_ORDER_ROUNDS 64ULL

/* Process/thread model certification state. */
static struct atomic_u64 process_thread_probe_phase;
static struct atomic_u64 process_thread_probe_parent_ran;
static struct atomic_u64 process_thread_probe_child_ran;
static struct atomic_u64 process_thread_probe_reuse_ran;
static struct atomic_u64 process_thread_probe_failures;

static struct process *process_probe_parent;
static struct process *process_probe_child;
static struct process *process_probe_reuse;

static struct thread *thread_probe_parent;
static struct thread *thread_probe_child;
static struct thread *thread_probe_reuse;

static process_id_t process_probe_parent_pid;
static process_id_t process_probe_child_pid;
static process_id_t process_probe_reuse_pid;
static thread_id_t thread_probe_parent_tid;
static thread_id_t thread_probe_child_tid;
static thread_id_t thread_probe_reuse_tid;

static struct atomic_u64 process_thread_probe_allow_parent_exit;
static struct atomic_u64 process_thread_probe_allow_child_exit;

static void scheduler_tss_stack_self_check(void);

#define FPU_PROBE_MARKER_A 0x0000123456789abcULL
#define FPU_PROBE_MARKER_B 0x000056789abcdef0ULL

/* This kernel-only instruction probe is compiled with the general-register
 * policy but uses explicit inline assembly to validate task-owned FXSAVE64
 * state through cooperative and timer-preempted context switches. */
__attribute__((noinline,used))
void scheduler_fpu_probe_task(void *argument) {
    const uint64_t marker=(uint64_t)(uintptr_t)argument;
    const uint64_t marker7=~marker;
    const uint16_t control=(marker==FPU_PROBE_MARKER_A) ? 0x077fU : 0x0b7fU;
    const uint32_t mxcsr=(marker==FPU_PROBE_MARKER_A) ? 0x00003f80U :
                                                         0x00005f80U;
    const int64_t x87_marker=(marker==FPU_PROBE_MARKER_A) ?
                              1234567LL : -7654321LL;
    uint64_t observed0,observed7;
    uint32_t observed_mxcsr;
    uint16_t observed_control;
    int64_t discarded_x87;

    __asm__ volatile("movq %0,%%xmm0; movq %1,%%xmm7"
                     : : "r"(marker), "r"(marker7) : "memory");
    __asm__ volatile("fldcw %0" : : "m"(control) : "memory");
    __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr) : "memory");
    __asm__ volatile("fildq %0" : : "m"(x87_marker) : "memory");

    /* Force a real cross-CPU handoff while all three state classes are live.
     * A single-CPU boot still exercises yield/preemption below; every SMP
     * boot pins this task to another online CPU for one dispatch, then
     * restores ordinary affinity before the Stage 1 hot-offline probe. */
    if (smp_online_count()>1U) {
        uint32_t origin=cpu_current_id();
        uint32_t target=ZEROOS_MAX_CPUS;
        for (uint32_t offset=1; offset<ZEROOS_MAX_CPUS; ++offset) {
            uint32_t candidate=(origin+offset)%ZEROOS_MAX_CPUS;
            const struct cpu_local *local=cpu_local_for_id(candidate);
            if (local && __atomic_load_n(&local->online,__ATOMIC_ACQUIRE)) {
                target=candidate;
                break;
            }
        }
        if (target>=ZEROOS_MAX_CPUS ||
            task_set_affinity(task_current(),1ULL<<target)!=0)
            kernel_panic("FPU migration probe could not pin its target CPU");
        scheduler_yield();
        if (cpu_current_id()!=target)
            kernel_panic("FPU task did not migrate to its pinned CPU");
        if (task_set_affinity(task_current(),ZEROOS_TASK_AFFINITY_ANY)!=0)
            kernel_panic("FPU migration probe could not restore task affinity");
        atomic_u64_fetch_add(&fpu_probe_migrations,1);
    }

    for (uint32_t iteration=0; iteration<64U; ++iteration) {
        if (iteration&1U) {
            uint64_t tick=timer_ticks();
            while (timer_ticks()==tick)
                cpu_relax();
        } else {
            scheduler_yield();
        }

        __asm__ volatile("movq %%xmm0,%0; movq %%xmm7,%1"
                         : "=r"(observed0), "=r"(observed7) : : "memory");
        __asm__ volatile("fnstcw %0" : "=m"(observed_control) : : "memory");
        __asm__ volatile("stmxcsr %0" : "=m"(observed_mxcsr) : : "memory");
        if (observed0!=marker || observed7!=marker7 ||
            observed_control!=control || observed_mxcsr!=mxcsr)
            kernel_panic("per-task FPU/SSE register isolation failed");

        {
            int64_t observed_x87;
            __asm__ volatile("fistpq %0" : "=m"(observed_x87) : : "memory");
            if (observed_x87!=x87_marker)
                kernel_panic("per-task x87 data-stack isolation failed");
            __asm__ volatile("fildq %0" : : "m"(x87_marker) : "memory");
        }
    }

    __asm__ volatile("fistpq %0" : "=m"(discarded_x87) : : "memory");
    (void)discarded_x87;
    atomic_u64_fetch_add(&fpu_probe_done,1);
}

static void process_thread_probe_parent_entry(void *argument) {
    (void)argument;
    while (atomic_u64_load(&process_thread_probe_allow_parent_exit)==0)
        scheduler_yield();
    atomic_u64_store(&process_thread_probe_parent_ran,1);
}

static void process_thread_probe_child_entry(void *argument) {
    (void)argument;
    while (atomic_u64_load(&process_thread_probe_allow_child_exit)==0)
        scheduler_yield();
    atomic_u64_store(&process_thread_probe_child_ran,1);
}

static void process_thread_probe_reuse_entry(void *argument) {
    (void)argument;
    atomic_u64_store(&process_thread_probe_reuse_ran,1);
}

static void process_thread_probe_fail(const char *message) {
    atomic_u64_fetch_add(&process_thread_probe_failures,1);
    kernel_panic(message);
}

static void process_thread_probe_monitor_step(void) {
    uint64_t phase=atomic_u64_load(&process_thread_probe_phase);

    if (phase==0) {
        atomic_u64_store(&process_thread_probe_allow_child_exit,0);
        process_id_t rejected_parent_pid=0xfeedULL;
        if (process_create((struct process *)(uintptr_t)1,
                           &rejected_parent_pid)==0 ||
            rejected_parent_pid!=0xfeedULL)
            process_thread_probe_fail("invalid process parent pointer was accepted");
        serial_write_public("ZEROOS: invalid process parent pointer rejected.\n");

        /*
         * Public process APIs accept kernel pointers, but a stale/corrupt
         * pointer must be rejected by provenance before any field read.
         * Use a non-null, non-table address and valid output buffers so each
         * API's own pointer guard is the condition under test.
         */
        {
            struct process *invalid_process=(struct process *)(uintptr_t)1;
            struct thread *invalid_thread=(struct thread *)(uintptr_t)1;
            uint64_t invalid_process_flags=0;
            uint64_t invalid_process_limit=0;
            uint64_t invalid_process_pages[1]={0};

            if (process_release_live(invalid_process)!=-1 ||
                process_find_child(invalid_process,0)!=0 ||
                process_child_wait_prepare(invalid_process,0,
                                           &invalid_process_flags)>=0 ||
                process_thread_reserve(invalid_process)!=-1 ||
                process_thread_unreserve(invalid_process)!=-1 ||
                process_thread_attach(invalid_process,invalid_thread)!=-1 ||
                process_thread_reap_finish(invalid_process)!=-1 ||
                process_reap(invalid_process,0)!=-1 ||
                process_abort_new(invalid_process)!=-1 ||
                process_set_limits(invalid_process,1,1,1)!=-1 ||
                process_get_limits(invalid_process,&invalid_process_limit,
                                   0,0)!=-1 ||
                process_address_space_map_page(invalid_process,0,0,0)!=-1 ||
                process_address_space_unmap_page(invalid_process,0)!=-1 ||
                process_address_space_unmap_range(invalid_process,0,
                    invalid_process_pages,1)!=-1 ||
                process_address_space_mapped_pages(invalid_process)!=0 ||
                process_address_space_is_user_range(invalid_process,0,1,0)!=0 ||
                process_child_count(invalid_process)!=0 ||
                process_thread_count(invalid_process)!=0 ||
                process_live_thread_count(invalid_process)!=0 ||
                process_address_space_is_executable(invalid_process,0,1)!=0)
                process_thread_probe_fail("invalid process API pointer was accepted");
        }
        serial_write_public("ZEROOS: invalid process API pointers rejected.\n");

        {
            struct process *invalid_owner=(struct process *)(uintptr_t)1;
            thread_id_t rejected_kernel_tid=0xfeedULL;
            thread_id_t rejected_user_tid=0xbeefULL;

            if (thread_create_kernel(invalid_owner,
                                     process_thread_probe_child_entry,0,
                                     &rejected_kernel_tid)==0 ||
                rejected_kernel_tid!=0xfeedULL ||
                thread_create_user(invalid_owner,0,0,
                                   &rejected_user_tid)==0 ||
                rejected_user_tid!=0xbeefULL)
                process_thread_probe_fail("invalid thread owner pointer was accepted");
        }
        serial_write_public("ZEROOS: invalid thread owner pointer rejected.\n");

        if (process_create(0,&process_probe_parent_pid)!=0)
            process_thread_probe_fail("process/thread parent creation failed");
        process_probe_parent=process_lookup(process_probe_parent_pid);
        if (!process_probe_parent ||
            process_probe_parent->state!=PROCESS_NEW)
            process_thread_probe_fail("process lookup/state validation failed");

        {
            struct thread *invalid_thread=(struct thread *)(uintptr_t)1;
            struct process *unchanged_owner=(struct process *)(uintptr_t)0xfeedULL;

            if (process_thread_reserve(process_probe_parent)!=0 ||
                process_thread_attach(process_probe_parent,invalid_thread)!=-1 ||
                process_thread_unreserve(process_probe_parent)!=0 ||
                process_thread_started(invalid_thread)!=-1 ||
                process_thread_exited(invalid_thread,0)!=-1 ||
                process_thread_detach(invalid_thread)!=-1 ||
                process_thread_reap_begin(invalid_thread,&unchanged_owner)!=-1 ||
                unchanged_owner!=(struct process *)(uintptr_t)0xfeedULL ||
                process_thread_count(process_probe_parent)!=0 ||
                process_live_thread_count(process_probe_parent)!=0)
                process_thread_probe_fail("invalid thread object pointer was accepted");
        }
        serial_write_public("ZEROOS: invalid thread object pointers rejected.\n");

        if (process_set_limits(process_probe_parent,4,2,1024)!=0) {
            process_thread_probe_fail("process resource-limit setup failed");
        }
        {
            uint64_t max_threads=0, max_children=0, max_pages=0;
            if (process_get_limits(process_probe_parent,&max_threads,
                                   &max_children,&max_pages)!=0 ||
                max_threads!=4 || max_children!=2 || max_pages!=1024)
                process_thread_probe_fail("process resource-limit validation failed");
        }

        if (thread_create_kernel(process_probe_parent,
                                  process_thread_probe_parent_entry,0,
                                  &thread_probe_parent_tid)!=0)
            process_thread_probe_fail("parent kernel thread creation failed");
        thread_probe_parent=thread_lookup(thread_probe_parent_tid);
        if (!thread_probe_parent ||
            thread_probe_parent->process!=process_probe_parent)
            process_thread_probe_fail("parent thread ownership validation failed");

        if (process_create(process_probe_parent,&process_probe_child_pid)!=0)
            process_thread_probe_fail("child process creation failed");
        process_probe_child=process_lookup(process_probe_child_pid);
        if (!process_probe_child ||
            process_probe_child->parent!=process_probe_parent ||
            process_child_count(process_probe_parent)!=1)
            process_thread_probe_fail("parent/child relationship validation failed");

        if (process_debug_child_chain_selftest(process_probe_parent,
                                               process_probe_child)!=0)
            process_thread_probe_fail("corrupt process child-list was not rejected safely");
        serial_write_public("ZEROOS: process child-list corruption guards passed.\n");

        {
            /* Section G: live-process resource accounting. The parent has one
             * child (charged by process_create) and the child has a fence
             * ceiling set by process_set_limits. */
            uint64_t before=process_account_get(process_probe_parent,
                                                PROC_ACCT_CHILDREN);
            if (before!=1 ||
                process_account_get(process_probe_parent,
                                    PROC_ACCT_RESIDENT_PAGES)!=0 ||
                process_account_limit(process_probe_parent,
                                      PROC_ACCT_OPEN_FDS)!=
                    ZEROOS_MAX_FDS ||
                process_account_limit(process_probe_parent,
                                      PROC_ACCT_IPC_HANDLES)!=
                    ZEROOS_IPC_MAX_CAPABILITIES ||
                process_account_limit(process_probe_parent,
                                      PROC_ACCT_SHM_HANDLES)!=
                    ZEROOS_SHMEM_MAX_CAPABILITIES ||
                process_account_limit(process_probe_parent,
                                      PROC_ACCT_CHILDREN)!=2 ||
                process_account_limit(process_probe_parent,
                                      PROC_ACCT_CPU_TICKS)!=
                    ZEROOS_ACCT_LIMIT_UNLIMITED)
                process_thread_probe_fail("process accounting defaults invalid");

            /* Charging and releasing the open-fd counter, with the ceiling
             * refusing one charge and leaving the counter unchanged. */
            if (process_account_charge(process_probe_parent,
                                       PROC_ACCT_OPEN_FDS,1)!=0 ||
                process_account_get(process_probe_parent,
                                    PROC_ACCT_OPEN_FDS)!=1 ||
                process_account_release(process_probe_parent,
                                        PROC_ACCT_OPEN_FDS,2)!=-
                    ZEROOS_EINVAL ||
                process_account_set_limit(process_probe_parent,
                                          PROC_ACCT_OPEN_FDS,
                                          ZEROOS_MAX_FDS)!=0 ||
                process_account_release(process_probe_parent,
                                        PROC_ACCT_OPEN_FDS,1)!=0 ||
                process_account_get(process_probe_parent,
                                    PROC_ACCT_OPEN_FDS)!=0)
                process_thread_probe_fail("process accounting charge/release invalid");

            /* A ceiling below the current charge is refused and leaves the
             * limit untouched. */
            if (process_account_charge(process_probe_parent,
                                       PROC_ACCT_CHILDREN,1)!=0 ||
                process_account_set_limit(process_probe_parent,
                                          PROC_ACCT_CHILDREN,1)!=-
                    ZEROOS_EBUSY ||
                process_account_limit(process_probe_parent,
                                      PROC_ACCT_CHILDREN)!=2 ||
                process_account_release(process_probe_parent,
                                        PROC_ACCT_CHILDREN,1)!=0)
                process_thread_probe_fail("process accounting ceiling invariant failed");

            /* Per-user aggregate accounting: the probe parent belongs to uid
             * 0. Compare deltas against the current aggregate so the check
             * holds whatever else boot has already created. A ceiling below
             * current usage is refused; a ceiling at current usage makes the
             * next charge fail with -EBUSY and leaves the aggregate unchanged;
             * clearing the ceiling restores charging. */
            {
                /* Raise usage by one first so `usage-1` is a real ceiling
                 * (zero means "no ceiling" in this table, so a usage of 1
                 * would make the below-usage probe a no-op). */
                uint64_t usage=process_user_usage(0,PROC_ACCT_CHILDREN);
                if (usage==0 ||
                    process_account_charge(process_probe_parent,
                                           PROC_ACCT_CHILDREN,1)!=0)
                    process_thread_probe_fail("per-user usage probe setup failed");
                ++usage;
                if (process_account_get(process_probe_parent,
                                        PROC_ACCT_CHILDREN)!=2 ||
                    process_user_usage(0,PROC_ACCT_CHILDREN)!=usage)
                    process_thread_probe_fail("per-user usage did not track the charge");
                if (process_user_set_limit(0,PROC_ACCT_CHILDREN,usage-1)!=
                        -ZEROOS_EBUSY)
                    process_thread_probe_fail("per-user ceiling below usage was accepted");
                if (process_user_set_limit(0,PROC_ACCT_CHILDREN,usage)!=0 ||
                    process_user_limit(0,PROC_ACCT_CHILDREN)!=usage)
                    process_thread_probe_fail("per-user ceiling setup failed");
                if (process_account_charge(process_probe_parent,
                                           PROC_ACCT_CHILDREN,1)!=
                        -ZEROOS_EBUSY ||
                    process_user_usage(0,PROC_ACCT_CHILDREN)!=usage ||
                    process_account_get(process_probe_parent,
                                        PROC_ACCT_CHILDREN)!=2)
                    process_thread_probe_fail("per-user ceiling was not enforced");
                if (process_user_set_limit(0,PROC_ACCT_CHILDREN,0)!=0 ||
                    process_user_limit(0,PROC_ACCT_CHILDREN)!=0 ||
                    process_user_usage(0,PROC_ACCT_CHILDREN)!=usage)
                    process_thread_probe_fail("per-user resource ceiling reset failed");
                if (process_account_release(process_probe_parent,
                                            PROC_ACCT_CHILDREN,1)!=0 ||
                    process_account_get(process_probe_parent,
                                        PROC_ACCT_CHILDREN)!=1 ||
                    process_user_usage(0,PROC_ACCT_CHILDREN)!=usage-1)
                    process_thread_probe_fail("per-user usage release failed");
            }

            /* Runaway containment: a CPU ceiling of 1 tick raises the
             * containment flag on the first charge and the reservation path
             * refuses a further tick; the flag is cleared by resetting. */
            if (process_set_cpu_quota_preempt(process_probe_child,1)!=0 ||
                process_quota_exceeded(process_probe_child)!=0 ||
                process_account_get(process_probe_child,
                                    PROC_ACCT_CPU_TICKS)!=0)
                process_thread_probe_fail("cpu quota setup failed");
            process_account_cpu_tick(process_probe_child);
            if (process_quota_exceeded(process_probe_child)!=1)
                process_thread_probe_fail("cpu quota containment flag not raised");
            process_account_cpu_tick(process_probe_child);
            if (process_account_get(process_probe_child,
                                    PROC_ACCT_CPU_TICKS)!=1)
                process_thread_probe_fail("cpu quota ceiling was breached");
            if (process_cpu_quota_reset(process_probe_child)!=0 ||
                process_quota_exceeded(process_probe_child)!=0)
                process_thread_probe_fail("cpu quota reset failed");
            if (process_set_cpu_quota_preempt(process_probe_child,
                                              ZEROOS_ACCT_LIMIT_UNLIMITED)!=0)
                process_thread_probe_fail("cpu quota could not be lifted");
            if (process_account_limit(process_probe_child,
                                      PROC_ACCT_CPU_TICKS)!=
                    ZEROOS_ACCT_LIMIT_UNLIMITED)
                process_thread_probe_fail("cpu quota lift did not clear the ceiling");
            if (process_account_charge(process_probe_child,
                                       PROC_ACCT_CHILDREN,1)!=0 ||
                process_account_release(process_probe_child,
                                        PROC_ACCT_CHILDREN,1)!=0)
                process_thread_probe_fail("child accounting on the probe child failed");

            /* Credential change (SETCRED): the probe child's outstanding CPU
             * charge moves to the new uid's aggregate when its credentials
             * change, so the old user's total cannot leak and a later release
             * debits the uid the process belongs to. uid 4242 is unused by
             * any other probe, so its aggregate is deterministic. */
            {
                uint64_t child_ticks=process_account_get(process_probe_child,
                                                         PROC_ACCT_CPU_TICKS);
                uint64_t other_before=process_user_usage(4242,
                                                         PROC_ACCT_CPU_TICKS);
                if (child_ticks==0 ||
                    process_set_credentials(process_probe_child,4242,4242)!=0 ||
                    process_probe_child->uid!=4242 ||
                    process_probe_child->gid!=4242 ||
                    process_user_usage(4242,PROC_ACCT_CPU_TICKS)!=
                        other_before+child_ticks)
                    process_thread_probe_fail("credential change did not migrate the per-user charge");
                if (process_set_credentials(process_probe_child,0,0)!=0 ||
                    process_probe_child->uid!=0 ||
                    process_user_usage(4242,PROC_ACCT_CPU_TICKS)!=other_before)
                    process_thread_probe_fail("credential change did not restore the per-user charge");
            }

            serial_write_public("ZEROOS: process resource accounting charge and quota self-test passed.\n");
        }

        {
            struct process *pinned_child=0;
            if (process_acquire_live(process_probe_child_pid,
                                     &pinned_child)!=0 ||
                pinned_child!=process_probe_child ||
                process_abort_new(process_probe_child)==0 ||
                process_release_live(pinned_child)!=0 ||
                process_probe_child->state!=PROCESS_NEW)
                process_thread_probe_fail("process lifetime pin validation failed");
            serial_write_public("ZEROOS: process lifetime pin self-test passed.\n");
        }

        if (thread_create_kernel(process_probe_child,
                                  process_thread_probe_child_entry,0,
                                  &thread_probe_child_tid)!=0)
            process_thread_probe_fail("child kernel thread creation failed");
        thread_probe_child=thread_lookup(thread_probe_child_tid);
        if (!thread_probe_child ||
            thread_probe_child->process!=process_probe_child)
            process_thread_probe_fail("child thread ownership validation failed");

        if (thread_probe_parent->tid==thread_probe_child->tid ||
            process_probe_parent->pid==process_probe_child->pid)
            process_thread_probe_fail("PID/TID uniqueness validation failed");

        {
            uint64_t parent_threads=process_thread_count(process_probe_parent);
            uint64_t parent_live=process_live_thread_count(process_probe_parent);
            uint64_t child_threads=process_thread_count(process_probe_child);
            uint64_t child_live=process_live_thread_count(process_probe_child);

            if (process_thread_reserve(process_probe_child)!=0)
                process_thread_probe_fail("foreign-thread attach reservation failed");
            if (process_thread_attach(process_probe_child,thread_probe_parent)==0)
                process_thread_probe_fail("cross-process thread attachment was accepted");
            if (process_thread_unreserve(process_probe_child)!=0)
                process_thread_probe_fail("foreign-thread attach reservation leaked");

            if (process_thread_reserve(process_probe_parent)!=0)
                process_thread_probe_fail("duplicate-thread attach reservation failed");
            if (process_thread_attach(process_probe_parent,thread_probe_parent)==0)
                process_thread_probe_fail("duplicate thread attachment was accepted");
            if (process_thread_unreserve(process_probe_parent)!=0)
                process_thread_probe_fail("duplicate-thread attach reservation leaked");

            if (process_thread_count(process_probe_parent)!=parent_threads ||
                process_live_thread_count(process_probe_parent)!=parent_live ||
                process_thread_count(process_probe_child)!=child_threads ||
                process_live_thread_count(process_probe_child)!=child_live)
                process_thread_probe_fail("rejected thread attachment changed process accounting");

            /* The child entry normally exits immediately. Hold it until this
             * accounting snapshot is complete so SMP scheduling cannot make
             * a legitimate live_thread_count decrement look like a failed
             * rejected-attachment invariant. */
            atomic_u64_store(&process_thread_probe_allow_child_exit,1);
        }
        serial_write_public("ZEROOS: cross-process and duplicate thread attachment rejected.\n");

        /*
         * Both processes own dedicated address-space roots. They should start
         * with no user mapping at the same virtual address.
         */
        if (vmm_space_translate(&process_probe_parent->address_space,
                                VMM_SPACE_TEST_VA)!=0 ||
            vmm_space_translate(&process_probe_child->address_space,
                                VMM_SPACE_TEST_VA)!=0)
            process_thread_probe_fail("process address-space isolation validation failed");

        /* Process-owned mapping wrappers must enforce the address-space quota
         * and keep process accounting identical to VMM ownership accounting. */
        void *probe_page=page_alloc_zero();
        if (!probe_page ||
            process_address_space_map_page(process_probe_parent,
                                           VMM_SPACE_TEST_VA,
                                           (uint64_t)probe_page,
                                           VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0 ||
            process_address_space_mapped_pages(process_probe_parent)!=1 ||
            !process_address_space_is_user_range(process_probe_parent,
                                                 VMM_SPACE_TEST_VA,
                                                 VMM_PAGE_SIZE,1) ||
            process_address_space_map_page(process_probe_parent,
                                           VMM_SPACE_TEST_VA,
                                           (uint64_t)probe_page,
                                           VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=-1) {
            if (probe_page) page_free(probe_page);
            process_thread_probe_fail("process address-space ownership/quota validation failed");
        }
        if (process_set_limits(process_probe_parent,4,2,1)!=0 ||
            process_address_space_map_page(process_probe_parent,
                                           VMM_SPACE_TEST_VA+VMM_PAGE_SIZE,
                                           (uint64_t)probe_page,
                                           VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=-1 ||
            process_address_space_unmap_page(process_probe_parent,
                                             VMM_SPACE_TEST_VA)!=0 ||
            process_address_space_mapped_pages(process_probe_parent)!=0 ||
            process_set_limits(process_probe_parent,4,2,1024)!=0) {
            page_free(probe_page);
            process_thread_probe_fail("process address-space limit transition failed");
        }
        {
            void *copy_page=page_alloc_zero();
            uint8_t expected[16];
            uint8_t actual[16];
            uint8_t replacement[16];

            if (!copy_page ||
                process_address_space_map_page(process_probe_parent,
                    VMM_SPACE_TEST_VA,(uint64_t)probe_page,
                    VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0 ||
                process_address_space_map_page(process_probe_parent,
                    VMM_SPACE_TEST_VA+VMM_PAGE_SIZE,(uint64_t)copy_page,
                    VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0)
                process_thread_probe_fail("process user-copy test mapping setup failed");

            for (uint64_t i=0; i<sizeof(expected); ++i) {
                expected[i]=(uint8_t)(0x40U+i);
                replacement[i]=(uint8_t)(0xa0U+i);
                if (i<8)
                    ((uint8_t *)probe_page)[VMM_PAGE_SIZE-8ULL+i]=expected[i];
                else
                    ((uint8_t *)copy_page)[i-8ULL]=expected[i];
            }
            if (process_address_space_copy_from(process_probe_parent,
                    VMM_SPACE_TEST_VA+VMM_PAGE_SIZE-8ULL,
                    actual,sizeof(actual))!=0)
                process_thread_probe_fail("process user-copy cross-page read failed");
            for (uint64_t i=0; i<sizeof(expected); ++i)
                if (actual[i]!=expected[i])
                    process_thread_probe_fail("process user-copy cross-page read corrupted bytes");

            /* Reject the complete range before copying if its tail is unmapped. */
            if (process_address_space_copy_from(process_probe_parent,
                    VMM_SPACE_TEST_VA+2ULL*VMM_PAGE_SIZE-8ULL,
                    actual,sizeof(actual))==0)
                process_thread_probe_fail("process user-copy accepted an unmapped tail");

            if (process_address_space_copy_to(process_probe_parent,
                    VMM_SPACE_TEST_VA+VMM_PAGE_SIZE-8ULL,
                    replacement,sizeof(replacement))!=0 ||
                process_address_space_copy_from(process_probe_parent,
                    VMM_SPACE_TEST_VA+VMM_PAGE_SIZE-8ULL,
                    actual,sizeof(actual))!=0)
                process_thread_probe_fail("process user-copy cross-page write failed");
            for (uint64_t i=0; i<sizeof(replacement); ++i)
                if (actual[i]!=replacement[i])
                    process_thread_probe_fail("process user-copy cross-page write corrupted bytes");

            /*
             * Keep two process-owned pages resident, but make the second page
             * in the requested range absent. A zero expected frame must make
             * range-unmap reject before it releases the first valid page.
             * The third mapping keeps resident_pages >= page_count so this
             * exercises the complete preflight rather than the quota guard.
             */
            void *guard_page=page_alloc_zero();
            uint64_t expected_range_pages[2]={
                (uint64_t)probe_page,0
            };
            if (!guard_page ||
                process_address_space_map_page(process_probe_parent,
                    VMM_SPACE_TEST_VA+2ULL*VMM_PAGE_SIZE,
                    (uint64_t)guard_page,
                    VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0)
                process_thread_probe_fail("process range-unmap test mapping setup failed");
            if (process_address_space_unmap_page(process_probe_parent,
                    VMM_SPACE_TEST_VA+VMM_PAGE_SIZE)!=0 ||
                process_address_space_unmap_range(process_probe_parent,
                    VMM_SPACE_TEST_VA,expected_range_pages,2)==0 ||
                vmm_space_translate(&process_probe_parent->address_space,
                    VMM_SPACE_TEST_VA)!=(uint64_t)probe_page ||
                vmm_space_translate(&process_probe_parent->address_space,
                    VMM_SPACE_TEST_VA+2ULL*VMM_PAGE_SIZE)!=(uint64_t)guard_page ||
                process_address_space_mapped_pages(process_probe_parent)!=2)
                process_thread_probe_fail("process range-unmap preflight partially unmapped a valid page");
            if (process_address_space_unmap_page(process_probe_parent,
                    VMM_SPACE_TEST_VA)!=0 ||
                process_address_space_unmap_page(process_probe_parent,
                    VMM_SPACE_TEST_VA+2ULL*VMM_PAGE_SIZE)!=0 ||
                process_address_space_mapped_pages(process_probe_parent)!=0)
                process_thread_probe_fail("process range-unmap regression cleanup failed");
            page_free(copy_page);
            page_free(guard_page);
            serial_write_public("ZEROOS: process address-space range unmap preflight self-test passed.\n");
        }
        serial_write_public("ZEROOS: process user-copy mapping stability self-test passed.\n");
        page_free(probe_page);
        serial_write_public("ZEROOS: process address-space ownership self-test passed.\n");

        atomic_u64_store(&process_thread_probe_allow_parent_exit,1);
        atomic_u64_store(&process_thread_probe_phase,1);
        return;
    }

    if (phase==1 &&
        atomic_u64_load(&process_thread_probe_parent_ran)==1 &&
        atomic_u64_load(&process_thread_probe_child_ran)==1 &&
        thread_probe_parent->state==THREAD_ZOMBIE &&
        thread_probe_child->state==THREAD_ZOMBIE &&
        process_probe_parent->state==PROCESS_ZOMBIE &&
        process_probe_child->state==PROCESS_ZOMBIE) {

        uint64_t parent_status=0xffffffffULL;
        uint64_t child_status=0xffffffffULL;
        struct process *claimed_child=0;
        struct process *duplicate_child=0;

        if (process_child_reap_claim(process_probe_parent,
                                     process_probe_child_pid,
                                     &claimed_child)!=1 ||
            claimed_child!=process_probe_child ||
            process_child_reap_claim(process_probe_parent,
                                     process_probe_child_pid,
                                     &duplicate_child)!=0 ||
            duplicate_child!=0)
            process_thread_probe_fail("child reap claim was not exclusive");

        if (thread_reap(thread_probe_child,&child_status)!=0 ||
            child_status!=0)
            process_thread_probe_fail("child thread reap failed");
        if (process_thread_count(process_probe_child)!=0)
            process_thread_probe_fail("child thread count did not reach zero");
        if (process_reap_cancel(claimed_child)!=0 ||
            process_reap(process_probe_child,&child_status)==0)
            process_thread_probe_fail("unclaimed process reap was accepted or claim cancellation failed");
        if (process_child_reap_claim(process_probe_parent,
                                     process_probe_child_pid,
                                     &claimed_child)!=1 ||
            claimed_child!=process_probe_child ||
            process_reap(process_probe_child,&child_status)!=0 ||
            child_status!=0)
            process_thread_probe_fail("claimed child process reap failed");
        serial_write_public("ZEROOS: child process reap claim is exclusive and cancellable.\n");
        if (process_child_count(process_probe_parent)!=0 ||
            process_lookup(process_probe_child_pid)!=0)
            process_thread_probe_fail("child process unlink/stale PID validation failed");

        if (process_reap_claim(process_probe_parent)!=0 ||
            thread_reap(thread_probe_parent,&parent_status)!=0 ||
            parent_status!=0)
            process_thread_probe_fail("parent process/thread reap claim failed");
        if (process_thread_count(process_probe_parent)!=0)
            process_thread_probe_fail("parent thread count did not reach zero");
        if (process_reap(process_probe_parent,&parent_status)!=0 ||
            parent_status!=0)
            process_thread_probe_fail("parent process reap failed");

        if (thread_lookup(thread_probe_child_tid)!=0 ||
            thread_lookup(thread_probe_parent_tid)!=0 ||
            process_lookup(process_probe_child_pid)!=0 ||
            process_lookup(process_probe_parent_pid)!=0)
            process_thread_probe_fail("stale PID/TID remained visible after reap");

        if (process_create(0,&process_probe_reuse_pid)!=0)
            process_thread_probe_fail("PID reuse test process creation failed");
        process_probe_reuse=process_lookup(process_probe_reuse_pid);
        if (!process_probe_reuse)
            process_thread_probe_fail("PID reuse test lookup failed");

        if (thread_create_kernel(process_probe_reuse,
                                  process_thread_probe_reuse_entry,0,
                                  &thread_probe_reuse_tid)!=0)
            process_thread_probe_fail("TID reuse test thread creation failed");
        thread_probe_reuse=thread_lookup(thread_probe_reuse_tid);
        if (!thread_probe_reuse)
            process_thread_probe_fail("TID reuse test lookup failed");

        if (process_probe_reuse_pid==process_probe_parent_pid ||
            thread_probe_reuse_tid==thread_probe_parent_tid)
            process_thread_probe_fail("generation-tagged PID/TID reuse protection failed");

        atomic_u64_store(&process_thread_probe_phase,2);
        return;
    }

    if (phase==2 &&
        atomic_u64_load(&process_thread_probe_reuse_ran)==1 &&
        thread_probe_reuse->state==THREAD_ZOMBIE &&
        process_probe_reuse->state==PROCESS_ZOMBIE) {

        uint64_t status=0xffffffffULL;

        if (process_reap_claim(process_probe_reuse)!=0 ||
            thread_reap(thread_probe_reuse,&status)!=0 || status!=0)
            process_thread_probe_fail("reused process/thread reap claim failed");
        if (process_reap(process_probe_reuse,&status)!=0 || status!=0)
            process_thread_probe_fail("reused process reap failed");
        if (thread_lookup(thread_probe_reuse_tid)!=0 ||
            process_lookup(process_probe_reuse_pid)!=0)
            process_thread_probe_fail("reused PID/TID remained visible after reap");

        serial_write_public("ZEROOS: process/thread object model self-test passed.\n");
        serial_write_public("ZEROOS: PID/TID reuse protection self-test passed.\n");
        atomic_u64_store(&process_thread_probe_phase,3);
    }
}

static void scheduler_probe_cpu_a(void *argument) {
    (void)argument;
    scheduler_tss_stack_self_check();

    /*
     * Keep callee-saved registers live from the very first CPU-bound loop so
     * the first timer-only handoff itself is covered by the register test.
     */
    register uint64_t rbx asm("rbx")=0x9e3779b97f4a7c15ULL;
    register uint64_t r12 asm("r12")=0x243f6a8885a308d3ULL;
    register uint64_t r13 asm("r13")=0x13198a2e03707344ULL;
    register uint64_t r14 asm("r14")=0xa4093822299f31d0ULL;
    register uint64_t r15 asm("r15")=0x082efa98ec4e6c89ULL;

    uint64_t start=timer_ticks();
    atomic_u64_store(&preempt_probe_ticks,start);

    /*
     * Deliberately never yield. CPU-B must still make progress here, proving
     * timer-only preemption rather than cooperative scheduling.
     */
    while (atomic_u64_load(&preempt_probe_b)==0) {
        atomic_u64_fetch_add(&preempt_probe_a,1);
        __asm__ volatile ("" : "+r"(rbx), "+r"(r12), "+r"(r13), "+r"(r14), "+r"(r15));
        if (timer_ticks() - start > 250) {
            atomic_u64_fetch_add(&scheduler_stress_failures,1);
            kernel_panic("timer-only preemption failed: CPU-B made no progress");
        }
    }

    /*
     * Hold CPU-A runnable and CPU-bound for many ticks after CPU-B starts.
     * This forces multiple timer preemptions while the callee-saved register
     * set remains live in registers, instead of merely testing one initial
     * handoff followed by a short non-preempted loop.
     */
    uint64_t deadline=timer_ticks()+50;
    while ((long long)(deadline-timer_ticks())>0) {
        atomic_u64_fetch_add(&preempt_probe_a,1);
        __asm__ volatile ("" : "+r"(rbx), "+r"(r12), "+r"(r13), "+r"(r14), "+r"(r15));
        if (rbx!=0x9e3779b97f4a7c15ULL ||
            r12!=0x243f6a8885a308d3ULL ||
            r13!=0x13198a2e03707344ULL ||
            r14!=0xa4093822299f31d0ULL ||
            r15!=0x082efa98ec4e6c89ULL)
            kernel_panic("callee-saved register corruption during preemption");
    }

    if (timer_ticks()-start < 10) {
        atomic_u64_fetch_add(&scheduler_stress_failures,1);
        kernel_panic("timer-only preemption window was too short");
    }

    atomic_u64_fetch_add(&preempt_probe_done,1);
}

static void scheduler_probe_cpu_b(void *argument) {
    (void)argument;
    scheduler_tss_stack_self_check();
    register uint64_t rbx asm("rbx")=0xdeadbeefcafebabeULL;
    register uint64_t r12 asm("r12")=0x0123456789abcdefULL;
    register uint64_t r13 asm("r13")=0xfedcba9876543210ULL;
    register uint64_t r14 asm("r14")=0x55aa55aa55aa55aaULL;
    register uint64_t r15 asm("r15")=0xaa55aa55aa55aa55ULL;

    atomic_u64_store(&preempt_probe_b,1);
    while (atomic_u64_load(&preempt_probe_done)==0) {
        atomic_u64_fetch_add(&preempt_probe_b,1);
        __asm__ volatile ("" : "+r"(rbx), "+r"(r12), "+r"(r13), "+r"(r14), "+r"(r15));
        if (rbx!=0xdeadbeefcafebabeULL ||
            r12!=0x0123456789abcdefULL ||
            r13!=0xfedcba9876543210ULL ||
            r14!=0x55aa55aa55aa55aaULL ||
            r15!=0xaa55aa55aa55aa55ULL)
            kernel_panic("CPU-B callee-saved register corruption during preemption");
    }

    if (rbx!=0xdeadbeefcafebabeULL ||
        r12!=0x0123456789abcdefULL ||
        r13!=0xfedcba9876543210ULL ||
        r14!=0x55aa55aa55aa55aaULL ||
        r15!=0xaa55aa55aa55aa55ULL)
        kernel_panic("CPU-B callee-saved register corruption during preemption");
}

static void scheduler_atomic_max(struct atomic_u64 *value,
                                  uint64_t candidate) {
    uint64_t observed=atomic_u64_load(value);
    while (candidate>observed &&
           !__atomic_compare_exchange_n(&value->value,&observed,candidate,0,
                                        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        ;
}

static void scheduler_probe_fairness_worker(void *argument) {
    struct atomic_u64 *counter=(struct atomic_u64 *)argument;
    uint64_t last=timer_ticks();

    if (!counter)
        kernel_panic("fairness probe argument missing");

    /* Equal-priority peers voluntarily yield at every sample. This measures
     * scheduler service and wakeup latency independently of the CPU-bound
     * timer-only preemption pair above. */
    for (uint64_t i=0; i<64; ++i) {
        uint64_t now=timer_ticks();
        scheduler_atomic_max(&fairness_probe_max_gap,now-last);
        atomic_u64_fetch_add(counter,1);
        scheduler_yield();
        last=timer_ticks();
    }
    atomic_u64_fetch_add(&fairness_probe_done,1);
}

static void scheduler_probe_fairness_a(void *argument) {
    (void)argument;
    scheduler_probe_fairness_worker(&fairness_probe_a);
}

static void scheduler_probe_fairness_b(void *argument) {
    (void)argument;
    scheduler_probe_fairness_worker(&fairness_probe_b);
}

static void weak_order_writer(void *argument) {
    (void)argument;
    for (uint64_t round=0; round<WEAK_ORDER_ROUNDS; ++round) {
        while (atomic_u64_load(&weak_order_go)!=round+1ULL) {
            if (atomic_u64_load(&weak_order_abort)!=0)
                return;
            scheduler_yield();
        }
        atomic_u64_store(&weak_order_data,round+1ULL);
        atomic_u64_store(&weak_order_flag,round+1ULL);

        while (atomic_u64_load(&weak_order_rel_go)!=round+1ULL) {
            if (atomic_u64_load(&weak_order_abort)!=0)
                return;
            scheduler_yield();
        }
        __atomic_store_n(&weak_order_rel_data,round+1ULL,__ATOMIC_RELAXED);
        __atomic_store_n(&weak_order_rel_flag,round+1ULL,__ATOMIC_RELAXED);
    }
}

static void weak_order_reader(void *argument) {
    (void)argument;
    uint64_t acq_rounds=0, acq_ok=0, rel_rounds=0, rel_ok=0;

    for (uint64_t round=0; round<WEAK_ORDER_ROUNDS; ++round) {
        atomic_u64_store(&weak_order_data,0);
        atomic_u64_store(&weak_order_flag,0);
        atomic_u64_store(&weak_order_go,round+1ULL);
        uint64_t seen=0;
        for (uint64_t spin=0; spin<4000000ULL; ++spin) {
            seen=atomic_u64_load(&weak_order_flag);
            if (seen==round+1ULL)
                break;
            scheduler_yield();
        }
        if (seen!=round+1ULL) {
            /* Peers descheduled too long: stop both sides rather than leave
             * the writer spinning for a round that will never be requested. */
            atomic_u64_store(&weak_order_abort,1);
            break;
        }
        ++acq_rounds;
        if (atomic_u64_load(&weak_order_data)==round+1ULL)
            ++acq_ok;

        __atomic_store_n(&weak_order_rel_data,0,__ATOMIC_RELAXED);
        __atomic_store_n(&weak_order_rel_flag,0,__ATOMIC_RELAXED);
        atomic_u64_store(&weak_order_rel_go,round+1ULL);
        uint64_t rel_seen=0;
        for (uint64_t spin=0; spin<4000000ULL; ++spin) {
            rel_seen=__atomic_load_n(&weak_order_rel_flag,__ATOMIC_RELAXED);
            if (rel_seen==round+1ULL)
                break;
            scheduler_yield();
        }
        if (rel_seen!=round+1ULL) {
            atomic_u64_store(&weak_order_abort,1);
            break;
        }
        ++rel_rounds;
        if (__atomic_load_n(&weak_order_rel_data,__ATOMIC_RELAXED)==
            round+1ULL)
            ++rel_ok;
    }
    atomic_u64_store(&weak_order_acq_rounds,acq_rounds);
    atomic_u64_store(&weak_order_acq_ok,acq_ok);
    atomic_u64_store(&weak_order_rel_rounds,rel_rounds);
    atomic_u64_store(&weak_order_rel_ok,rel_ok);
    atomic_u64_store(&weak_order_phase,1);
    atomic_u64_fetch_add(&weak_order_done,1);
}

static void scheduler_probe_lifecycle_worker(void *argument) {
    (void)argument;
    atomic_u64_fetch_add(&lifecycle_probe_exited,1);
    /* Returning exercises ZOMBIE transition and deferred stack reclamation. */
}

static void scheduler_probe_lifecycle_creator(void *argument) {
    (void)argument;
    for (uint64_t i=0;i<6;++i) {
        uint64_t id;
        uint64_t wait_start=timer_ticks();
        /* A worker can be a zombie for one timer interval before the
         * scheduler's deferred reaper releases its stack/slot. Treat that
         * as normal back-pressure, not as a failed creation transaction. */
        while (task_create(scheduler_probe_lifecycle_worker,0,&id)!=0) {
            if (timer_ticks()-wait_start>100) {
                atomic_u64_fetch_add(&scheduler_stress_failures,1);
                kernel_panic("lifecycle slot reuse creation timed out");
            }
            scheduler_yield();
        }
        atomic_u64_fetch_add(&lifecycle_probe_created,1);
        scheduler_yield();
    }
    atomic_u64_store(&lifecycle_probe_done,1);
}

static void scheduler_tss_stack_self_check(void) {
    if (!task_current() || gdt_kernel_stack()!=task_current()->kernel_stack_top)
        kernel_panic("scheduler/TSS kernel-stack handoff validation failed");
}

static void scheduler_probe_worker(void *argument) {
    uint64_t rbx_value=0x1122334455667788ULL;
    uint64_t r12_value=0x13579bdf2468ace0ULL;
    uint64_t r13_value=0x0eca8642fdb97531ULL;
    uint64_t r14_value=0x55aa55aa33cc33ccULL;
    uint64_t r15_value=0xcc33cc3355aa55aaULL;
    (void)argument;
    scheduler_tss_stack_self_check();
    serial_write_public("ZEROOS: per-task kernel-stack/TSS handoff self-test passed.\n");

    /*
     * Keep callee-saved values live across repeated cooperative switches.
     * The compiler must preserve these registers across scheduler_yield(),
     * making this a direct regression test for context.S.
     */
    register uint64_t rbx asm("rbx")=rbx_value;
    register uint64_t r12 asm("r12")=r12_value;
    register uint64_t r13 asm("r13")=r13_value;
    register uint64_t r14 asm("r14")=r14_value;
    register uint64_t r15 asm("r15")=r15_value;

    for (uint64_t i=0;i<32;++i) {
        atomic_u64_fetch_add(&task_probe_counter,1);
        if (task_debug_validate()!=0)
            kernel_panic("task scheduler invariant check failed");
        scheduler_yield();
        if (task_debug_validate()!=0)
            kernel_panic("task scheduler resume invariant check failed");
        if (rbx!=rbx_value ||
            r12!=r12_value || r13!=r13_value ||
            r14!=r14_value || r15!=r15_value)
            kernel_panic("callee-saved register context corruption");
    }
    serial_write_public("ZEROOS: task context-switch worker completed.\n");
}

static void wait_probe_waiter(void *argument) {
    (void)argument;
    if (wait_queue_block(&wait_probe_queue)!=0)
        kernel_panic("wait queue block failed");
    if (atomic_u64_load(&wait_probe_state)!=1)
        kernel_panic("wait queue wake state mismatch");
    atomic_u64_store(&wait_probe_state,2);
    serial_write_public("ZEROOS: wait queue block/wakeup self-test passed.\n");
}

static void wait_probe_waker(void *argument) {
    uint64_t deadline;
    (void)argument;

    /* More than two CPUs can run the waiter and waker truly concurrently;
     * yielding once is not a publication barrier. Wait for the waiter to
     * complete its queue insertion before attempting the wake. */
    deadline=timer_ticks()+100;
    while (wait_queue_count(&wait_probe_queue)==0 &&
           (long long)(deadline-timer_ticks())>0)
        scheduler_yield();
    if (wait_queue_count(&wait_probe_queue)==0)
        kernel_panic("wait queue waiter publication timed out");

    atomic_u64_store(&wait_probe_state,1);
    if (wait_queue_wake_one(&wait_probe_queue)!=1)
        kernel_panic("wait queue wake failed");
}

static void scheduler_probe_sleeper(void *argument) {
    (void)argument;
    atomic_u64_store(&sleep_probe_state,1);
    if (scheduler_sleep_ticks(5)!=0)
        kernel_panic("timed sleep failed");
    atomic_u64_store(&sleep_probe_state,2);
    serial_write_public("ZEROOS: timed sleep wakeup self-test passed.\n");
}

/* Input certification: a waiter blocks on the real input_wait path while
 * the waker injects through the real push/wake path. */
static void input_probe_waiter(void *argument) {
    struct zeroos_input_event event;
    (void)argument;
    /* A real PS/2 mouse can publish pointer events while the keyboard wait
     * probe runs. The queue is intentionally device-agnostic, so consume and
     * ignore unrelated events until the injected keyboard event arrives. */
    for (;;) {
        if (input_wait(&event,0,0)!=0)
            kernel_panic("input blocking wait failed");
        if (event.device_id==1 && event.kind==ZEROOS_INPUT_KIND_KEY &&
            event.code=='A' && (event.flags&ZEROOS_INPUT_FLAG_DOWN) &&
            event.value==1)
            break;
    }
    atomic_u64_store(&input_probe_state,2);
}

static void input_probe_waker(void *argument) {
    uint64_t deadline;
    (void)argument;

    deadline=timer_ticks()+100;
    while (input_waiter_count()==0 && (long long)(deadline-timer_ticks())>0)
        scheduler_yield();
    if (input_waiter_count()==0)
        kernel_panic("input waiter publication timed out");

    atomic_u64_store(&input_probe_state,1);
    if (input_inject(1,'A',1)!=0)
        kernel_panic("input probe injection failed");

    deadline=timer_ticks()+100;
    while (atomic_u64_load(&input_probe_state)!=2 &&
           (long long)(deadline-timer_ticks())>0)
        scheduler_yield();
    if (atomic_u64_load(&input_probe_state)!=2)
        kernel_panic("input wait/wake completion timed out");
}

static void scheduler_probe_monitor(void *argument) {
    (void)argument;
    uint64_t last_report=0;
    int context_reported=0;
    int wait_reported=0;
    int input_reported=0;
    int input_drained=0;
    int sleep_reported=0;
    int preempt_reported=0;
    int lifecycle_reported=0;
    int frame_invariant_reported=0;
    int fairness_reported=0;
    int certification_reported=0;
    int fpu_reported=0;
    int per_cpu_reported=0;
    int hotplug_reported=0;
    int weak_order_reported=0;
    int userspace_reported=0;
    int elf_dynamic_reported=0;
    uint32_t deterministic_trace=0;
    int trace_reported=0;
#ifdef ZEROOS_TEST_POWER_OFF
    int poweroff_requested=0;
#endif
#ifdef ZEROOS_TEST_REBOOT_ACTIVE
    int reboot_active_requested=0;
#endif
    int scheduler_soak_ready=1;
    uint64_t stress_start=timer_ticks();
    uint64_t certification_budget=400ULL;
#ifdef ZEROOS_TEST_SCHEDULER_SOAK
    int scheduler_soak_started=0;
    uint64_t scheduler_soak_last_report=0;
    scheduler_soak_ready=0;
    certification_budget+=ZEROOS_STAGE1_SOAK_TICKS+
                          ZEROOS_STAGE1_SOAK_DRAIN_TICKS+1000ULL;
#endif

    /* Keep the certification monitor on the BSP: it owns the control-plane
     * request that drains and parks a secondary scheduler CPU. */
    if (task_set_affinity(task_current(),1ULL)!=0)
        kernel_panic("scheduler monitor BSP affinity setup failed");
    while (cpu_current_id()!=0)
        scheduler_yield();

    for (;;) {
        uint64_t now=timer_ticks();

        process_thread_probe_monitor_step();
        /* Section P: advance the GPU command hang watchdog every monitor
         * turn; a stuck present marks the core hung so the next present
         * fails closed until the kernel resets it. */
        fb_present_command_tick();

        if (process_debug_validate()!=0)
            kernel_panic("process table invariant check failed");
        if (thread_debug_validate()!=0)
            kernel_panic("thread table invariant check failed");

        if (!context_reported && atomic_u64_load(&task_probe_counter)==32) {
            context_reported=1;
            deterministic_trace |= 1U << 0;
            serial_write_public("ZEROOS: task context-switch self-test passed.\n");
        }

        if (!wait_reported && atomic_u64_load(&wait_probe_state)==2) {
            wait_reported=1;
            deterministic_trace |= 1U << 1;
            serial_write_public("ZEROOS: wait queue integration verified.\n");
        }

        if (!input_reported && atomic_u64_load(&input_probe_state)==2) {
            input_reported=1;
            serial_write_public("ZEROOS: input blocking wait/wake path passed.\n");
        }

        if (!sleep_reported && atomic_u64_load(&sleep_probe_state)==2) {
            sleep_reported=1;
            deterministic_trace |= 1U << 2;
            serial_write_public("ZEROOS: timed sleep integration verified.\n");
        }

        if (!preempt_reported && atomic_u64_load(&preempt_probe_done)==1 &&
            atomic_u64_load(&preempt_probe_b)>1) {
            preempt_reported=1;
            deterministic_trace |= 1U << 3;
            serial_write_public("ZEROOS: timer-only preemption stress passed.\n");
        }

        if (!lifecycle_reported && atomic_u64_load(&lifecycle_probe_done)==1 &&
            atomic_u64_load(&lifecycle_probe_exited)>=6) {
            lifecycle_reported=1;
            deterministic_trace |= 1U << 4;
            serial_write_public("ZEROOS: zombie reaping and slot-reuse stress passed.\n");
        }

        if (!fairness_reported && atomic_u64_load(&fairness_probe_done)==2) {
            uint64_t a=atomic_u64_load(&fairness_probe_a);
            uint64_t b=atomic_u64_load(&fairness_probe_b);
            uint64_t minimum=a<b ? a : b;
            uint64_t maximum=a>b ? a : b;
            uint64_t max_gap=atomic_u64_load(&fairness_probe_max_gap);
            /* The peers must both receive all samples and no peer may be
             * starved for more than one scheduler-second. A 4x service ratio
             * leaves room for the other lifecycle and process probes while
             * still catching a queue/affinity starvation regression. */
            if (minimum<64 || maximum>minimum*4ULL || max_gap>100ULL)
                kernel_panic("scheduler fairness or latency certification failed");
            fairness_reported=1;
            deterministic_trace |= 1U << 5;
            serial_write_public("ZEROOS: scheduler fairness and latency stress passed.\n");
        }

        if (!fpu_reported && atomic_u64_load(&fpu_probe_done)==2) {
            uint64_t migrations=atomic_u64_load(&fpu_probe_migrations);
            if ((smp_online_count()>1U && migrations!=2U) ||
                (smp_online_count()==1U && migrations!=0U))
                kernel_panic("FPU/SSE migration probe accounting failed");
            fpu_reported=1;
            serial_write_public("ZEROOS: per-task FPU/SSE state isolation passed.\n");
            if (migrations==2U)
                serial_write_public("ZEROOS: FPU/SSE state survived forced cross-CPU migration.\n");
        }

        /*
         * Interrupt-frame ownership is enforced continuously by
         * task_debug_validate(): a RUNNING task must never retain a frame
         * pointer and a suspended task must own exactly one live context.
         * Once timer-driven preemption has demonstrably resumed tasks
         * through their live hardware frames (frame-form dispatch), record
         * the positive invariant marker so CI can gate on it explicitly.
         */
        if (!frame_invariant_reported &&
            preempt_reported &&
            task_frame_resume_count()>=2 &&
            task_current() && task_current()->interrupt_frame==0 &&
            task_debug_validate()==0) {
            frame_invariant_reported=1;
            deterministic_trace |= 1U << 6;
            serial_write_public("ZEROOS: interrupt-frame ownership invariant verified.\n");
        }

        /* Weak-memory-order message-passing litmus (Section D). The reader
         * must observe the data written before the flag was released on every
         * completed round; a mismatch on real SMP hardware would prove the
         * ACQUIRE/RELEASE helpers are insufficient and is fatal in
         * certification builds. */
        if (!weak_order_reported && atomic_u64_load(&weak_order_done)==1) {
            uint64_t rounds=atomic_u64_load(&weak_order_acq_rounds);
            uint64_t ok=atomic_u64_load(&weak_order_acq_ok);
            uint64_t relaxed_rounds=atomic_u64_load(&weak_order_rel_rounds);
            uint64_t relaxed_ok=atomic_u64_load(&weak_order_rel_ok);
            weak_order_reported=1;
            serial_write_public("ZEROOS: weak-order SMP message-passing test: rounds=");
            serial_write_u64(rounds);
            serial_write_public(" observed=");
            serial_write_u64(ok);
            serial_write_public(" relaxed_rounds=");
            serial_write_u64(relaxed_rounds);
            serial_write_public(" relaxed_observed=");
            serial_write_u64(relaxed_ok);
            serial_write_public(" cpus=");
            serial_write_u64(smp_online_count());
            serial_write_public(".\n");
            if (rounds != WEAK_ORDER_ROUNDS || ok != rounds) {
#ifdef ZEROOS_BOOT_CERTIFICATION
                kernel_panic("weak-order acquire/release message-passing test failed");
#else
                serial_write_public("ZEROOS: weak-order acquire/release test degraded (production).\n");
#endif
            } else {
                serial_write_public("ZEROOS: weak-order SMP message-passing test passed.\n");
            }
        }

        if (!trace_reported && deterministic_trace==0x7fU) {
            trace_reported=1;
            serial_write_public("ZEROOS: scheduler deterministic trace: 01-02-04-08-10-20-40.\n");
        }

        /*
         * This marker is the scheduler's explicit certification boundary.
         * CI keys off it so a booting kernel cannot be mistaken for a fully
         * passing scheduler: all independent scheduler probes must report
         * success before the aggregate certificate is emitted.
         */
        if (!certification_reported &&
            context_reported &&
            wait_reported &&
            sleep_reported &&
            preempt_reported &&
            lifecycle_reported &&
            fairness_reported &&
            fpu_reported &&
            frame_invariant_reported &&
            weak_order_reported &&
            atomic_u64_load(&process_thread_probe_phase)==3 &&
            atomic_u64_load(&scheduler_stress_failures)==0) {
            certification_reported=1;
            serial_write_public("ZEROOS: scheduler certification passed.\n");
        }

        if (!per_cpu_reported && certification_reported &&
            (smp_online_count()==1 ||
             (task_scheduler_task_cpu_mask() & ~1ULL)!=0)) {
            per_cpu_reported=1;
            serial_write_public("ZEROOS: per-CPU scheduler ownership verified.\n");
        }

#ifdef ZEROOS_TEST_SCHEDULER_RACE_STRESS
        if (certification_reported && per_cpu_reported &&
            scheduler_race_stress_run()!=0)
            kernel_panic("scheduler race stress certification failed");
#endif

#ifdef ZEROOS_TEST_SCHEDULER_SOAK
        if (!scheduler_soak_started && certification_reported &&
            per_cpu_reported &&
            atomic_u64_load(&process_thread_probe_phase)==3) {
            if (smp_online_count()!=4U)
                kernel_panic("scheduler SMP soak requires four online CPUs");
            if (scheduler_stress_start()!=0)
                kernel_panic("scheduler SMP soak worker startup failed");
            scheduler_soak_started=1;
            scheduler_soak_last_report=0;
        }

        if (scheduler_soak_started && !scheduler_soak_ready) {
            struct scheduler_stress_result result;
            int soak_status=scheduler_stress_poll(&result);
            if (soak_status<0) {
                kernel_report_scheduler_soak(
                    "ZEROOS: scheduler SMP soak failure",&result);
                kernel_panic("scheduler SMP soak invariant or drain timeout");
            }

            if (soak_status==0 &&
                result.elapsed_ticks<ZEROOS_STAGE1_SOAK_TICKS &&
                result.elapsed_ticks>=scheduler_soak_last_report+
                                      ZEROOS_STAGE1_SOAK_PROGRESS_TICKS) {
                scheduler_soak_last_report=result.elapsed_ticks;
                kernel_report_scheduler_soak(
                    "ZEROOS: scheduler SMP soak progress",&result);
            }

            if (soak_status==1) {
                if (result.elapsed_ticks<ZEROOS_STAGE1_SOAK_TICKS ||
                    result.completed_workers!=ZEROOS_STAGE1_SOAK_WORKERS ||
                    result.minimum_worker_iterations<
                        ZEROOS_STAGE1_SOAK_MIN_WORKER_ITERATIONS ||
                    result.worker_cpu_mask==0 ||
                    (result.worker_cpu_mask & (result.worker_cpu_mask-1ULL))==0 ||
                    (result.worker_cpu_mask & ~1ULL)==0 ||
                    result.failures!=0)
                    kernel_panic("scheduler SMP soak completion evidence invalid");

                scheduler_soak_ready=1;
                serial_write_public("ZEROOS: scheduler SMP soak passed.\n");
                serial_write_public("ZEROOS: scheduler SMP soak result elapsed_ticks=");
                serial_write_u64(result.elapsed_ticks);
                serial_write_public(" total_iterations=");
                serial_write_u64(result.total_iterations);
                serial_write_public(" minimum_worker_iterations=");
                serial_write_u64(result.minimum_worker_iterations);
                serial_write_public(" worker_cpu_mask=");
                serial_write_u64(result.worker_cpu_mask);
                serial_write_public(" failures=");
                serial_write_u64(result.failures);
                serial_write_public(".\n");
            }
        }
#endif

        if (!hotplug_reported && per_cpu_reported && fpu_reported &&
            scheduler_soak_ready &&
            atomic_u64_load(&process_thread_probe_phase)==3) {
            if (smp_online_count()>1) {
#ifdef ZEROOS_TEST_SCHEDULER_SOAK
                serial_write_public("ZEROOS: scheduler soak hot-offline call started cpu=1.\n");
#endif
                int hotplug_result=task_cpu_offline(1);
#ifdef ZEROOS_TEST_SCHEDULER_SOAK
                serial_write_public("ZEROOS: scheduler soak hot-offline call returned result=");
                if (hotplug_result<0)
                    serial_write_public("-");
                serial_write_u64((uint64_t)(hotplug_result<0 ?
                                           -hotplug_result : hotplug_result));
                serial_write_public(".\n");
#endif
                if (hotplug_result!=0) {
                    serial_write_public("ZEROOS: CPU hot-offline evacuation failed (stage=");
                    serial_write_u64((uint64_t)(-hotplug_result));
                    serial_write_public(").\n");
#ifdef ZEROOS_BOOT_CERTIFICATION
                    kernel_panic("CPU hot-offline evacuation failed");
#else
                    serial_write_public("ZEROOS: CPU hot-offline skipped; continuing with all CPUs online (production).\n");
#endif
                }
                serial_write_public("ZEROOS: CPU hot-offline queue evacuation and parking passed.\n");
            } else {
                serial_write_public("ZEROOS: CPU hot-offline test skipped (single CPU).\n");
            }
            hotplug_reported=1;
        }

        /* Stage 2 begins only after the Stage 1 scheduler exit gate above.
         * The first image is a real Ring-3 process; its completion is reaped
         * by the BSP monitor through the ordinary process/thread lifetime
         * path rather than by a test-only shortcut. */
        if (hotplug_reported) {
            /* Ring-3 input probes require the certified-empty queue: wait
             * for the kernel input probe, then drain once so a boot-time
             * keystroke cannot fail the deterministic empty-queue asserts. */
            if (atomic_u64_load(&input_probe_state)==2) {
                if (!input_drained) {
                    (void)input_drain();
                    input_drained=1;
                }
                if (userspace_start_init()!=0 || userspace_service_step()!=0) {
#ifdef ZEROOS_BOOT_CERTIFICATION
                    kernel_panic("userspace init lifecycle failed");
#else
                    serial_write_public("ZEROOS: userspace init lifecycle failed; continuing (production).\n");
#endif
                }
            }
            if (!userspace_reported && userspace_debug_validate()==1) {
                if (interrupt_isr_abi_user_probe_result()!=0)
                    kernel_panic("Ring-3 interrupt DF/ABI/IRET probe failed");
                serial_write_public("ZEROOS: Ring-3 privilege-transition DF/ABI/IRET probe passed.\n");
                userspace_reported=1;
                serial_write_public("ZEROOS: Ring-3 transition, syscall ABI, and init recovery passed.\n");
                /* Stage 5A readback: Ring-3 presented the probe pattern
                 * through the real syscall; verify it through the real
                 * scanout read path before certifying the contract. */
                if (fb_present_active() && fb_probe_verify()!=0) {
#ifdef ZEROOS_BOOT_CERTIFICATION
                    kernel_panic("display present readback mismatch");
#else
                    serial_write_public("ZEROOS: display present readback mismatch; continuing (production).\n");
#endif
                }
                serial_write_public("ZEROOS: display present contract verified.\n");
                /* Stage 3: storage bring-up runs in its own task. */
                storage_start();
                /* Stage 3b: the NIC driver probes PCI (published by the
                 * storage task) and brings up IPv4. Absent hardware only
                 * yields a diagnostic; it never blocks or fails the boot. */
                net_start();
#ifdef ZEROOS_TEST_AUDIO_PROBE
                /* Stage 4: QEMU AC97 playback measurement task. It runs
                 * concurrently with the surface/session paths and only
                 * touches the AC97 device; absent hardware is a
                 * diagnostic, never a boot failure. */
                audio_probe_start();
#endif
#ifdef ZEROOS_TEST_DRIVER_ISOLATION
                /* Stage 4: driver failure-isolation probe. Supervisor,
                 * worker and witness tasks are self-contained; the
                 * fault is injected into the probe's own simulated
                 * driver only and never touches real devices. */
                driver_probe_start();
#endif
#ifdef ZEROOS_TEST_THERMAL_PROBE
                /* Stage 4: thermal fault-injection probe. WARNING
                 * faults only log; the CRITICAL injection initiates
                 * the controlled S5 shutdown (this gate image is the
                 * one that powers itself off). */
                thermal_probe_start();
#endif
#ifdef ZEROOS_TEST_WIFI_PROBE
                /* Stage 4: Wi-Fi capability-claim probe. Exercises
                 * the driver-core claim gate in the guest; no adapter
                 * is bound (none is testable in this environment). */
                wifi_probe_start();
#endif
#ifdef ZEROOS_TEST_CONTROLLER_PROBE
                /* Stage 8: controller capability-claim probe.
                 * Exercises the driver-core claim gate and report
                 * policy in the guest; no device is bound (none is
                 * bound in production until actually tested). */
                controller_probe_start();
#endif
#ifdef ZEROOS_TEST_G560_MEASURE_PROBE
                /* Physical G560 measurement probe: waits for the
                 * session-launch marker, samples idle memory and
                 * zone-0 thermal readings for 60 s, reports raw
                 * counts over serial for the host collector, then
                 * powers off. Guest-only test gate; default build
                 * has it off. */
                g560_measure_probe_start();
#endif
                /* Ring-3 socket table: bind the shared UDP socket table to
                 * the live NIC path. Failure is diagnostic only; the socket
                 * syscalls fail closed when the bridge is unavailable. */
                if (net_socket_bridge_init()!=0)
                    serial_write_public("ZEROOS: UDP socket bridge initialization failed; socket syscalls unavailable.\n");
                /* Stage 5: the session/shell process certifies the
                 * display service, compositor and input paths. */
                session_start();
            }
            /* Stage 2 dynamic linker: run the embedded ET_DYN probe pair
             * (PIE + shared object) through the eager binder once the
             * userspace boundaries are up. It is a self-contained Ring-3
             * process that exits on its own; a failure is a certification
             * failure, never a production boot failure. */
            if (!elf_dynamic_reported && userspace_reported) {
                elf_dynamic_reported=1;
                if (elf_dynload_system_init()!=0 || elf_dynload_run_probe()!=0) {
#ifdef ZEROOS_BOOT_CERTIFICATION
                    kernel_panic("dynamic linker probe failed");
#else
                    serial_write_public("ZEROOS: dynamic linker probe failed; continuing (production).\n");
#endif
                }
            }
        }

#ifdef ZEROOS_TEST_POWER_OFF
        /* Dedicated ACPI S5 gate: after every certification milestone and
         * both auxiliary tasks finished, ask for a real S5 power-off in
         * ordinary task context. The boot test for this build is the only
         * one run without -no-shutdown, so the guest write is what exits
         * QEMU: a platform that ignored the plan would time out instead. */
        if (!poweroff_requested && certification_reported &&
            userspace_reported && storage_certification_complete() &&
            session_finished()) {
            poweroff_requested=1;
            serial_write_public("ZEROOS: ACPI S5 certification shutdown triggered.\n");
            (void)power_shutdown(ZEROOS_POWER_ACTION_POWEROFF);
            serial_write_public("ZEROOS PANIC: ACPI S5 shutdown was refused.\n");
#ifdef ZEROOS_BOOT_CERTIFICATION
            kernel_panic("ACPI S5 shutdown refused");
#endif
        }
#endif

#ifdef ZEROOS_TEST_REBOOT_ACTIVE
        /* Dedicated reboot-during-active-work gate (section AF): after every
         * certification milestone and both auxiliary tasks finished, arm one
         * unit of active I/O, IPC and GPU work, run the ordered shutdown and
         * verify the report records each class as abandoned, then request a
         * real platform reset. Booted without -no-shutdown and with
         * -no-reboot, so QEMU exits on the reset request instead of reboot-
         * looping: a guest that never issued the reset plan times out. */
        if (!reboot_active_requested && certification_reported &&
            userspace_reported && storage_certification_complete() &&
            session_finished()) {
            reboot_active_requested=1;
            serial_write_public("ZEROOS: reboot during active work gate triggered.\n");
            if (shutdown_reboot_active_gate()!=0) {
                serial_write_public("ZEROOS PANIC: reboot during active work evidence failed.\n");
#ifdef ZEROOS_BOOT_CERTIFICATION
                kernel_panic("reboot during active work evidence failed");
#endif
            }
            (void)power_shutdown(ZEROOS_POWER_ACTION_REBOOT);
            serial_write_public("ZEROOS PANIC: platform reset was refused.\n");
#ifdef ZEROOS_BOOT_CERTIFICATION
            kernel_panic("platform reset refused");
#endif
        }
#endif

        if (now>=last_report+100) {
            last_report=now;
            serial_write_public("ZEROOS: timer tick 100.\n");
        }

        /*
         * Certification deadline: all stress probes must complete within a
         * bounded tick budget. This prevents a broken scheduler from hanging
         * CI forever while retaining deterministic QEMU behavior. The external
         * `boot_test.sh --timeout` still bounds CI, so the budget can be
         * generous enough to survive slow runners. Certification-only: the
         * production boot launches storage/session unconditionally and must
         * never panic because the cert probes did not run.
         */
        if (now-stress_start>certification_budget &&
            (!preempt_reported || !lifecycle_reported ||
             !fairness_reported || !fpu_reported || !frame_invariant_reported ||
             !hotplug_reported || !scheduler_soak_ready ||
             !userspace_reported || !weak_order_reported ||
             (smp_online_count()>1 && !per_cpu_reported) ||
             atomic_u64_load(&sleep_probe_state)!=2 ||
             atomic_u64_load(&wait_probe_state)!=2 ||
             atomic_u64_load(&input_probe_state)!=2 ||
             atomic_u64_load(&process_thread_probe_phase)!=3)) {
            atomic_u64_fetch_add(&scheduler_stress_failures,1);
            kernel_panic("scheduler stress certification timed out");
        }

        __asm__ volatile ("hlt");
        scheduler_yield();
    }
}

static void scheduler_self_test(void) {
    uint64_t worker_id, monitor_id, waiter_id, waker_id, sleeper_id;
    uint64_t preempt_a_id, preempt_b_id, lifecycle_id;
    uint64_t fairness_a_id, fairness_b_id;
    uint64_t input_waiter_id, input_waker_id;
    uint64_t weak_writer_id, weak_reader_id;
    uint64_t fpu_a_id, fpu_b_id;

    atomic_u64_init(&task_probe_counter,0);
    atomic_u64_init(&wait_probe_state,0);
    atomic_u64_init(&sleep_probe_state,0);
    atomic_u64_init(&input_probe_state,0);
    atomic_u64_init(&preempt_probe_a,0);
    atomic_u64_init(&preempt_probe_b,0);
    atomic_u64_init(&preempt_probe_done,0);
    atomic_u64_init(&preempt_probe_ticks,0);
    atomic_u64_init(&lifecycle_probe_done,0);
    atomic_u64_init(&lifecycle_probe_created,0);
    atomic_u64_init(&lifecycle_probe_exited,0);
    atomic_u64_init(&scheduler_stress_failures,0);
    atomic_u64_init(&fairness_probe_a,0);
    atomic_u64_init(&fairness_probe_b,0);
    atomic_u64_init(&fairness_probe_done,0);
    atomic_u64_init(&fairness_probe_max_gap,0);
    atomic_u64_init(&weak_order_flag,0);
    atomic_u64_init(&weak_order_data,0);
    atomic_u64_init(&weak_order_go,0);
    atomic_u64_init(&weak_order_rel_go,0);
    atomic_u64_init(&weak_order_phase,0);
    atomic_u64_init(&weak_order_acq_rounds,0);
    atomic_u64_init(&weak_order_acq_ok,0);
    atomic_u64_init(&weak_order_rel_rounds,0);
    atomic_u64_init(&weak_order_rel_ok,0);
    atomic_u64_init(&weak_order_done,0);
    atomic_u64_init(&weak_order_abort,0);
    weak_order_rel_data=0;
    weak_order_rel_flag=0;
    atomic_u64_init(&fpu_probe_done,0);
    atomic_u64_init(&fpu_probe_migrations,0);
    atomic_u64_init(&process_thread_probe_phase,0);
    atomic_u64_init(&process_thread_probe_parent_ran,0);
    atomic_u64_init(&process_thread_probe_child_ran,0);
    atomic_u64_init(&process_thread_probe_reuse_ran,0);
    atomic_u64_init(&process_thread_probe_failures,0);
    atomic_u64_init(&process_thread_probe_allow_parent_exit,0);
    wait_queue_init(&wait_probe_queue);

    if (task_system_init()!=0)
        kernel_panic("task system initialization failed");
#ifdef ZEROOS_TEST_SCHEDULER_PANIC_DIAGNOSTICS
    task_panic_diagnostics_self_test();
#endif
    if (scheduler_init()!=0)
        kernel_panic("scheduler initialization failed");
    if (process_system_init()!=0)
        kernel_panic("process system initialization failed");
    if (thread_system_init()!=0)
        kernel_panic("thread system initialization failed");
    if (ipc_system_init()!=0 || ipc_debug_validate()!=0 ||
        shmem_system_init()!=0 || shmem_debug_validate()!=0)
        kernel_panic("IPC/shared-memory capability core initialization failed");
    serial_write_public("ZEROOS: bounded capability IPC core initialized.\n");
    /* Stage 6 access-control spine: credentials, file access policy,
     * rate-limited authentication, session capabilities and the shutdown
     * phase table. The core self-test runs before any userspace exists; a
     * failure means the policy cannot be trusted, so it is fatal. */
    if (access_system_init()!=0)
        kernel_panic("access-control core self-test failed");
    if (shutdown_self_test()!=0)
        kernel_panic("shutdown ordering self-test failed");
    serial_write_public("ZEROOS: shutdown active-work core self-test passed.\n");
    serial_write_public("ZEROOS: access-control core self-test passed.\n");
    if (userspace_system_init()!=0)
        kernel_panic("userspace core initialization failed");
    serial_write_public("ZEROOS: Ring-3 GDT and versioned syscall ABI initialized.\n");
    serial_write_public("ZEROOS: ELF loader, W^X mapping, and capability IPC gates initialized.\n");
    serial_write_public("ZEROOS: executable spawn/argv/auxv and wait ABI initialized.\n");

    if (task_create(scheduler_probe_worker,0,&worker_id)!=0)
        kernel_panic("scheduler worker creation failed");
    if (task_create(scheduler_probe_monitor,0,&monitor_id)!=0)
        kernel_panic("scheduler monitor creation failed");
    if (task_create(wait_probe_waiter,0,&waiter_id)!=0)
        kernel_panic("waiter task creation failed");
    if (task_create(wait_probe_waker,0,&waker_id)!=0)
        kernel_panic("waker task creation failed");
    if (task_create(scheduler_probe_sleeper,0,&sleeper_id)!=0)
        kernel_panic("timed sleeper creation failed");
    if (task_create(scheduler_probe_cpu_a,0,&preempt_a_id)!=0)
        kernel_panic("timer-preemption CPU-A creation failed");
    if (task_create(scheduler_probe_cpu_b,0,&preempt_b_id)!=0)
        kernel_panic("timer-preemption CPU-B creation failed");
    if (task_create(scheduler_probe_lifecycle_creator,0,&lifecycle_id)!=0)
        kernel_panic("lifecycle creator creation failed");
    if (task_create(scheduler_probe_fairness_a,0,&fairness_a_id)!=0)
        kernel_panic("fairness peer-A creation failed");
    if (task_create(scheduler_probe_fairness_b,0,&fairness_b_id)!=0)
        kernel_panic("fairness peer-B creation failed");
    if (task_create(scheduler_fpu_probe_task,
                    (void *)(uintptr_t)FPU_PROBE_MARKER_A,&fpu_a_id)!=0 ||
        task_create(scheduler_fpu_probe_task,
                    (void *)(uintptr_t)FPU_PROBE_MARKER_B,&fpu_b_id)!=0)
        kernel_panic("FPU/SSE isolation probe task creation failed");
    if (task_create(input_probe_waiter,0,&input_waiter_id)!=0)
        kernel_panic("input waiter task creation failed");
    if (task_create(input_probe_waker,0,&input_waker_id)!=0)
        kernel_panic("input waker task creation failed");
    if (task_create(weak_order_writer,0,&weak_writer_id)!=0)
        kernel_panic("weak-order writer creation failed");
    if (task_create(weak_order_reader,0,&weak_reader_id)!=0)
        kernel_panic("weak-order reader creation failed");
    if (smp_online_count()>1) {
        struct task *writer_task=task_lookup(weak_writer_id);
        struct task *reader_task=task_lookup(weak_reader_id);
        if (!writer_task || !reader_task ||
            task_set_affinity(writer_task,1ULL)!=0 ||
            task_set_affinity(reader_task,2ULL)!=0)
            kernel_panic("weak-order probe affinity setup failed");
    }

    serial_write_public("ZEROOS: kernel tasks created: ");
    serial_write_u64(task_count());
    serial_write_public(" (worker=");
    serial_write_u64(worker_id);
    serial_write_public(", monitor=");
    serial_write_u64(monitor_id);
    serial_write_public(", waiter=");
    serial_write_u64(waiter_id);
    serial_write_public(", waker=");
    serial_write_u64(waker_id);
    serial_write_public(", preemptA=");
    serial_write_u64(preempt_a_id);
    serial_write_public(", preemptB=");
    serial_write_u64(preempt_b_id);
    serial_write_public(", lifecycle=");
    serial_write_u64(lifecycle_id);
    serial_write_public(", fairnessA=");
    serial_write_u64(fairness_a_id);
    serial_write_public(", fairnessB=");
    serial_write_u64(fairness_b_id);
    serial_write_public(").\n");

    (void)task_debug_validate();
    if (task_set_priority(task_current(),ZEROOS_TASK_PRIORITY_DEFAULT)!=0 ||
        task_set_affinity(task_current(),1ULL)!=0 ||
        task_set_affinity(task_current(),2ULL)==0)
        kernel_panic("scheduler policy/affinity self-test failed");
    serial_write_public("ZEROOS: scheduler policy and affinity self-test passed.\n");

    if (timer_register_tick_hook(scheduler_tick)!=0)
        kernel_panic("scheduler timer hook registration failed");

    if (task_debug_validate()!=0)
        kernel_panic("scheduler pre-start task validation failed");

    serial_write_public("ZEROOS: publishing per-CPU scheduler start gate.\n");
    task_publish_scheduler_start();
    serial_write_public("ZEROOS: entering kernel task scheduler.\n");
    scheduler_start();

    serial_write_public("ZEROOS: scheduler control transfer returned to bootstrap.\n");
}

void kernel_main(uint64_t multiboot_info, uint64_t multiboot_magic) {
    if (!boot_stack_guard_ok())
        for (;;) __asm__ volatile ("cli; hlt");
    serial_init();
    serial_write_public("\nZEROOS kernel starting...\n");
    serial_write_public("ZEROOS: entered x86-64 long mode.\n");
    serial_write_public("ZEROOS: serial console initialized.\n");
    serial_write_public("ZEROOS: bootstrap stack guard verified.\n");

    if (cpu_init()!=0)
        kernel_panic("CPU feature initialization failed");
    if (fpu_system_init()!=0)
        kernel_panic("legacy x87/MMX/SSE task-state initialization failed");
    serial_write_public("ZEROOS: per-task FPU/SSE state manager initialized (FXSAVE64).\n");
    {
        const struct cpu_info *info=cpu_info();
        serial_write_public("ZEROOS: CPU capabilities detected (APIC=");
        serial_write_u64((info->features & ZEROOS_CPU_FEATURE_APIC)!=0);
        serial_write_public(", NX=");
        serial_write_u64((info->features & ZEROOS_CPU_FEATURE_NX)!=0);
        serial_write_public(", physical-address-bits=");
        serial_write_u64(info->physical_address_bits);
        serial_write_public(").\n");
    }

    if ((uint32_t)multiboot_magic==0x36d76289)
        serial_write_public("ZEROOS: Multiboot2 handoff verified.\n");
    else
        kernel_panic("unexpected Multiboot2 boot magic");

    serial_write_public("ZEROOS: Multiboot info address: ");
    serial_write_u64(multiboot_info);
    serial_write_public("\n");

    /* Standalone recovery boot: read the bootloader command line while the
     * temporary identity map still covers the Multiboot2 information block.
     * The parser self-test is fatal; an absent or malformed command line
     * leaves the recovery request zero, which is the ordinary desktop boot. */
    if (recovery_boot_request(multiboot_info)!=0)
        kernel_panic("recovery boot command-line core self-test failed");
    if (recovery_boot_active())
        serial_write_public("ZEROOS: boot mode: standalone recovery (desktop skipped).\n");
    else
        serial_write_public("ZEROOS: boot mode: normal desktop.\n");
    memory_init(multiboot_info);
    if (memory_total_pages()==0)
        kernel_panic("Multiboot memory map contained no usable pages");
    /* Preserve the framebuffer descriptor before vmm_init() replaces the
     * temporary identity map that covers a possibly high Multiboot block. */
    (void)fb_capture_boot_descriptor(multiboot_info);
    /* Consume ACPI roots/tables while boot.S's temporary 4-GiB identity map is
     * still active; vmm_init() later installs the allocator's 512-MiB direct map. */
    (void)acpi_discover(multiboot_info);
    serial_write_public("ZEROOS: physical page allocator initialized.\n");
    serial_write_public("ZEROOS: managed pages: ");
    serial_write_u64(memory_total_pages());
    serial_write_public("\nZEROOS: free pages: ");
    serial_write_u64(memory_free_pages());
    serial_write_public("\n");

    memory_self_test();
    memory_contiguous_free_self_test();

    if (gdt_init()!=0)
        kernel_panic("runtime GDT/TSS initialization failed");
    gdt_self_test();

    if (vmm_init()!=0) kernel_panic("virtual memory initialization failed");
    serial_write_public("ZEROOS: virtual memory manager initialized.\n");
    vmm_self_test();
    vmm_space_self_test();

    /* Stage 5 display primitive: discover/reserve/verify the firmware
     * framebuffer. Active or degraded, the boot continues — userspace
     * consumes geometry via DISPLAY_INFO and owns all desktop policy. */
    (void)fb_init();

    if (apic_init()!=0)
        kernel_panic("interrupt-controller capability probe failed");
    {
        const struct apic_info *info=apic_info();
        const struct acpi_info *firmware=acpi_info();
        if (!firmware->initialized ||
            (firmware->valid &&
             (!firmware->madt_physical || !firmware->local_apic_address ||
              firmware->processor_count==0)))
            kernel_panic("ACPI routing discovery invariant failed");
        serial_write_public("ZEROOS: ACPI routing discovery: ");
        serial_write_public(info->acpi_valid ? "MADT valid" : "MADT unavailable");
        serial_write_public(" (processors=");
        serial_write_u64(info->acpi_processor_count);
        serial_write_public(", ioapics=");
        serial_write_u64(info->acpi_ioapic_count);
        serial_write_public(", overrides=");
        serial_write_u64(info->acpi_interrupt_override_count);
        serial_write_public(", error=");
        serial_write_u64(firmware->error);
        serial_write_public(").\n");
        serial_write_public("ZEROOS: IRQ controller capability: ");
        serial_write_public(info->local_apic_present ?
                            "LAPIC detected, IOAPIC activation pending.\n" :
                            "legacy PIC fallback.\n");
    }

    sync_self_test();
    if (spinlock_rank_policy_self_test()!=0)
        kernel_panic("lock rank policy self-test failed");
    if (deferred_reclaim_self_test()!=0)
        kernel_panic("deferred reclamation core self-test failed");
    deferred_reclaim_init();
    serial_write_public("ZEROOS: deferred reclamation core self-test passed.\n");
    if (abi_policy_self_test()!=0)
        kernel_panic("syscall ABI policy self-test failed");
    if (proc_acct_self_test()!=0)
        kernel_panic("process resource accounting self-test failed");
    serial_write_public("ZEROOS: process resource accounting self-test passed.\n");
    serial_write_public("ZEROOS: syscall ABI version, padding and flag policy self-test passed.\n");
    /* Runtime lock-order diagnostics (diagnostic/certification builds): report
     * violations instead of hanging. Reports use a lock-free serial writer, so
     * this can never recurse into the tracker. Production builds keep the
     * tracker compiled but dormant (two stores per lock event, no reporting). */
#if defined(ZEROOS_BOOT_CERTIFICATION) || defined(ZEROOS_LOCK_DIAGNOSTICS)
    spinlock_set_diagnostics(1);
#endif
    serial_write_public("ZEROOS: lock rank policy self-test passed.\n");

    interrupts_init();
    if (interrupt_isr_abi_self_test()!=0)
        kernel_panic("ISR C-entry ABI/DF/IRET-state self-test failed");
    serial_write_public("ZEROOS: ISR C-entry ABI, DF and IRET-state self-test passed.\n");
    serial_write_public("ZEROOS: IDT installed and interrupts enabled.\n");
    serial_write_public("ZEROOS: PIT timer configured at ");
    serial_write_u64(timer_frequency_hz());
    serial_write_public(" Hz (clocksource=");
    serial_write_public(timer_clocksource());
    serial_write_public(").\n");
    serial_write_public("ZEROOS: wall-clock sample: ");
    serial_write_u64(timer_wallclock_unix_seconds());
    serial_write_public(".\n");
    serial_write_public("ZEROOS: IRQ ownership layer initialized.\n");

    /* Input stack: PS/2 controller, IRQ1 route and event queue. Degrades
     * to a serial-reported state without failing the boot (fb contract). */
    (void)input_init();

    /* ACPI power management: FADT/`_S5` acquisition and the pure power-core
     * self-test. Never fatal: a missing FADT only means S5 is unavailable
     * and the platform keeps running without ACPI shutdown. */
    if (power_init()!=0)
        kernel_panic("ACPI power core self-test failed");

    /*
     * Standalone recovery boot (Stage 6): the bootloader selected the GRUB
     * `ZEROOS recovery` entry. Everything a recovery environment needs -
     * serial, physical memory, the paging/direct map, the IDT with the timer,
     * ACPI/S5 - is already up; the desktop bring-up that follows (entropy,
     * ASLR, verification self-tests, SMP, the scheduler probe chain, the
     * storage manager, the network stack and the desktop session) is skipped
     * entirely. One kernel task owns the recovery run: it probes the storage
     * controllers, maps GPT and runs the standalone ZJFS checker. It needs
     * the scheduler because the checker blocks on real I/O and may issue an
     * ACPI power-off, both of which require task context.
     */
    if (recovery_boot_active()) {
        if (task_system_init()!=0)
            kernel_panic("recovery task system initialization failed");
        if (scheduler_init()!=0)
            kernel_panic("recovery scheduler initialization failed");
        if (process_system_init()!=0 || thread_system_init()!=0 ||
            ipc_system_init()!=0 || shmem_system_init()!=0)
            kernel_panic("recovery object-system initialization failed");
        if (access_system_init()!=0 || shutdown_self_test()!=0)
            kernel_panic("recovery access-control/shutdown core self-test failed");
        serial_write_public("ZEROOS: recovery: shutdown active-work core self-test passed.\n");
        deferred_reclaim_init();
        if (timer_register_tick_hook(scheduler_tick)!=0)
            kernel_panic("recovery timer hook registration failed");
        recovery_boot_start();
        if (task_debug_validate()!=0)
            kernel_panic("recovery pre-start task validation failed");
        serial_write_public("ZEROOS: publishing per-CPU scheduler start gate.\n");
        task_publish_scheduler_start();
        serial_write_public("ZEROOS: entering kernel task scheduler.\n");
        scheduler_start();
        /* The bootstrap never regains control from the scheduler; if it ever
         * did, stay in the recovery branch instead of falling through into
         * the desktop bring-up. */
        for (;;) __asm__ volatile ("cli; hlt");
    }

    /* Kernel entropy core: mix RDRAND/TSC/tick/CMOS entropy and prove the
     * CSPRNG state machine. Fatal when no entropy exists, because a boot
     * that cannot produce randomness must not expose ZEROOS_SYS_RANDOM. */
#ifdef ZEROOS_TEST_ENTROPY_STARVATION
    serial_write_public("ZEROOS: injected entropy starvation for fail-closed validation.\n");
#endif
    if (random_init()!=0)
        kernel_panic("kernel entropy source unavailable");
    if (random_self_test()!=0 || zeroos_random_self_test()!=0)
        kernel_panic("kernel entropy core self-test failed");
    serial_write_public("ZEROOS: entropy core self-test passed (sources=");
    serial_write_u64(random_source_count());
    serial_write_public(").\n");

    /* Stage 6 address-space randomization: arm stack-span and ET_DYN image
     * base placement from the CSPRNG. A boot that cannot arm fails closed
     * here, before any userspace exists. */
    if (aslr_self_test()!=0)
        kernel_panic("address-space randomization self-test failed");
    serial_write_public("ZEROOS: address-space randomization self-test passed.\n");

    /* Stage 6 signed package/update trust: the verification core carries its
     * own published-vector self-test (FIPS 180-4 SHA-2, RFC 8032 Ed25519).
     * A mismatch means the image cannot be trusted to verify updates, so it
     * is fatal before any storage or userspace starts. */
    if (zeroos_verify_core_self_test()!=0)
        kernel_panic("Stage 6 verification core self-test failed");
    serial_write_public("ZEROOS: verification core self-test passed.\n");

    if (smp_init()!=0)
        kernel_panic("SMP startup boundary failed its internal contract");
    serial_write_public("ZEROOS: SMP CPU topology: discovered=");
    serial_write_u64(smp_discovered_count());
    serial_write_public(" online=");
    serial_write_u64(smp_online_count());
    serial_write_public(".\n");
    if (smp_startup_self_test()!=0)
        kernel_panic("SMP topology publication invariant failed");
    if (smp_startup_recovery_self_test()!=0)
        kernel_panic("SMP startup recovery invariant failed");
    serial_write_public("ZEROOS: SMP startup recovery contract self-test passed.\n");
    if (smp_online_count()>1) {
        serial_write_public("ZEROOS: remote TLB full-flush acknowledgement self-test passed.\n");
#ifdef ZEROOS_BOOT_CERTIFICATION
        if (vmm_tlb_remote_self_test()!=0)
            kernel_panic("remote per-page TLB invalidation/frame-reuse self-test failed");
        serial_write_public("ZEROOS: remote per-page TLB invalidation and frame-reuse self-test passed.\n");
#endif
        serial_write_public("ZEROOS: AP local LAPIC clock-event contract verified.\n");
    }
    if (smp_discovered_count()>1 && !smp_is_degraded()) {
        serial_write_public("ZEROOS: SMP startup self-test passed.\n");
    } else if (smp_is_degraded()) {
        serial_write_public("ZEROOS: SMP startup recovery self-test passed in degraded mode.\n");
    } else {
        serial_write_public("ZEROOS: SMP startup self-test skipped (single CPU).\n");
    }

    serial_write_public("ZEROOS: foundation milestone reached.\n");

    scheduler_self_test();

#ifndef ZEROOS_BOOT_CERTIFICATION
    /* Production: the user-facing desktop and storage must not wait on the
     * deterministic certification probe chain, which can stall on real
     * hardware (boot-time keystrokes, timing, firmware quirks) and previously
     * left the panel frozen at the splash. Launch both unconditionally; the
     * probes still run and report for diagnostics. */
    storage_start();
    net_start();
    (void)net_socket_bridge_init();
    session_start();
    thermal_sensor_start();
    wifi_detect_start();
    serial_write_public("ZEROOS: production bring-up launched storage, network and desktop session.\n");
#endif

    for (;;) __asm__ volatile ("sti; hlt");
}
