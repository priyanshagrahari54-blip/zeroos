#ifndef ZEROOS_SHUTDOWN_H
#define ZEROOS_SHUTDOWN_H

/*
 * Ordered service shutdown for ZEROOS (Stage 6, section AF of the gap
 * closure): new work is refused first, then workers are drained, timers are
 * cancelled, storage is flushed with barriers, network services are closed,
 * the display is stopped, AI/capabilities are revoked, and only then is the
 * ACPI power plan issued.
 *
 * The phase order and escalation policy live in kernel/access_core.c (pure
 * and host-tested); this file owns the kernel-side steps. Every step is
 * bounded and records its outcome so a hung component is escalated instead
 * of wedging the power-off. `shutdown_prepare()` is called from
 * power_shutdown() before the S5/reset plan is issued and can also be run
 * standalone (boot self-test) without touching hardware.
 */

#include "types.h"

struct zeroos_shutdown_report {
    uint32_t phases_completed;
    uint32_t attempts;
    uint32_t escalations;
    uint32_t storage_quiesced;
    uint32_t network_closed;
    uint32_t display_stopped;
    uint32_t sockets_closed;
    uint32_t caps_revoked;
    /* Section AF: work abandoned when the transition ran during active
     * I/O, IPC or GPU (scanout) activity. A live AI action is abandoned by
     * the userspace AI safety core (zd_ai_safety_shutdown). */
    uint32_t io_abandoned;
    uint32_t ipc_abandoned;
    uint32_t gpu_abandoned;
};

/* Run the ordered service shutdown (idempotent: a second call after a
 * completed run returns 0 and reports the same result). Returns 0 when every
 * phase completed, -1 when the phase table is unusable. Runs in task context
 * only (drain/flush block). */
int shutdown_prepare(void);

/* Snapshot of the last shutdown run (zeros before the first run). */
const struct zeroos_shutdown_report *shutdown_report(void);

/* Boot self-test: run the full ordered shutdown with a synthetic power phase
 * on a scratch state machine (no hardware effects) and verify the reporting
 * contract. Returns 0 on success. */
int shutdown_self_test(void);

#ifdef ZEROOS_TEST_REBOOT_ACTIVE
/* Guest gate (section AF): arm active I/O, IPC and GPU work, run the ordered
 * shutdown and verify every class is recorded as abandoned. Test-only. */
int shutdown_reboot_active_gate(void);
#endif

/* 1 once shutdown_prepare() has completed all phases for this boot; new work
 * checks this to fail fast instead of starting during shutdown. */
int shutdown_in_progress(void);
int shutdown_complete(void);

/* Mark that new work must be refused (the STOP_NEW_WORK phase sets this; the
 * boot monitor's auxiliary services poll it to exit their loops). */
void shutdown_refuse_new_work(void);
int shutdown_refusing_work(void);

/* Snapshot for Ring-3 (ZEROOS_SYS_SHUTDOWN_STATUS), byte layout fixed: */
struct zeroos_shutdown_status {
    uint32_t phases_completed;
    uint32_t attempts;
    uint32_t escalations;
    uint32_t in_progress;
    uint32_t complete;
    uint32_t refused;
};

int shutdown_status_get(struct zeroos_shutdown_status *out);

#endif
