#ifndef ZEROOS_DESKTOP_ZAUTOUPDATE_H
#define ZEROOS_DESKTOP_ZAUTOUPDATE_H

/* zautoupdate — auto-update driver wired to the notification bus
 * (Sprint 6).
 *
 * Wraps the zd_update A/B state machine and announces every milestone
 * through zd_notify (available / downloaded / restart-to-finish /
 * failed / rolled back).  The check schedule is interval-based with
 * time passed as a parameter (house rule: no hidden clock).  Repeat
 * announcements are suppressed (same version / same terminal state),
 * and a rate-limited notify post is counted, never fatal.
 */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/notify.h>
#include <zeroos/desktop/update.h>

struct zd_autoupdate {
    struct zd_update upd;
    struct zd_notify *bus;
    uint64_t check_interval_ms;   /* 0 = manual checks only */
    uint64_t last_check_ms;
    uint32_t checks;
    uint8_t available;            /* an offer is on the table */
    uint8_t notified_done, notified_failed, notified_rollback;
    char available_version[32];
    struct {
        uint32_t posts, deduped, rate_limited;
    } stats;
};

void zd_autoupdate_init(struct zd_autoupdate *a, struct zd_notify *bus,
                        const struct zd_update_ops *ops,
                        uint64_t check_interval_ms);

/* Periodic update check.  Returns 1 exactly once per interval (it
 * stamps the check time), 0 while not yet due.  First call is due
 * immediately. */
int zd_autoupdate_tick(struct zd_autoupdate *a, uint64_t now_ms);

/* The network layer found version `version`.  Announces "update
 * available" once per version (repeat offers are deduped), stores it,
 * returns 0 or -ZD_EINVAL / -ZD_EBUSY (lifecycle already running). */
int zd_autoupdate_offer(struct zd_autoupdate *a, const char *version,
                        uint64_t now_ns);

/* Start the pipeline for the offered version (wraps zd_update_begin)
 * and announce.  Returns 0 or negative from zd_update_begin. */
int zd_autoupdate_start(struct zd_autoupdate *a, uint64_t now_ns);

/* Feed one pipeline event (zd_update_event).  Announces DONE, FAILED
 * and ROLLING_BACK transitions exactly once per run.  Returns 0 on an
 * accepted transition, -ZD_EINVAL on an invalid event, or whatever the
 * state machine reports. */
int zd_autoupdate_event(struct zd_autoupdate *a, int event,
                        uint64_t now_ns);

int zd_autoupdate_state(const struct zd_autoupdate *a);

#endif
