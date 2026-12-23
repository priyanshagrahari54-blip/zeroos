/* zautoupdate — update state machine + notification glue.  Zero heap. */

#include <zeroos/desktop/zautoupdate.h>

static uint32_t au_len(const char *s, uint32_t cap) {
    uint32_t n = 0;
    while (n < cap && s && s[n])
        ++n;
    return n;
}

static int au_running(int state) {
    return state != ZD_UPD_IDLE && state != ZD_UPD_DONE &&
           state != ZD_UPD_FAILED;
}

static void au_post(struct zd_autoupdate *a, const char *title,
                    const char *body, enum zd_notify_priority prio,
                    const char *dedupe, uint64_t now_ns) {
    struct zd_notify_post p;
    zd_notification_id id = 0;
    int r;
    if (!a->bus)
        return;
    p.app_id = "system";
    p.category = "system.update";
    p.dedupe_key = dedupe;
    p.title = title;
    p.body = body;
    p.priority = prio;
    p.ttl_ns = 0;
    r = zd_notify_post(a->bus, &p, now_ns, &id);
    if (r == -ZD_EAGAIN)
        a->stats.rate_limited++;
    else if (r >= 0)
        a->stats.posts++;
}

void zd_autoupdate_init(struct zd_autoupdate *a, struct zd_notify *bus,
                        const struct zd_update_ops *ops,
                        uint64_t check_interval_ms) {
    if (!a)
        return;
    zd_update_init(&a->upd, ops);
    a->bus = bus;
    a->check_interval_ms = check_interval_ms;
    a->last_check_ms = 0;
    a->checks = 0;
    a->available = 0;
    a->notified_done = 0;
    a->notified_failed = 0;
    a->notified_rollback = 0;
    a->available_version[0] = 0;
    a->stats.posts = 0;
    a->stats.deduped = 0;
    a->stats.rate_limited = 0;
}

int zd_autoupdate_tick(struct zd_autoupdate *a, uint64_t now_ms) {
    if (!a)
        return 0;
    if (a->check_interval_ms == 0)
        return 0; /* manual checks only */
    if (a->checks > 0) {
        if (now_ms < a->last_check_ms)
            return 0; /* clock rollback guard */
        if (now_ms - a->last_check_ms < a->check_interval_ms)
            return 0;
    }
    a->last_check_ms = now_ms;
    a->checks++;
    return 1;
}

int zd_autoupdate_offer(struct zd_autoupdate *a, const char *version,
                        uint64_t now_ns) {
    uint32_t n;
    if (!a || !version)
        return -ZD_EINVAL;
    n = au_len(version, sizeof(a->available_version));
    if (n == 0 || n >= sizeof(a->available_version))
        return -ZD_EINVAL;
    if (au_running(a->upd.state))
        return -ZD_EBUSY;
    if (a->available) {
        uint32_t i = 0;
        int same = 1;
        while (i < n && a->available_version[i]) {
            if (a->available_version[i] != version[i]) {
                same = 0;
                break;
            }
            ++i;
        }
        if (same && a->available_version[n] == 0) {
            a->stats.deduped++;
            return 0;
        }
    }
    for (n = 0; version[n] && n + 1 < sizeof(a->available_version); ++n)
        a->available_version[n] = version[n];
    a->available_version[n] = 0;
    a->available = 1;
    /* no bus-level dedupe key: this layer already dedupes identical
     * versions, and distinct versions must all announce */
    au_post(a, "System update available", a->available_version,
            ZD_NOTIFY_NORMAL, NULL, now_ns);
    return 0;
}

int zd_autoupdate_start(struct zd_autoupdate *a, uint64_t now_ns) {
    int r;
    (void)now_ns;
    if (!a)
        return -ZD_EINVAL;
    if (!a->available)
        return -ZD_ESTATE;
    r = zd_update_begin(&a->upd, a->available_version);
    if (r == 0) {
        a->notified_done = 0;
        a->notified_failed = 0;
        a->notified_rollback = 0;
    }
    return r;
}

int zd_autoupdate_event(struct zd_autoupdate *a, int event,
                        uint64_t now_ns) {
    int r;
    if (!a)
        return -ZD_EINVAL;
    r = zd_update_event(&a->upd, event);
    /* announcements key on the resulting state, not the return code:
     * a failing hook moves to FAILED/ROLLING_BACK with r < 0 */
    if (a->upd.state == ZD_UPD_DONE && !a->notified_done) {
        a->notified_done = 1;
        a->available = 0;
        au_post(a, "Restart to finish the update", a->available_version,
                ZD_NOTIFY_HIGH, "sys.upd.done", now_ns);
    } else if (a->upd.state == ZD_UPD_FAILED && !a->notified_failed) {
        a->notified_failed = 1;
        a->available = 0;
        au_post(a, "Update failed", "the system is unchanged",
                ZD_NOTIFY_HIGH, "sys.upd.fail", now_ns);
    } else if (a->upd.state == ZD_UPD_ROLLING_BACK &&
               !a->notified_rollback) {
        a->notified_rollback = 1;
        au_post(a, "Update failed", "restoring the previous version",
                ZD_NOTIFY_HIGH, "sys.upd.roll", now_ns);
    }
    return r;
}

int zd_autoupdate_state(const struct zd_autoupdate *a) {
    return a ? a->upd.state : -ZD_EINVAL;
}
