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
#include "syscall.h"

extern void serial_write_public(const char *text);

static volatile int session_started;
static volatile int session_done;
static uint64_t session_task_id;

/* The desktop/session process has only the syscall surface it actually uses.
 * All other calls (notably credential changes and unrestricted file paths) are
 * denied in syscall_dispatch before touching their arguments. Descendants
 * inherit this exact mask. */
#define SESSION_SYSCALL(id) (1ULL << (id))
static const uint64_t session_syscall_allow_mask =
    SESSION_SYSCALL(ZEROOS_SYS_ABI_INFO) |
    SESSION_SYSCALL(ZEROOS_SYS_EXIT) |
    SESSION_SYSCALL(ZEROOS_SYS_WRITE) |
    SESSION_SYSCALL(ZEROOS_SYS_YIELD) |
    SESSION_SYSCALL(ZEROOS_SYS_OPEN) |
    SESSION_SYSCALL(ZEROOS_SYS_CLOSE) |
    SESSION_SYSCALL(ZEROOS_SYS_READ) |
    SESSION_SYSCALL(ZEROOS_SYS_FILE_WRITE) |
    SESSION_SYSCALL(ZEROOS_SYS_READDIR) |
    SESSION_SYSCALL(ZEROOS_SYS_UNLINK) |
    SESSION_SYSCALL(ZEROOS_SYS_DISPLAY_INFO) |
    SESSION_SYSCALL(ZEROOS_SYS_DISPLAY_PRESENT) |
    SESSION_SYSCALL(ZEROOS_SYS_INPUT_POLL) |
    SESSION_SYSCALL(ZEROOS_SYS_INPUT_WAIT) |
    SESSION_SYSCALL(ZEROOS_SYS_PCI_LIST) |
    SESSION_SYSCALL(ZEROOS_SYS_RANDOM) |
    SESSION_SYSCALL(ZEROOS_SYS_VAULT_NONCE);
#undef SESSION_SYSCALL

extern const uint8_t session_probe_image_start[];
extern const uint8_t session_probe_image_end[];

/* Boot certification: a session failure is fatal, mirroring the storage
 * manager's certification-fail semantics (report, then halt). */
static void session_fail(const char *reason) {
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
    void *stack;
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
    if (process_sandbox_restrict_syscalls(process,
                                         session_syscall_allow_mask) != 0 ||
        process_sandbox_set_fs_root(process,"/ram") != 0)
        session_fail("process sandbox policy");
    serial_write_public("ZEROOS: Ring-3 session syscall allow-list and /ram root installed.\n");
    if (elf_load_image(process, session_probe_image_start, image_size,
                       &load) != 0)
        session_fail("image load");
    /* Stack: ZEROOS_USER_STACK_PAGES frames-worth of pages below
     * ZEROOS_USER_STACK_TOP.  session_main alone reserves >17 KiB of
     * stack in one frame; a single page faulted below the mapped page
     * on the first local store (CI: session exit status). */
    for (uint64_t page = 0; page < ZEROOS_USER_STACK_PAGES; ++page) {
        stack = page_alloc_zero();
        if (!stack ||
            process_address_space_map_page(
                process,
                ZEROOS_USER_STACK_PAGE - page * ZEROOS_PAGE_SIZE,
                (uint64_t)stack,
                VMM_USER | VMM_WRITABLE | VMM_NO_EXECUTE) != 0)
            session_fail("image load");
        page_free(stack); /* the mapping holds the frame */
    }
    if (thread_create_user(process, load.entry, ZEROOS_USER_STACK_TOP,
                           &tid) != 0)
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
    if (task_create(session_main, 0, &session_task_id) != 0)
        session_fail("session task creation");
}

int session_finished(void) {
    return session_done;
}
