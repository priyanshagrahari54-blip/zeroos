#ifndef ZEROOS_DESKTOP_RELIABILITY_H
#define ZEROOS_DESKTOP_RELIABILITY_H

/* Desktop reliability coordinator (Section R of
 * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md).
 *
 * Recovery without reboot for the desktop surface services:
 *
 *   - shell restart: the session shell (the Ring-3 desktop UI process) can be
 *     restarted while the kernel, the storage and network services, and every
 *     running client process keep running; the window manager keeps the live
 *     window list, so running applications are not killed;
 *   - window manager restart: the WM state is re-created from the compositor's
 *     surviving window list and clients re-register (recovery is budgeted and
 *     backs off exponentially, mirroring the service watchdog);
 *   - compositor restart (where the architecture permits): the software
 *     compositor is re-created from the WM's window list; client pixel
 *     sources re-attach and every screen re-presents, no client is killed.
 *     Where a pixel source cannot re-attach, only that window shows the
 *     documented fallback fill — the rest of the desktop is unaffected;
 *   - unsaved user state is NOT preserved implicitly. A restarted shell
 *     discards unsaved state unless the application explicitly supports
 *     checkpointing and asked for it, in which case the checkpoint is kept;
 *   - a service that exhausts its restart budget gives up and the session is
 *     marked degraded (banner) instead of restarting forever.
 *
 * Documented in docs/ZEROOS_MASTER/DESKTOP_RELIABILITY.md. Freestanding. */

#include <stdint.h>

#define ZD_RESTART_SERVICE_COUNT 4U
#define ZD_RESTART_DEFAULT_BUDGET 3U
#define ZD_RESTART_BASE_BACKOFF_NS 100000000ULL   /* 100ms */
#define ZD_RESTART_MAX_BACKOFF_NS 2000000000ULL   /* 2s */

enum zd_restart_service {
    ZD_RESTART_SHELL = 0,
    ZD_RESTART_WM = 1,
    ZD_RESTART_COMPOSITOR = 2,
    ZD_RESTART_INPUT = 3
};

enum zd_restart_unsaved {
    ZD_RESTART_UNSAVED_DISCARDED = 0,
    ZD_RESTART_UNSAVED_PRESERVED = 1
};

struct zd_restart_service_state {
    uint32_t restarts;
    uint32_t budget;
    uint32_t healthy;
    uint32_t gave_up;
    uint64_t next_allowed_ns;
};

struct zd_restart_stats {
    uint32_t shell_restarts;
    uint32_t wm_restarts;
    uint32_t compositor_restarts;
    uint32_t input_restarts;
    uint32_t restarts_refused;       /* budget exhausted */
    uint32_t unsaved_discarded;
    uint32_t unsaved_preserved;
    uint32_t reattaches;             /* clients re-attached after a restart */
};

struct zd_restart {
    struct zd_restart_service_state services[ZD_RESTART_SERVICE_COUNT];
    uint32_t degraded;
    struct zd_restart_stats stats;
};

void zd_restart_init(struct zd_restart *restart);
/* A service failed at now_ns. Returns 1 when a restart is sanctioned (the
 * service is expected to come back; delay_ns is the backoff before it may be
 * started), 0 when the budget is exhausted (gave_up, degraded), -22 on bad
 * arguments. */
int zd_restart_request(struct zd_restart *restart,
                       enum zd_restart_service service, uint64_t now_ns,
                       uint64_t *out_delay_ns);
/* The restarted service came back at now_ns: healthy again, budget is NOT
 * reset (restart counts stay as evidence). */
int zd_restart_complete(struct zd_restart *restart,
                        enum zd_restart_service service, uint64_t now_ns);
/* A client re-attached to the restarted WM/compositor. */
int zd_restart_note_reattach(struct zd_restart *restart);
/* Unsaved state policy: preserved ONLY when the application explicitly opts
 * in and supports checkpointing (both flags required). Returns 1 preserved,
 * 0 discarded, -22 on bad arguments. */
int zd_restart_unsaved_state(struct zd_restart *restart,
                             uint32_t app_supports_checkpoint,
                             uint32_t app_opted_in);
int zd_restart_degraded(const struct zd_restart *restart);
/* 1 when the service may be restarted at now_ns (backoff elapsed). */
int zd_restart_ready_at(const struct zd_restart *restart,
                        enum zd_restart_service service, uint64_t now_ns);

#endif
