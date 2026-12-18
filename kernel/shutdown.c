/*
 * Ordered service shutdown (see kernel/shutdown.h).
 *
 * Each phase is bounded: drain waits a short, fixed number of ticks for
 * outstanding block requests and deferred filesystem work, flush performs a
 * page-cache sync plus per-filesystem clean commit and device barriers, and
 * revoke tears down every Ring-3 capability table. Nothing here sleeps
 * forever; a component that does not settle is reported and escalated so
 * the mandatory later phases (flush, power) still run.
 */
#include "shutdown.h"
#include "access.h"
#include "process.h"
#include "ipc.h"
#include "shmem.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "kstring.h"
#include "storage/block.h"
#include "storage/pagecache.h"
#include "storage/vfs.h"
#include "storage/fsyscall.h"
#include "storage/nvme.h"
#include "storage/ramdisk.h"
#include "memory.h"
#include "fb.h"
#include "net_socket_bridge.h"
#include "net_nic.h"
#include "syscall.h"
#include "deferred_reclaim.h"
#include "shutdown_core.h"

#define SHUTDOWN_DRAIN_TICKS 5U
#define SHUTDOWN_MAX_ATTEMPTS 3U

static struct zeroos_shutdown_report report_state;
static volatile uint32_t refuse_state;
static volatile uint32_t in_progress_state;
static volatile uint32_t complete_state;
static volatile uint32_t started_state;

/* Ring-3 capability tables are revoked through the IPC/shmem APIs on each
 * process slot; this flag lets the access layer know the shutdown has begun
 * (new session opens are refused). */
static volatile uint32_t sessions_closed;

int shutdown_refusing_work(void) {
    return __atomic_load_n(&refuse_state, __ATOMIC_ACQUIRE) != 0;
}

void shutdown_refuse_new_work(void) {
    __atomic_store_n(&refuse_state, 1U, __ATOMIC_RELEASE);
}

int shutdown_in_progress(void) {
    return __atomic_load_n(&in_progress_state, __ATOMIC_ACQUIRE) != 0;
}

int shutdown_complete(void) {
    return __atomic_load_n(&complete_state, __ATOMIC_ACQUIRE) != 0;
}

int shutdown_status_get(struct zeroos_shutdown_status *out) {
    if (!out)
        return -1;
    memset(out, 0, sizeof(*out));
    out->phases_completed = report_state.phases_completed;
    out->attempts = report_state.attempts;
    out->escalations = report_state.escalations;
    out->in_progress = in_progress_state;
    out->complete = complete_state;
    out->refused = refuse_state;
    return 0;
}

const struct zeroos_shutdown_report *shutdown_report(void) {
    return &report_state;
}

/*
 * Phase 1: stop new work. Set the flag every auxiliary service checks; a
 * running power transition also refuses new sessions.
 */
static int shutdown_stop_new_work(void *context) {
    (void)context;
    shutdown_refuse_new_work();
    __atomic_store_n(&sessions_closed, 1U, __ATOMIC_RELEASE);
    return 0;
}

/*
 * Phase 2: drain workers. Wait up to SHUTDOWN_DRAIN_TICKS for every block
 * device to report idle and for the VFS deferred-work queue to empty.
 */
static int shutdown_drain_workers(void *context) {
    uint64_t deadline;
    (void)context;
    deadline = timer_ticks() + SHUTDOWN_DRAIN_TICKS;
    for (;;) {
        uint32_t count = block_device_count();
        uint32_t busy = 0;
        for (uint32_t i = 0; i < count; ++i) {
            struct block_device *device = block_device_at(i);
            if (device && block_idle(device) == 0)
                ++busy;
        }
        vfs_deferred_work();
        fsyscall_deferred_work();
        (void)deferred_reclaim_shutdown(0);
        /* Active IPC/GPU/AI work is drained by its own later phases; the
         * drain phase only waits on block devices and deferred queues. */
        if (busy == 0 && deferred_reclaim_pending() == 0)
            return 0;
        if ((int64_t)(timer_ticks() - deadline) >= 0) {
            /* Section AF: a reboot during active I/O escalates after the
             * bounded wait; the in-flight request count is recorded so the
             * evidence shows exactly how much work was abandoned. */
            report_state.io_abandoned = busy;
            return 1;
        }
        task_sleep_ticks(1);
    }
}

/*
 * Phase 3: cancel timers. The kernel has one periodic tick hook and no
 * free-running timer list; cancelling means ensuring no periodic filesystem
 * commit remains armed (the storage worker observes the refusal flag and
 * exits its loop). Nothing to do beyond confirming the flag is set.
 */
static int shutdown_cancel_timers(void *context) {
    (void)context;
    return shutdown_refusing_work() ? 0 : 1;
}

/*
 * Phase 4: flush storage according to policy, with device barriers:
 * page-cache writeback, then a clean commit per filesystem (journal retire),
 * then a block-layer flush on every device, then NVMe controller shutdown.
 */
static int shutdown_flush_storage(void *context) {
    uint32_t count;
    uint32_t busy = 0;
    (void)context;
    count = block_device_count();
    /* Section AF: a reboot during active I/O must not wedge the transition.
     * If any device is still transferring after the drain window, issuing a
     * synchronous page-cache sync or barrier behind its in-flight request
     * would block forever instead of escalating. Escalate the phase (the
     * orchestrator retries within its attempt budget and then records it
     * forced) and leave the abandoned in-flight count for the evidence. */
    for (uint32_t i = 0; i < count; ++i) {
        struct block_device *device = block_device_at(i);
        if (device && block_idle(device) == 0)
            ++busy;
    }
    report_state.io_abandoned = busy;
    if (busy != 0) {
        report_state.storage_quiesced = 0;
        return 1;
    }
    (void)pc_sync_all(BLOCK_PRIO_NORMAL);
    (void)vfs_sync_clean_all();
    for (uint32_t i = 0; i < count; ++i) {
        struct block_device *device = block_device_at(i);
        if (device)
            (void)block_flush(device, BLOCK_PRIO_NORMAL);
    }
    nvme_shutdown_all();
    report_state.storage_quiesced = 1;
    return 0;
}

/*
 * Phase 5: close network services cleanly. Every UDP socket owner is closed
 * through the bridge teardown path; the NIC driver task observes the
 * refusal flag and stops servicing frames.
 */
static int shutdown_close_network(void *context) {
    uint64_t closed = 0;
    (void)context;
    /* Socket handles are owner-bound to pid & 0xffffffff; walk the live
     * process table so only real owners are closed (the bridge close is
     * idempotent, and kernel-created slots own no sockets). */
    for (uint32_t i = 0; i < ZEROOS_MAX_PROCESSES; ++i) {
        struct process *process = process_at(i);
        if (!process)
            break;
        closed += (uint64_t)net_socket_bridge_close_owner(
            (uint32_t)(process->pid & 0xffffffffULL));
    }
    report_state.sockets_closed = (uint32_t)closed;
    report_state.network_closed = 1;
    return 0;
}

/*
 * Phase 6: stop graphics/compositor safely. The compositor runs in Ring 3
 * and sees shutdown_in_progress() as a refusal; the kernel stops presenting
 * and reports the display stopped.
 */
static int shutdown_stop_display(void *context) {
    (void)context;
    /* Section AF: stop accepting scanout writes before the power plan is
     * issued, so a reboot during an active compositor present cannot race
     * the power cut with a half-written frame. */
    /* Section AF: GPU work the transition interrupts is a scanout present
     * still copying pixels. Count them before stopping presentation so no
     * present can still be writing scanout memory when the power plan is
     * issued, then record exactly what was interrupted. */
    report_state.gpu_abandoned = fb_presents_in_flight();
    fb_stop_presentation();
    report_state.display_stopped = 1U;
    return 0;
}

/*
 * Phase 7: stop AI actions and revoke capabilities. Every process's IPC and
 * shared-memory capability tables are revoked (the same revoke the process
 * teardown path uses); the session layer refuses any new capability use
 * because the shutdown flag is set.
 */
static int shutdown_revoke_caps(void *context) {
    uint32_t revoked = 0;
    uint32_t pending;
    (void)context;
    pending = ipc_pending_messages();
    report_state.ipc_abandoned = pending;
    for (uint32_t i = 0; i < ZEROOS_MAX_PROCESSES; ++i) {
        struct process *process = process_at(i);
        if (!process)
            break;
        revoked += (uint32_t)ipc_process_revoke(process);
        /* Handle-only revoke: live processes may still be resident on another
         * CPU, so unmapping their pages is left to normal process teardown. */
        if (shmem_process_revoke_handles(process) == 0)
            ++revoked;
    }
    report_state.caps_revoked = revoked;
    return 0;
}

/* Phase 8 (POWER_OFF) is issued by the caller (power_shutdown) after every
 * earlier phase is recorded; this hook only confirms ordering. */
static int shutdown_power_phase(void *context) {
    (void)context;
    return 0;
}

static int shutdown_phase_run(uint32_t phase, void *context) {
    switch (phase) {
    case ZEROOS_SHUTDOWN_STOP_NEW_WORK: return shutdown_stop_new_work(context);
    case ZEROOS_SHUTDOWN_DRAIN_WORKERS: return shutdown_drain_workers(context);
    case ZEROOS_SHUTDOWN_CANCEL_TIMERS: return shutdown_cancel_timers(context);
    case ZEROOS_SHUTDOWN_FLUSH_STORAGE: return shutdown_flush_storage(context);
    case ZEROOS_SHUTDOWN_CLOSE_NETWORK: return shutdown_close_network(context);
    case ZEROOS_SHUTDOWN_STOP_DISPLAY: return shutdown_stop_display(context);
    case ZEROOS_SHUTDOWN_REVOKE_CAPS: return shutdown_revoke_caps(context);
    case ZEROOS_SHUTDOWN_POWER_OFF: return shutdown_power_phase(context);
    default: return 1;
    }
}

int shutdown_prepare(void) {
    int result;

    if (shutdown_complete())
        return 0;
    if (__atomic_exchange_n(&started_state, 1U, __ATOMIC_ACQ_REL) != 0) {
        /* Another caller is running (or ran) the sequence; wait briefly for
         * completion rather than duplicating side effects. */
        uint64_t deadline = timer_ticks() + 50U;
        while (!shutdown_complete() &&
               (int64_t)(timer_ticks() - deadline) < 0)
            task_sleep_ticks(1);
        return shutdown_complete() ? 0 : -1;
    }
    memset(&report_state, 0, sizeof(report_state));
    __atomic_store_n(&in_progress_state, 1U, __ATOMIC_RELEASE);
    result = access_shutdown_run(shutdown_phase_run, 0, SHUTDOWN_MAX_ATTEMPTS);
    {
        const struct zeroos_shutdown_state *state = access_shutdown_state();
        uint32_t done = 0;
        for (uint32_t i = 0; i < ZEROOS_SHUTDOWN_PHASE_COUNT; ++i)
            if (state->completed[i])
                ++done;
        report_state.phases_completed = done;
        report_state.attempts = state->attempts;
        report_state.escalations = state->escalations;
    }
    /* Section AF evidence: one machine-readable line naming the fixed phase
     * count, retries and every class of active work the transition retired. */
    klog("ZEROOS: shutdown active-work quiesced: phases=%u escalations=%u "
         "io_abandoned=%u ipc_abandoned=%u gpu_abandoned=%u caps_revoked=%u.",
         (unsigned)report_state.phases_completed,
         (unsigned)report_state.escalations,
         (unsigned)report_state.io_abandoned,
         (unsigned)report_state.ipc_abandoned,
         (unsigned)report_state.gpu_abandoned,
         (unsigned)report_state.caps_revoked);
    __atomic_store_n(&in_progress_state, 0U, __ATOMIC_RELEASE);
    if (result == 0)
        __atomic_store_n(&complete_state, 1U, __ATOMIC_RELEASE);
    return result;
}

#ifdef ZEROOS_TEST_REBOOT_ACTIVE
/*
 * Guest gate for "reboot during active work" (section AF).
 *
 * Runs in the boot monitor task once every certification milestone has
 * finished. Arms one unit of active work in each class a power transition can
 * interrupt - a queued block write on a paused ramdisk (I/O), an undelivered
 * IPC message owned by a live process (IPC) and a scanout present inside its
 * in-flight bracket (GPU/AI: the AI class is certified by the Ring-3 session
 * self-test, which calls zd_ai_safety_shutdown() on a live transaction) - then
 * runs the ordered shutdown and verifies the report records the abandoned
 * work before the reset plan is issued. Returns 0 when the evidence is
 * complete; the caller then requests the real platform reset.
 */
int shutdown_reboot_active_gate(void) {
    struct block_device *disk = block_find("ramtest0");
    struct block_request *request = 0;
    void *buffer = 0;
    process_id_t pid = 0;
    struct process *owner = 0;
    zeroos_ipc_handle_t local = 0;
    zeroos_ipc_handle_t peer = 0;
    static const uint8_t message[8] = { 'r','e','b','o','o','t','!','!' };
    const struct zeroos_shutdown_report *report;

    /* 1. Active I/O: pause the ramdisk and leave one write in flight. The
     * watchdog timeout (50 ticks) is longer than the bounded drain window
     * (3 attempts x 5 ticks), so the request is still outstanding when the
     * flush phase has to decide between blocking and escalating. */
    if (!disk || (buffer = page_alloc_zero()) == 0)
        return -1;
    /* The gate itself must not race the block watchdog: exempt the injected
     * request from a timeout for the duration of the check. */
    disk->timeout_ticks = 600U;
    ramdisk_pause(disk, 1);
    request = block_request_alloc(disk, BLOCK_PRIO_NORMAL, 1);
    if (!request || block_request_add_buffer(request, (uint64_t)buffer, 512) != 0) {
        if (request)
            block_request_free(request);
        return -1;
    }
    request->op = BLOCK_OP_WRITE;
    request->lba = 0;
    block_submit(disk, request);

    /* 2. Active IPC: one queued, undelivered message owned by a live process.
     * REVOKE_CAPS must report it as abandoned before dropping the handles. */
    if (process_create(0, &pid) != 0 ||
        (owner = process_lookup(pid)) == 0 ||
        ipc_create(owner, &local, &peer) != 0 ||
        ipc_send(owner, local, message, (uint64_t)sizeof(message),
                 ZEROOS_IPC_FLAG_NONBLOCK) != (int)sizeof(message))
        return -1;

    /* 3. Active GPU work: a scanout present inside its in-flight bracket. */
    fb_present_enter();

    if (block_idle(disk) != 0 || ipc_pending_messages() == 0 ||
        fb_presents_in_flight() == 0)
        return -1;

    if (shutdown_prepare() != 0)
        return -1;
    report = shutdown_report();
    if (report->phases_completed != ZEROOS_SHUTDOWN_PHASE_COUNT ||
        report->io_abandoned == 0 || report->ipc_abandoned == 0 ||
        report->gpu_abandoned == 0 || report->escalations == 0)
        return -1;
    klog("ZEROOS: reboot during active work evidence verified: io=%u ipc=%u gpu=%u.",
         (unsigned)report->io_abandoned, (unsigned)report->ipc_abandoned,
         (unsigned)report->gpu_abandoned);
    return 0;
}
#endif

int shutdown_self_test(void) {
    /* The pure phase-table self-test runs inside access_system_init(); here
     * we validate the report/status snapshot contract on a scratch copy so no
     * live boot state is disturbed. */
    struct zeroos_shutdown_report saved = report_state;
    struct zeroos_shutdown_status status;

    memset(&report_state, 0, sizeof(report_state));
    report_state.phases_completed = ZEROOS_SHUTDOWN_PHASE_COUNT;
    report_state.storage_quiesced = 1;
    report_state.network_closed = 1;
    report_state.display_stopped = 1;
    if (shutdown_status_get(&status) != 0 ||
        status.phases_completed != ZEROOS_SHUTDOWN_PHASE_COUNT ||
        status.complete != 0)
        return -1;
    if (shutdown_status_get(0) == 0)
        return -1;
    report_state = saved;
    /* Section AF: the active-work quiesce model must pass its deterministic
     * self-test at boot (reboot during active I/O, IPC, AI work, GPU
     * presents). */
    if (zeroos_shutdown_activity_self_test() != 0)
        return -1;
    return 0;
}
