#include "session.h"
#include "types.h"
#include "kstring.h"
#include "memory.h"
#include "vmm.h"
#include "timer.h"
#include "task.h"
#include "process.h"
#include "thread.h"
#include "elf.h"
#include "user.h"
#include "aslr.h"
#include "syscall.h"
#include "power.h"

extern void serial_write_public(const char *text);

static volatile int session_started;
static volatile int session_done;
static uint64_t session_interactive_stamp;
static uint64_t session_task_id;

extern const uint8_t session_probe_image_start[];
extern const uint8_t session_probe_image_end[];

/* Boot certification: a session failure is fatal, mirroring the storage
 * manager's certification-fail semantics (report, then halt). The one
 * exception is a controlled power transition already in progress (e.g.
 * a thermal CRITICAL driving power_shutdown()): the transition quiesce
 * revokes the session's caps/display, so the session exits nonzero as a
 * consequence of the shutdown itself, not as a certification defect.
 * Panic-halting here would freeze this CPU (interrupts off, never
 * rescheduled) in the middle of the quiesce and wedge the power-off, so
 * park the task and let the transition complete. */
static void session_fail(const char *reason) {
    if (power_shutdown_in_progress()) {
        klog("ZEROOS: session certification superseded by controlled "
             "shutdown (%s).", reason);
        session_done = 1;
        for (;;)
            (void)task_sleep_ticks(3600U);
    }
    klog("ZEROOS PANIC: session certification failed: %s.", reason);
    session_done = 1;
    for (;;)
        __asm__ volatile ("cli; hlt");
}

/* Launch the embedded session ELF, wait for it, reap it. Mirrors the
 * storage probe lifecycle with boot-certification semantics. */
static void session_main(void *argument) {
    uint64_t image_size =
        (uint64_t)(session_probe_image_end - session_probe_image_start);
    struct zeroos_elf_load_result load = {0};
    process_id_t pid;
    thread_id_t tid;
    struct process *process;
    struct thread *thread;
    struct zeroos_aslr_stack_plan stack_plan;
#ifdef ZEROOS_BOOT_CERTIFICATION
    uint64_t status = ~0ULL;
    uint64_t t0;
#endif

    (void)argument;
    serial_write_public("ZEROOS: session shell process started.\n");
    if (process_create(0, &pid) != 0)
        session_fail("process create");
    process = process_lookup(pid);
    if (!process || process_set_limits(process, 1, 1, 1024) != 0)
        session_fail("process limits");
    if (elf_load_image(process, session_probe_image_start, image_size,
                       &load) != 0)
        session_fail("image load");
    /* Stack: an ASLR-placed span of ZEROOS_USER_STACK_PAGES pages inside the
     * stack window (slot 0 is the deterministic top-of-window span below
     * ZEROOS_USER_STACK_TOP).  session_main alone reserves >17 KiB of
     * stack in one frame; a single page faulted below the mapped page
     * on the first local store (CI: session exit status). */
    if (aslr_plan_stack(ZEROOS_USER_STACK_PAGES, &stack_plan) != 0 ||
        aslr_map_stack(process, &stack_plan) != 0)
        session_fail("image load");
    if (thread_create_user(process, load.entry, stack_plan.top, &tid) != 0)
        session_fail("thread create");

    thread = thread_lookup(tid);
#ifdef ZEROOS_BOOT_CERTIFICATION
    t0 = timer_ticks();
    while (thread && thread->state != THREAD_ZOMBIE &&
           timer_ticks() - t0 < 3000U)
        task_sleep_ticks(2);
    if (!thread || thread->state != THREAD_ZOMBIE)
        session_fail("session did not finish");
    t0 = timer_ticks();
    while (process->state != PROCESS_ZOMBIE && timer_ticks() - t0 < 200U)
        task_sleep_ticks(1);
    if (process->state != PROCESS_ZOMBIE)
        session_fail("process did not exit");
    /* process_reap() and the final thread detach share one exclusive claim. */
    if (process_reap_claim(process) != 0)
        session_fail("process reap claim");
    if (thread_reap(thread, &status) != 0)
        session_fail("thread reap");
    if (vmm_activate_kernel() != 0 || process_reap(process, &status) != 0)
        session_fail("process reap");
    if (status != 0) {
        klog("ZEROOS: session exit status %llu.", status);
        session_fail("session exit status");
    }
    serial_write_public("ZEROOS: session shell process reaped cleanly.\n");
    session_done = 1;
    task_exit();
#else
    /* Production: the Ring-3 desktop owns its process for the whole boot.
     * It blocks in input_wait(), so the launcher task can finish without
     * reclaiming the live session address space. */
    (void)thread;
    (void)process;
    session_done = 1;
    task_exit();
#endif
}

void session_start(void) {
    if (session_started)
        return;
    session_started = 1;
    session_interactive_stamp = timer_monotonic_ns();
    if (task_create(session_main, 0, &session_task_id) != 0)
        session_fail("session task creation");
}

int session_finished(void) {
    return session_done;
}

uint64_t session_interactive_ns(void) {
    return session_interactive_stamp;
}
