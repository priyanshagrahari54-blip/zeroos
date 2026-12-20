#ifndef ZEROOS_DESKTOP_PRIVACY_POLICY_H
#define ZEROOS_DESKTOP_PRIVACY_POLICY_H

/* Privacy policy core (Section X of
 * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md).
 *
 * Closes the privacy questions on top of the existing privacy centre
 * (`userspace/desktop/include/zeroos/desktop/privacy.h`), the AI safety
 * redaction path (`userspace/desktop/include/zeroos/desktop/ai_safety.h`) and
 * the browser storage policy
 * (`userspace/desktop/include/zeroos/desktop/browser_policy.h`):
 *
 *   - explicit data-collection policy (per category: off by default);
 *   - minimum-telemetry default (opt-in only, no implicit collection);
 *   - explicit diagnostic export (an export is a recorded, explicit act with
 *     a redacted copy — never an automatic upload);
 *   - personal path/secret redaction where possible;
 *   - browser history/cookie storage policy (retention bounded, per-origin
 *     clear, never shared across users);
 *   - AI conversation retention policy (bounded turns, explicit delete);
 *   - AI context boundary (external content never becomes instructions; a
 *     conversation's context is per-user and non-inheriting);
 *   - cross-user isolation: one user's private data never enters another
 *     user's context, index, cache or log;
 *   - explicit deletion semantics (tombstones, eviction from indexes,
 *     caches and logs — not just a flag);
 *   - verification that deleted data is not retained in indexes/caches/logs
 *     (a probe API with a content-scan over live stores).
 *
 * Documented in docs/ZEROOS_MASTER/PRIVACY_POLICY.md. Freestanding, fixed
 * capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY,
 * -28 ENOSPC. */

#include <stdint.h>

#define ZD_PRIV_MAX_USERS 4U
#define ZD_PRIV_MAX_CATEGORIES 8U
#define ZD_PRIV_MAX_HISTORY 32U
#define ZD_PRIV_MAX_COOKIES 24U
#define ZD_PRIV_MAX_CONVERSATIONS 8U
#define ZD_PRIV_MAX_TURNS 16U
#define ZD_PRIV_MAX_INDEX 32U
#define ZD_PRIV_MAX_LOG 32U
#define ZD_PRIV_USER_CAP 24U
#define ZD_PRIV_URL_CAP 96U
#define ZD_PRIV_KEY_CAP 48U
#define ZD_PRIV_TEXT_CAP 96U
#define ZD_PRIV_PATH_CAP 128U
#define ZD_PRIV_REDACTED "***REDACTED***"
#define ZD_PRIV_DEFAULT_HISTORY_RETENTION 24U  /* entries */
#define ZD_PRIV_DEFAULT_CONV_RETENTION 8U      /* turns   */

enum zd_priv_category {
    ZD_PRIV_CAT_CRASH = 0,     /* crash reports */
    ZD_PRIV_CAT_USAGE,         /* feature usage counters */
    ZD_PRIV_CAT_DIAGNOSTIC,    /* diagnostics bundle */
    ZD_PRIV_CAT_AI_HISTORY,    /* AI conversation history */
    ZD_PRIV_CAT_BROWSER,       /* browser history/cookies */
    ZD_PRIV_CAT_MEDIA,         /* media library metadata */
    ZD_PRIV_CAT_SYNC,          /* cross-device sync */
    ZD_PRIV_CAT_COUNT
};

struct zd_priv_user {
    uint32_t in_use;
    uint32_t uid;
    char name[ZD_PRIV_USER_CAP];
};

struct zd_priv_collect {
    uint32_t enabled[ZD_PRIV_CAT_COUNT];  /* default 0: nothing collected */
    uint32_t retention_days[ZD_PRIV_CAT_COUNT];
    uint32_t min_telemetry;               /* 1 = opt-in only (default) */
    struct {
        uint32_t refused;
        uint32_t accepted;
        uint32_t policy_changes;
        uint32_t min_telemetry_enforced;
    } stats;
};

struct zd_priv_history_entry {
    uint32_t in_use;
    uint32_t uid;
    uint32_t seq;
    uint32_t deleted;
    char url[ZD_PRIV_URL_CAP];
    char title[ZD_PRIV_TEXT_CAP];
};

struct zd_priv_cookie {
    uint32_t in_use;
    uint32_t uid;
    uint32_t session_only;
    uint32_t deleted;
    char origin[ZD_PRIV_KEY_CAP];
    char name[ZD_PRIV_KEY_CAP];
    char value[ZD_PRIV_TEXT_CAP];
};

struct zd_priv_browser {
    struct zd_priv_history_entry history[ZD_PRIV_MAX_HISTORY];
    struct zd_priv_cookie cookies[ZD_PRIV_MAX_COOKIES];
    uint32_t retention_entries;
    uint32_t next_seq;
    struct { uint32_t cleared, purged, rejected; } stats;
};

struct zd_priv_turn {
    uint32_t in_use;
    uint32_t uid;
    uint32_t deleted;
    uint32_t seq;
    char role[16];                /* "user"/"assistant"/"system" */
    char text[ZD_PRIV_TEXT_CAP];
};

struct zd_priv_conversation {
    uint32_t in_use;
    uint32_t id;
    uint32_t uid;
    uint32_t retention_turns;
    uint32_t turns_used;
    struct zd_priv_turn turns[ZD_PRIV_MAX_TURNS];
};

struct zd_priv_ai {
    struct zd_priv_conversation convs[ZD_PRIV_MAX_CONVERSATIONS];
    uint32_t next_id;
    /* explicit context boundary flags: an external content item never
     * becomes an instruction (mirrors the AI safety rule). */
    uint32_t external_content_admitted;
    struct { uint32_t created, turns, purged, retention_dropped, rejected; }
        stats;
};

struct zd_priv_index_entry {
    uint32_t in_use;
    uint32_t uid;
    uint32_t deleted;
    char key[ZD_PRIV_KEY_CAP];
    char text[ZD_PRIV_TEXT_CAP];
};

struct zd_priv_log_entry {
    uint32_t in_use;
    uint32_t uid;
    uint32_t deleted;
    char line[ZD_PRIV_TEXT_CAP];
};

struct zd_priv_export {
    uint32_t active;
    uint32_t uid;
    uint32_t redacted;
    char path[ZD_PRIV_PATH_CAP];
    char body[ZD_PRIV_TEXT_CAP * 2U];
};

struct zd_priv_redaction {
    struct {
        uint32_t scans;
        uint32_t paths;
        uint32_t secrets;
        uint32_t emails;
        uint32_t tokens;
    } stats;
};

struct zd_priv {
    struct zd_priv_user users[ZD_PRIV_MAX_USERS];
    uint32_t active_user;         /* uid, 0 = none */
    struct zd_priv_collect collect;
    struct zd_priv_browser browser;
    struct zd_priv_ai ai;
    struct zd_priv_index_entry index[ZD_PRIV_MAX_INDEX];
    struct zd_priv_log_entry log[ZD_PRIV_MAX_LOG];
    struct zd_priv_export export_state;
    struct zd_priv_redaction redaction;
    struct {
        uint32_t deletes_requested;
        uint32_t deletes_completed;
        uint32_t tombstoned;
        uint32_t retention_purges;
        uint32_t cross_user_denied;
        uint32_t isolation_checks;
        uint32_t probes;
        uint32_t probe_hits;
        uint32_t export_attempts;
        uint32_t export_denied;
    } stats;
};

void zd_priv_init(struct zd_priv *p);

/* ---- users ---- */
int zd_priv_user_add(struct zd_priv *p, const char *name, uint32_t *uid_out);
int zd_priv_user_select(struct zd_priv *p, uint32_t uid);
uint32_t zd_priv_active_user(const struct zd_priv *p);
int zd_priv_user_remove(struct zd_priv *p, uint32_t uid);

/* ---- data collection policy / minimum telemetry ---- */
/* Record a collection decision for a category. Collection is disabled by
 * default; enabling it is an explicit, recorded act. With min_telemetry on,
 * any category must be enabled explicitly (no implicit default-on). */
int zd_priv_collect_set(struct zd_priv *p, enum zd_priv_category cat,
                        uint32_t enabled, uint32_t retention_days);
/* 1 when that category may collect for the active user; 0 otherwise.
 * Zero categories enabled by default -> 0 for everything. */
int zd_priv_collect_allowed(struct zd_priv *p, enum zd_priv_category cat);
uint32_t zd_priv_collect_enabled_mask(const struct zd_priv *p);

/* ---- explicit diagnostic export ---- */
/* Build a redacted export into the current user's export slot. The export is
 * NEVER automatic: it requires an explicit call from the active user with
 * an explicit path, and it redacts personal paths/secrets in the copy.
 * Personal data of another user is never included. */
int zd_priv_export_begin(struct zd_priv *p, const char *path,
                         const char *source_text);
int zd_priv_export_finish(struct zd_priv *p);
const char *zd_priv_export_body(const struct zd_priv *p);
uint32_t zd_priv_export_active(const struct zd_priv *p);

/* ---- redaction ---- */
/* Redact personal paths (/home/<user>/...), email-like tokens, common secret
 * assignments and bearer tokens in place. Returns number of redactions. */
uint32_t zd_priv_redact(struct zd_priv *p, const char *in, char *out,
                        uint32_t out_cap);
/* Same routine as a pure function (no stats). */
uint32_t zd_priv_redact_text(const char *in, char *out, uint32_t out_cap);

/* ---- browser history / cookie storage policy ---- */
int zd_priv_history_add(struct zd_priv *p, const char *url,
                        const char *title);
/* Record a cookie for an origin. Cross-user cookie access is denied; a
 * session cookie (session_only=1) is not persisted into a new session. */
int zd_priv_cookie_put(struct zd_priv *p, const char *origin,
                       const char *name, const char *value,
                       uint32_t session_only);
int zd_priv_cookie_get(const struct zd_priv *p, const char *origin,
                       const char *name);
int zd_priv_browser_clear_origin(struct zd_priv *p, const char *origin);
int zd_priv_browser_clear_user(struct zd_priv *p, uint32_t uid);
int zd_priv_browser_new_session(struct zd_priv *p, uint32_t uid);
uint32_t zd_priv_history_count(const struct zd_priv *p, uint32_t uid);
uint32_t zd_priv_cookie_count(const struct zd_priv *p, uint32_t uid);

/* ---- AI conversation retention / context boundary ---- */
int zd_priv_conv_create(struct zd_priv *p, uint32_t retention_turns,
                        uint32_t *id_out);
/* Add a turn. `is_external` marks content that came from an untrusted
 * source: external content is stored as *data* and is refused as an
 * instruction (see the AI safety rule). Retention is bounded: older turns
 * are dropped when the retention cap is exceeded. */
int zd_priv_conv_add_turn(struct zd_priv *p, uint32_t conv_id,
                          const char *role, const char *text,
                          uint32_t is_external);
int zd_priv_conv_delete(struct zd_priv *p, uint32_t conv_id);
uint32_t zd_priv_conv_turn_count(const struct zd_priv *p, uint32_t conv_id);
uint32_t zd_priv_conv_total(const struct zd_priv *p, uint32_t uid);
uint32_t zd_priv_external_admitted(const struct zd_priv *p);
const struct zd_priv_turn *zd_priv_conv_turn(const struct zd_priv *p,
                                             uint32_t conv_id,
                                             uint32_t index);

/* ---- shared content stores used by the deletion test ---- */
int zd_priv_index_put(struct zd_priv *p, const char *key, const char *text);
int zd_priv_log_put(struct zd_priv *p, const char *line);
/* Probe: the number of live (non-deleted) index/log/history/cookie/AI
 * entries owned by the active user that contain `needle`. Used to verify a
 * deletion did not leave residue in indexes, caches or logs. */
uint32_t zd_priv_probe(const struct zd_priv *p, const char *needle);

/* ---- cross-user isolation ---- */
/* 1 when the active user may read an entry owned by `owner_uid`; any other
 * user's private data is denied (counted). */
int zd_priv_can_access(struct zd_priv *p, uint32_t owner_uid);
/* Verify that nothing owned by `other_uid` is visible to the active user's
 * probe: returns 1 when the isolation check passes. */
int zd_priv_verify_isolation(struct zd_priv *p, uint32_t other_uid,
                             const char *needle);

/* ---- deletion semantics ---- */
/* Explicit delete for the active user: tombstone every owned record that
 * matches `needle` in history, cookies, conversations, index and log. A
 * tombstone is not a flag: the record is cleared and the deletion counted.
 * Returns the number of records deleted, or -2 when nothing matched. */
int zd_priv_delete(struct zd_priv *p, const char *needle);
/* Delete everything owned by a user (full account deletion). */
int zd_priv_delete_user_data(struct zd_priv *p, uint32_t uid);
/* Audit: 1 when no live record owned by `uid` contains `needle`. */
int zd_priv_audit_clean(const struct zd_priv *p, uint32_t uid,
                        const char *needle);

#endif /* ZEROOS_DESKTOP_PRIVACY_POLICY_H */
