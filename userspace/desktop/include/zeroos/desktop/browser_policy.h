#ifndef ZEROOS_DESKTOP_BROWSER_POLICY_H
#define ZEROOS_DESKTOP_BROWSER_POLICY_H

/* Browser / untrusted-content policy (Section T of
 * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md).
 *
 * Closes the browser security questions on top of the existing engine cores
 * (`url.h`, `browser.h`, `downloads.h`, `sandbox.h`, `pdf.h`):
 *
 *   - origin identity (scheme + host + port, canonical form) and same-origin
 *     isolation (opaque origins never match; about:blank inherits its
 *     opener only through the explicit inheritance call);
 *   - per-origin storage quotas for local/cache/session storage, plus a
 *     global storage budget;
 *   - permission persistence: session-only vs persistent grants, explicit
 *     denial, session-end revocation, persistent grants surviving sessions;
 *   - download quarantine: every download enters QUARANTINED; only a clean
 *     scan may be released, a dangerous verdict blocks;
 *   - executable-download handling: executable names are always flagged and
 *     require explicit user confirmation before release; nothing auto-opens;
 *   - popup and background limits: popups need a user gesture and a
 *     per-origin budget; background tabs are capped per origin and globally
 *     and their timers are throttled;
 *   - renderer process memory limits (per renderer and total) with OOM
 *     accounting;
 *   - crash-loop handling: repeated crashes inside a window enter a crash-loop
 *     state with exponential backoff and suppressed auto-reload;
 *   - browser update rollback: a build that fails its health check is rolled
 *     back to the previous good build and the failed build is never
 *     re-activated;
 *   - bounded malformed-content validators for HTML, CSS, JS, media
 *     containers, font glyph indices and PDFs (fail closed, bounded work);
 *   - renderer escape assumptions exercised against the sandbox profile core.
 *
 * Documented in docs/ZEROOS_MASTER/BROWSER_UNTRUSTED_CONTENT.md. Freestanding,
 * fixed capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM,
 * -11 EAGAIN, -16 EBUSY, -28 ENOSPC. */

#include <stdint.h>
#include <zeroos/desktop/browser.h>
#include <zeroos/desktop/sandbox.h>
#include <zeroos/desktop/url.h>

#define ZD_BP_ORIGIN_CAP 96U
#define ZD_BP_ORIGIN_HOST 64U
#define ZD_BP_STORE_SLOTS 8U
#define ZD_BP_STORE_KINDS 3U
#define ZD_BP_STORAGE_DEFAULT_QUOTA (8ULL * 1024ULL * 1024ULL)
#define ZD_BP_STORAGE_TOTAL_BUDGET (64ULL * 1024ULL * 1024ULL)
#define ZD_BP_PERM_SLOTS 16U
#define ZD_BP_DL_MAX 8U
#define ZD_BP_DL_NAME_CAP 64U
#define ZD_BP_DL_URL_CAP 128U
#define ZD_BP_DL_QUARANTINE_BYTES (128ULL * 1024ULL * 1024ULL)
#define ZD_BP_POPUP_SLOTS 8U
#define ZD_BP_POPUP_BUDGET 3U
#define ZD_BP_POPUP_WINDOW_TICKS 100U
#define ZD_BP_BG_MAX_PER_ORIGIN 2U
#define ZD_BP_BG_MAX_TOTAL 8U
#define ZD_BP_BG_MAX_INFLIGHT 8U
#define ZD_BP_BG_MAX_STEPS 64U
#define ZD_BP_BG_TIMER_INTERVAL 10U
#define ZD_BP_FG_TIMER_INTERVAL 1U
#define ZD_BP_RENDERER_MAX 8U
#define ZD_BP_RENDERER_MEMORY_LIMIT (256ULL * 1024ULL * 1024ULL)
#define ZD_BP_RENDERER_TOTAL_LIMIT (512ULL * 1024ULL * 1024ULL)
#define ZD_BP_CRASH_SLOTS 8U
#define ZD_BP_CRASH_WINDOW_TICKS 100U
#define ZD_BP_CRASH_LIMIT 3U
#define ZD_BP_CRASH_BASE_BACKOFF_TICKS 10U
#define ZD_BP_SCAN_MAX_BYTES (64U * 1024U)
#define ZD_BP_UPDATE_VERSION_CAP 24U

/* ---- origin identity ---- */
struct zd_bp_origin {
    uint32_t valid;
    uint32_t opaque;                /* about:blank / opaque origin */
    int scheme;                     /* enum zd_url_scheme */
    char host[ZD_BP_ORIGIN_HOST];
    uint16_t port;                  /* effective port (scheme default applied) */
    char canonical[ZD_BP_ORIGIN_CAP];
};

/* Parse a URL into its origin identity. Rejected URLs yield -22 and an
 * invalid origin (fail closed). Effective port is the explicit port or the
 * scheme default (80/443). */
int zd_bp_origin_parse(const char *url, struct zd_bp_origin *out);
int zd_bp_origin_valid(const struct zd_bp_origin *origin);
int zd_bp_origin_opaque(const struct zd_bp_origin *origin);
/* Same-origin: both valid, both non-opaque, identical canonical origin.
 * Opaque origins never match any origin (including each other). */
int zd_bp_origin_same(const struct zd_bp_origin *a,
                      const struct zd_bp_origin *b);
/* Child origin under an opener: about:blank inherits the opener's origin;
 * anything else parses its own origin. Opaque openers produce opaque
 * children (no privilege inheritance). */
int zd_bp_origin_child(const char *child_url,
                       const struct zd_bp_origin *opener,
                       struct zd_bp_origin *out);

/* ---- storage quotas / isolation ---- */
struct zd_bp_store {
    uint32_t in_use;
    char origin[ZD_BP_ORIGIN_CAP];
    uint64_t used[ZD_BP_STORE_KINDS];
    uint64_t quota;
};
struct zd_bp_storage {
    struct zd_bp_store stores[ZD_BP_STORE_SLOTS];
    uint64_t total_used;
    uint64_t total_budget;
    struct {
        uint32_t charges;
        uint32_t quota_rejections;
        uint32_t total_rejections;
        uint32_t releases;
        uint32_t cleared;
    } stats;
};
void zd_bp_storage_init(struct zd_bp_storage *storage);
/* Charge `bytes` to the origin's store for `kind` (0 local, 1 cache,
 * 2 session). Over the origin quota or the global budget -> -28 and counted;
 * nothing is charged. Unknown/invalid origin -> -22. */
int zd_bp_storage_charge(struct zd_bp_storage *storage,
                         const struct zd_bp_origin *origin, uint32_t kind,
                         uint64_t bytes);
int zd_bp_storage_release(struct zd_bp_storage *storage,
                          const struct zd_bp_origin *origin, uint32_t kind,
                          uint64_t bytes);
uint64_t zd_bp_storage_origin_used(const struct zd_bp_storage *storage,
                                   const struct zd_bp_origin *origin,
                                   uint32_t kind);
uint64_t zd_bp_storage_origin_quota(const struct zd_bp_storage *storage,
                                    const struct zd_bp_origin *origin);
int zd_bp_storage_set_quota(struct zd_bp_storage *storage,
                            const struct zd_bp_origin *origin,
                            uint64_t quota);
int zd_bp_storage_clear_origin(struct zd_bp_storage *storage,
                               const struct zd_bp_origin *origin);
int zd_bp_storage_clear_all(struct zd_bp_storage *storage);
/* Cross-origin access check: storage of `owner` is reachable only from an
 * origin that is same-origin with `owner`. */
int zd_bp_storage_accessible(const struct zd_bp_storage *storage,
                             const struct zd_bp_origin *owner,
                             const struct zd_bp_origin *requester);

/* ---- permission persistence ---- */
enum zd_bp_permission {
    ZD_BP_PERM_GEOLOCATION = 0,
    ZD_BP_PERM_CAMERA,
    ZD_BP_PERM_MICROPHONE,
    ZD_BP_PERM_NOTIFICATIONS,
    ZD_BP_PERM_CLIPBOARD,
    ZD_BP_PERM_COUNT
};
enum zd_bp_perm_duration {
    ZD_BP_PERM_DENIED = 0,
    ZD_BP_PERM_SESSION = 1,
    ZD_BP_PERM_PERSISTENT = 2
};
struct zd_bp_perm_grant {
    uint32_t in_use;
    char origin[ZD_BP_ORIGIN_CAP];
    uint32_t perm;
    enum zd_bp_perm_duration duration;
    uint64_t session;
};
struct zd_bp_permissions {
    struct zd_bp_perm_grant grants[ZD_BP_PERM_SLOTS];
    uint64_t session;
    struct {
        uint32_t granted_session;
        uint32_t granted_persistent;
        uint32_t denied;
        uint32_t revoked_at_session_end;
        uint32_t rejected;
    } stats;
};
void zd_bp_permissions_init(struct zd_bp_permissions *perms);
/* Set a grant for (origin, perm): DENIED removes any existing grant (and
 * counts a denial); SESSION / PERSISTENT store it for the current session. */
int zd_bp_permission_set(struct zd_bp_permissions *perms,
                         const struct zd_bp_origin *origin,
                         enum zd_bp_permission perm,
                         enum zd_bp_perm_duration duration);
/* 1 when granted in the current session; unknown origin/perm -> 0. */
int zd_bp_permission_check(const struct zd_bp_permissions *perms,
                           const struct zd_bp_origin *origin,
                           enum zd_bp_permission perm);
/* End the current session: every SESSION grant is revoked (counted),
 * PERSISTENT grants survive into the new session. */
int zd_bp_permissions_new_session(struct zd_bp_permissions *perms);
uint32_t zd_bp_permission_persisted_count(const struct zd_bp_permissions *perms);

/* ---- download quarantine / executable handling ---- */
enum zd_bp_dl_state {
    ZD_BP_DL_QUARANTINED = 0,
    ZD_BP_DL_CLEAN = 1,
    ZD_BP_DL_RELEASED = 2,
    ZD_BP_DL_DANGEROUS = 3,
    ZD_BP_DL_BLOCKED = 4
};
struct zd_bp_download {
    uint32_t in_use;
    uint32_t id;
    char origin[ZD_BP_ORIGIN_CAP];
    char url[ZD_BP_DL_URL_CAP];
    char filename[ZD_BP_DL_NAME_CAP];
    uint64_t bytes;
    uint32_t executable;
    uint32_t user_confirmed;
    enum zd_bp_dl_state state;
};
struct zd_bp_downloads {
    struct zd_bp_download items[ZD_BP_DL_MAX];
    uint32_t next_id;
    uint64_t quarantine_bytes;
    uint64_t quarantine_budget;
    struct {
        uint32_t begun;
        uint32_t scanned_clean;
        uint32_t scanned_dangerous;
        uint32_t released;
        uint32_t blocked;
        uint32_t exec_confirm_required;
        uint32_t exec_released_confirmed;
        uint32_t quota_rejections;
        uint32_t rejected;
    } stats;
};
void zd_bp_downloads_init(struct zd_bp_downloads *dl);
/* 1 when the filename has an executable/script double-click extension or
 * no safe extension. Case-insensitive; bounded. */
int zd_bp_filename_is_executable(const char *filename);
/* Begin a download: enters QUARANTINED. Invalid origin/filename/url, or a
 * URL that does not parse to the claiming origin, -> -22; over the quarantine
 * byte budget -> -28; full -> -28. */
int zd_bp_download_begin(struct zd_bp_downloads *dl,
                         const struct zd_bp_origin *origin, const char *url,
                         const char *filename, uint64_t bytes,
                         uint32_t *id_out);
/* Scan verdict for a quarantined item: safe=1 -> CLEAN; safe=0 ->
 * DANGEROUS. Returns 0 or -2 unknown id / -22 bad state. */
int zd_bp_download_scan(struct zd_bp_downloads *dl, uint32_t id, int safe);
/* Release from quarantine: only CLEAN items release; a dangerous item is
 * BLOCKED; an executable item requires user_confirmed and is never released
 * automatically; a still-QUARANTINED item returns -16. */
int zd_bp_download_release(struct zd_bp_downloads *dl, uint32_t id,
                           uint32_t user_confirmed);
/* 1 when the download may be opened after release: never for executable or
 * dangerous/blocked items, and only in RELEASED state. Nothing in this core
 * opens files itself. */
int zd_bp_download_may_open(const struct zd_bp_downloads *dl, uint32_t id);
const struct zd_bp_download *zd_bp_download_find(
    const struct zd_bp_downloads *dl, uint32_t id);

/* ---- popup / background limits ---- */
struct zd_bp_popup_state {
    uint32_t in_use;
    char origin[ZD_BP_ORIGIN_CAP];
    uint32_t granted_in_window;
    uint64_t window_start;
};
struct zd_bp_popups {
    struct zd_bp_popup_state origins[ZD_BP_POPUP_SLOTS];
    uint32_t budget;
    uint64_t window_ticks;
    struct {
        uint32_t requested;
        uint32_t granted;
        uint32_t denied_no_gesture;
        uint32_t denied_budget;
    } stats;
};
void zd_bp_popups_init(struct zd_bp_popups *popups);
/* Request a popup at now_tick. Without a user gesture -> -3 (-EPERM); over
 * the per-origin budget in the current window -> -11 (-EAGAIN). */
int zd_bp_popup_request(struct zd_bp_popups *popups,
                        const struct zd_bp_origin *origin, uint64_t now_tick,
                        uint32_t user_gesture);

struct zd_bp_bg_state {
    uint32_t in_use;
    char origin[ZD_BP_ORIGIN_CAP];
    uint32_t count;
};
enum zd_bp_bg_work_state {
    ZD_BP_BG_WORK_RUNNING = 1,
    ZD_BP_BG_WORK_SUSPENDED = 2
};

/* One in-flight background work item (Stage 7): cooperative stepped
 * execution between begin and a terminal transition (complete /
 * cancelled / timed out). Tokens are unique per item (never 0). */
struct zd_bp_bg_work {
    uint32_t token;
    uint32_t state;         /* enum zd_bp_bg_work_state */
    uint32_t cancelled;     /* cancel latch */
    uint32_t steps_done;
    uint32_t steps_total;
    uint64_t deadline;      /* 0 = no budget */
    char origin[ZD_BP_ORIGIN_CAP];
};

struct zd_bp_background {
    struct zd_bp_bg_state origins[ZD_BP_POPUP_SLOTS];
    uint32_t total;
    uint32_t max_per_origin;
    uint32_t max_total;
    struct {
        uint32_t registered, unregistered, denied;
        uint32_t begun, completed, cancelled, timed_out;
        uint32_t suspended, resumed;
    } stats;
    struct zd_bp_bg_work work[ZD_BP_BG_MAX_INFLIGHT];
    uint32_t next_token;
};
void zd_bp_background_init(struct zd_bp_background *bg);
/* Register/unregister a background tab for an origin. Over the per-origin
 * or total cap -> -28 (counted). Unknown origin -> -22. */
int zd_bp_background_register(struct zd_bp_background *bg,
                              const struct zd_bp_origin *origin);
int zd_bp_background_unregister(struct zd_bp_background *bg,
                                const struct zd_bp_origin *origin);
/* Timer throttling: foreground tabs run at the base interval, background
 * tabs are throttled to at least ZD_BP_BG_TIMER_INTERVAL ticks. */
uint32_t zd_bp_timer_interval(uint32_t background);

/* In-flight background work: cancellable and suspendable.
 *
 * begin_work() binds a bounded stepped item (1..ZD_BP_BG_MAX_STEPS
 * steps, optional tick budget) to a currently registered origin;
 * returns 0 with a fresh token, BP_EINVAL (bad args), BP_ENOENT
 * (origin not registered), BP_ENOSPC (steps over bound is EINVAL;
 * slot table full is BP_EBUSY).
 * work_step() advances one step: 1 = progressed (more remain),
 * 0 = completed (terminal, slot freed), BP_EAGAIN (-11) while
 * suspended (no progress), BP_ECANCELED (-125) when cancelled,
 * BP_ETIMEDOUT (-110) past the budget deadline (both terminal,
 * slot freed), BP_ENOENT for unknown/finished tokens.
 * suspend()/resume() flip RUNNING<->SUSPENDED (wrong-state calls
 * return BP_EAGAIN). cancel() latches cancellation; the next step
 * observes it terminally (cooperative model, like automation).
 * Unregistering an origin down to zero registrations cancels its
 * in-flight items immediately. */
int zd_bp_background_begin_work(struct zd_bp_background *bg,
                                const struct zd_bp_origin *origin,
                                uint32_t steps_total,
                                uint64_t budget_ticks, uint64_t now_tick,
                                uint32_t *token_out);
int zd_bp_background_work_step(struct zd_bp_background *bg,
                               uint32_t token, uint64_t now_tick);
int zd_bp_background_suspend(struct zd_bp_background *bg, uint32_t token);
int zd_bp_background_resume(struct zd_bp_background *bg, uint32_t token);
int zd_bp_background_cancel(struct zd_bp_background *bg, uint32_t token);
/* 0 with state/steps filled (either output may be 0), else BP_ENOENT. */
int zd_bp_background_work_query(const struct zd_bp_background *bg,
                                uint32_t token, uint32_t *state_out,
                                uint32_t *steps_done_out);

/* ---- renderer memory limits ---- */
struct zd_bp_renderer {
    uint32_t in_use;
    uint32_t id;
    uint32_t tab_id;
    char origin[ZD_BP_ORIGIN_CAP];
    uint64_t bytes;
    uint64_t limit;
    uint32_t oom_killed;
};
struct zd_bp_renderers {
    struct zd_bp_renderer items[ZD_BP_RENDERER_MAX];
    uint32_t next_id;
    uint64_t total_bytes;
    uint64_t total_limit;
    uint64_t per_renderer_limit;
    struct {
        uint32_t created;
        uint32_t destroyed;
        uint32_t per_limit_rejections;
        uint32_t total_limit_rejections;
        uint32_t oom_events;
    } stats;
};
void zd_bp_renderers_init(struct zd_bp_renderers *rs);
int zd_bp_renderer_create(struct zd_bp_renderers *rs, uint32_t tab_id,
                          const struct zd_bp_origin *origin,
                          uint32_t *id_out);
/* Charge memory: exceeding the renderer limit kills that renderer (OOM) and
 * returns -28; exceeding the engine-wide total returns -28 and charges
 * nothing. */
int zd_bp_renderer_charge(struct zd_bp_renderers *rs, uint32_t id,
                          uint64_t bytes);
int zd_bp_renderer_release(struct zd_bp_renderers *rs, uint32_t id);
const struct zd_bp_renderer *zd_bp_renderer_find(
    const struct zd_bp_renderers *rs, uint32_t id);

/* ---- crash-loop handling ---- */
struct zd_bp_crash_state {
    uint32_t in_use;
    char origin[ZD_BP_ORIGIN_CAP];
    uint32_t crashes;
    uint64_t window_start;
    uint32_t crash_loop;
    uint64_t backoff_until;
    uint32_t backoff_ticks;
    uint32_t total_crashes;
};
struct zd_bp_crashes {
    struct zd_bp_crash_state origins[ZD_BP_CRASH_SLOTS];
    uint64_t window_ticks;
    uint32_t limit;
    struct {
        uint32_t reported;
        uint32_t loop_entered;
        uint32_t auto_reloads_suppressed;
        uint32_t auto_reloads_allowed;
        uint32_t user_reloads;
    } stats;
};
void zd_bp_crashes_init(struct zd_bp_crashes *crashes);
/* Report a renderer crash at now_tick. Returns 1 when an automatic reload is
 * allowed, 0 when the origin is in a crash loop and auto-reload is
 * suppressed (backoff doubles), -22 on bad input. */
int zd_bp_crash_report(struct zd_bp_crashes *crashes,
                       const struct zd_bp_origin *origin, uint64_t now_tick);
/* 1 when auto-reload is currently allowed at now_tick (backoff elapsed). */
int zd_bp_crash_may_reload(const struct zd_bp_crashes *crashes,
                           const struct zd_bp_origin *origin,
                           uint64_t now_tick);
/* Explicit user reload: always allowed once the backoff has elapsed; clears
 * the crash-loop state and restarts the window. Returns 0 or -16 while the
 * backoff is still pending. */
int zd_bp_crash_user_reload(struct zd_bp_crashes *crashes,
                            const struct zd_bp_origin *origin,
                            uint64_t now_tick);
int zd_bp_crash_in_loop(const struct zd_bp_crashes *crashes,
                        const struct zd_bp_origin *origin);

/* ---- browser update rollback ---- */
struct zd_bp_update {
    uint32_t active;
    char current[ZD_BP_UPDATE_VERSION_CAP];
    char previous[ZD_BP_UPDATE_VERSION_CAP];
    char failed[ZD_BP_UPDATE_VERSION_CAP];
    uint32_t current_healthy;
    uint32_t updates;
    uint32_t rollbacks;
    struct {
        uint32_t activated;
        uint32_t health_passed;
        uint32_t health_failed;
        uint32_t rollback_events;
        uint32_t rejected_versions;
        uint32_t rollback_failures;
    } stats;
};
void zd_bp_update_init(struct zd_bp_update *upd, const char *initial_version);
/* Activate a new version: the current build becomes the rollback target.
 * Refuses a version that previously failed its health check (-3) or equals
 * the current version (-22). */
int zd_bp_update_activate(struct zd_bp_update *upd, const char *version);
/* Health check result. Pass: current build confirmed. Fail: roll back to the
 * previous build, record the failed version as rejected, return 1 when a
 * rollback happened, 0 when health passed, -16 when there is nothing to roll
 * back to (the first build failed), -22 bad input. */
int zd_bp_update_health(struct zd_bp_update *upd, int healthy);
const char *zd_bp_update_version(const struct zd_bp_update *upd);

/* ---- malformed-content validators ---- */
struct zd_bp_scan_result {
    uint32_t tokens;
    uint32_t rejected;
    uint32_t truncated;
    uint32_t scripts;
    uint32_t event_handlers;
    uint32_t dangerous_urls;
    uint32_t max_depth;
};
/* Bounded HTML token scan: counts script/event-handler/javascript: hazards
 * and caps nesting; over-long input is truncated, never read past `len`.
 * Returns 0 (scanned, possibly with hazards counted) or -22 (null/short). */
int zd_bp_scan_html(const char *data, uint32_t len,
                    struct zd_bp_scan_result *out);
/* Produce a hazard-free copy: drops <script>...</script> blocks and
 * javascript: attribute values, strips on* handlers. Bounded output; returns
 * sanitized length or -22. */
int zd_bp_sanitize_html(const char *data, uint32_t len, char *out,
                        uint32_t cap);
/* Bounded CSS scan: balanced braces, depth cap, rejects expression() and
 * javascript: URLs. Returns 0 or -22 on malformed/oversize input. */
int zd_bp_scan_css(const char *data, uint32_t len,
                   struct zd_bp_scan_result *out);
/* Bounded JS token scan: strings/comments must terminate, nesting is capped,
 * no token exceeds the configured maximum. Returns 0 or -22. */
int zd_bp_scan_js(const char *data, uint32_t len,
                  struct zd_bp_scan_result *out);
/* Bounded media-container scan (RIFF and ISO-BMFF box lengths): every
 * declared length must fit inside the buffer or the file is rejected -22. */
int zd_bp_scan_media(const unsigned char *data, uint32_t len,
                     struct zd_bp_scan_result *out);
/* Font glyph index bounds: 1 for a printable glyph in the compiled-in 8x8
 * table, 0 otherwise. */
int zd_bp_scan_font_glyph(uint32_t code);

/* ---- renderer escape assumptions ---- */
/* The renderer sandbox profile grants display output only: no filesystem
 * write, no server sockets, no process spawn, no audio/device access. */
uint32_t zd_bp_renderer_sandbox_mask(void);
/* Install/refresh the "renderer" profile in a sandbox core. */
int zd_bp_renderer_sandbox_provision(struct zd_sandbox *sb);
/* Check a renderer operation class: 0 allowed, -1 denied and audited. */
int zd_bp_renderer_sandbox_check(struct zd_sandbox *sb, int cls);

#endif /* ZEROOS_DESKTOP_BROWSER_POLICY_H */
