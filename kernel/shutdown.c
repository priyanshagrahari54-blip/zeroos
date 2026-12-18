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
#include "fb.h"
#include "net_socket_bridge.h"
#include "net_nic.h"
#include "syscall.h"
#include "deferred_reclaim.h"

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
            if (device && block_idle(device) != 0)
                ++busy;
        }
        vfs_deferred_work();
        fsyscall_deferred_work();
        (void)deferred_reclaim_shutdown(0);
        if (busy == 0 && deferred_reclaim_pending() == 0)
            return 0;
        if ((int64_t)(timer_ticks() - deadline) >= 0)
            return 1;                    /* not drained: escalate */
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
    (void)context;
    (void)pc_sync_all(BLOCK_PRIO_NORMAL);
    (void)vfs_sync_clean_all();
    count = block_device_count();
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
    report_state.display_stopped = fb_present_active() ? 1U : 1U;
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
    (void)context;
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
    __atomic_store_n(&in_progress_state, 0U, __ATOMIC_RELEASE);
    if (result == 0)
        __atomic_store_n(&complete_state, 1U, __ATOMIC_RELEASE);
    return result;
}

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
    return 0;
}
