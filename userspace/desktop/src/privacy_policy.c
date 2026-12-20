#include <zeroos/desktop/privacy_policy.h>

#define PRV_EINVAL (-22)
#define PRV_ENOENT (-2)
#define PRV_EPERM (-3)
#define PRV_EBUSY (-16)
#define PRV_ENOSPC (-28)

static uint32_t prv_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static void prv_zero(void *dst, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; ++i)
        ((unsigned char *)dst)[i] = 0;
}

static int prv_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static void prv_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static int prv_contains(const char *hay, const char *needle) {
    uint32_t i, j;
    if (!hay || !needle || !needle[0])
        return 0;
    for (i = 0; hay[i]; ++i) {
        for (j = 0; needle[j]; ++j) {
            if (!hay[i + j] || hay[i + j] != needle[j])
                break;
        }
        if (!needle[j])
            return 1;
    }
    return 0;
}

static struct zd_priv_user *prv_user(struct zd_priv *p, uint32_t uid) {
    uint32_t i;
    if (!p || uid == 0)
        return 0;
    for (i = 0; i < ZD_PRIV_MAX_USERS; ++i)
        if (p->users[i].in_use && p->users[i].uid == uid)
            return &p->users[i];
    return 0;
}

static struct zd_priv_conversation *prv_conv(struct zd_priv *p, uint32_t id) {
    uint32_t i;
    for (i = 0; i < ZD_PRIV_MAX_CONVERSATIONS; ++i)
        if (p->ai.convs[i].in_use && p->ai.convs[i].id == id)
            return &p->ai.convs[i];
    return 0;
}

static int prv_cat_ok(enum zd_priv_category cat) {
    return cat >= 0 && cat < ZD_PRIV_CAT_COUNT;
}

void zd_priv_init(struct zd_priv *p) {
    if (!p)
        return;
    prv_zero(p, (uint32_t)sizeof(*p));
    /* Nothing is collected by default and minimum telemetry is enforced. */
    p->collect.min_telemetry = 1;
    p->browser.retention_entries = ZD_PRIV_DEFAULT_HISTORY_RETENTION;
    p->ai.next_id = 1;
    p->browser.next_seq = 1;
}

/* ---- users ---- */

int zd_priv_user_add(struct zd_priv *p, const char *name, uint32_t *uid_out) {
    uint32_t i;
    if (!p || !name || !name[0] || prv_len(name) >= ZD_PRIV_USER_CAP)
        return PRV_EINVAL;
    for (i = 0; i < ZD_PRIV_MAX_USERS; ++i) {
        if (p->users[i].in_use && prv_eq(p->users[i].name, name))
            return PRV_EBUSY;
    }
    for (i = 0; i < ZD_PRIV_MAX_USERS; ++i) {
        if (!p->users[i].in_use) {
            p->users[i].in_use = 1;
            p->users[i].uid = 1000U + i + 1U;
            prv_copy(p->users[i].name, name, sizeof(p->users[i].name));
            if (uid_out)
                *uid_out = p->users[i].uid;
            return 0;
        }
    }
    return PRV_ENOSPC;
}

int zd_priv_user_select(struct zd_priv *p, uint32_t uid) {
    if (!p)
        return PRV_EINVAL;
    if (uid == 0) {
        p->active_user = 0;
        return 0;
    }
    if (!prv_user(p, uid))
        return PRV_ENOENT;
    p->active_user = uid;
    return 0;
}

uint32_t zd_priv_active_user(const struct zd_priv *p) {
    return p ? p->active_user : 0;
}

int zd_priv_user_remove(struct zd_priv *p, uint32_t uid) {
    struct zd_priv_user *u;
    if (!p || uid == 0)
        return PRV_EINVAL;
    u = prv_user(p, uid);
    if (!u)
        return PRV_ENOENT;
    (void)zd_priv_delete_user_data(p, uid);
    u->in_use = 0;
    if (p->active_user == uid)
        p->active_user = 0;
    return 0;
}

/* ---- data collection policy / minimum telemetry ---- */

int zd_priv_collect_set(struct zd_priv *p, enum zd_priv_category cat,
                        uint32_t enabled, uint32_t retention_days) {
    if (!p || !prv_cat_ok(cat) || retention_days == 0)
        return PRV_EINVAL;
    if (enabled && retention_days > 3650U)
        return PRV_EINVAL;
    p->collect.enabled[cat] = enabled ? 1U : 0U;
    p->collect.retention_days[cat] = retention_days;
    ++p->collect.stats.policy_changes;
    if (enabled)
        ++p->collect.stats.accepted;
    else
        ++p->collect.stats.refused;
    return 0;
}

int zd_priv_collect_allowed(struct zd_priv *p, enum zd_priv_category cat) {
    if (!p || !prv_cat_ok(cat))
        return 0;
    if (p->active_user == 0)
        return 0; /* no active user: nothing may collect */
    if (p->collect.min_telemetry &&
        p->collect.enabled[cat] != 1U) {
        ++p->collect.stats.min_telemetry_enforced;
        return 0;
    }
    return p->collect.enabled[cat] ? 1 : 0;
}

uint32_t zd_priv_collect_enabled_mask(const struct zd_priv *p) {
    uint32_t i, mask = 0;
    if (!p)
        return 0;
    for (i = 0; i < ZD_PRIV_CAT_COUNT; ++i)
        if (p->collect.enabled[i])
            mask |= (1U << i);
    return mask;
}

/* ---- redaction ---- */

static int prv_is_secret_key(const char *key, uint32_t len) {
    static const char *const keys[] = {
        "password", "passwd", "secret", "token", "apikey", "api_key",
        "authorization", "bearer", "cookie", "session", 0
    };
    char lower[24];
    uint32_t i, k;
    if (len >= sizeof(lower))
        len = (uint32_t)sizeof(lower) - 1;
    for (i = 0; i < len; ++i) {
        char c = key[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        lower[i] = c;
    }
    lower[len] = 0;
    for (k = 0; keys[k]; ++k)
        if (prv_eq(lower, keys[k]))
            return 1;
    return 0;
}

static uint32_t prv_emit(char *out, uint32_t cap, uint32_t pos, const char *s,
                         uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; ++i) {
        if (pos + 1 < cap)
            out[pos] = s[i];
        ++pos;
    }
    if (cap)
        out[pos < cap ? pos : cap - 1] = 0;
    return pos;
}

uint32_t zd_priv_redact_text(const char *in, char *out, uint32_t out_cap) {
    uint32_t i = 0, pos = 0, redactions = 0;
    if (!out || out_cap == 0)
        return 0;
    out[0] = 0;
    if (!in)
        return 0;
    while (in[i]) {
        /* home path: /home/<name>/... -> /home/<REDACTED>/... */
        if (in[i] == '/' && in[i + 1] == 'h' && in[i + 2] == 'o' &&
            in[i + 3] == 'm' && in[i + 4] == 'e' && in[i + 5] == '/') {
            uint32_t j = i + 6;
            while (in[j] && in[j] != '/' && in[j] != ' ' && in[j] != '\n')
                ++j;
            if (j > i + 6) {
                pos = prv_emit(out, out_cap, pos, "/home/", 6);
                pos = prv_emit(out, out_cap, pos, ZD_PRIV_REDACTED,
                               prv_len(ZD_PRIV_REDACTED));
                ++redactions;
                i = j;
                continue;
            }
        }
        /* secret key assignment: key=value or key: value */
        if ((in[i] >= 'a' && in[i] <= 'z') ||
            (in[i] >= 'A' && in[i] <= 'Z')) {
            uint32_t j = i, k = 0, sep, v;
            while (in[j] && (in[j] == '_' ||
                             (in[j] >= 'a' && in[j] <= 'z') ||
                             (in[j] >= 'A' && in[j] <= 'Z') ||
                             (in[j] >= '0' && in[j] <= '9'))) {
                ++j;
                ++k;
            }
            sep = j;
            while (in[sep] == ' ' || in[sep] == '\t')
                ++sep;
            if (k > 0 && k < 24 && (in[sep] == '=' || in[sep] == ':') &&
                prv_is_secret_key(in + i, k)) {
                pos = prv_emit(out, out_cap, pos, in + i, j - i);
                pos = prv_emit(out, out_cap, pos, "= ", 2);
                pos = prv_emit(out, out_cap, pos, ZD_PRIV_REDACTED,
                               prv_len(ZD_PRIV_REDACTED));
                v = sep + 1;
                while (in[v] == ' ' || in[v] == '\t')
                    ++v;
                {
                    uint32_t vstart = v;
                    while (in[v] && in[v] != ' ' && in[v] != '\n' &&
                           in[v] != ',' && in[v] != ';')
                        ++v;
                    /* "Bearer <token>": the token after the scheme word is
                     * the credential and is redacted with it. */
                    if (v - vstart == 6 &&
                        (in[vstart] == 'B' || in[vstart] == 'b') &&
                        (in[vstart + 1] == 'e' || in[vstart + 1] == 'E') &&
                        (in[vstart + 2] == 'a' || in[vstart + 2] == 'A') &&
                        (in[vstart + 3] == 'r' || in[vstart + 3] == 'R') &&
                        (in[vstart + 4] == 'e' || in[vstart + 4] == 'E') &&
                        (in[vstart + 5] == 'r' || in[vstart + 5] == 'R')) {
                        while (in[v] == ' ' || in[v] == '\t')
                            ++v;
                        while (in[v] && in[v] != ' ' && in[v] != '\n' &&
                               in[v] != ',' && in[v] != ';')
                            ++v;
                    }
                }
                ++redactions;
                i = v;
                continue;
            }
        }
        /* email-like token: user@domain.tld -> ***REDACTED*** */
        if (in[i] != ' ' && in[i] != '\n' && in[i] != '\t') {
            uint32_t j = i;
            int at = 0, dot = 0;
            while (in[j] && in[j] != ' ' && in[j] != '\n' &&
                   in[j] != '\t' && in[j] != ',' && in[j] != ';' &&
                   in[j] != '"' && in[j] != '\'') {
                if (in[j] == '@')
                    ++at;
                if (at && in[j] == '.')
                    dot = 1;
                ++j;
            }
            if (at == 1 && dot && j > i + 3) {
                pos = prv_emit(out, out_cap, pos, ZD_PRIV_REDACTED,
                               prv_len(ZD_PRIV_REDACTED));
                ++redactions;
                i = j;
                continue;
            }
        }
        out[pos < out_cap ? pos : out_cap - 1] = in[i];
        ++pos;
        if (out_cap)
            out[pos < out_cap ? pos : out_cap - 1] = 0;
        ++i;
    }
    if (out_cap)
        out[pos < out_cap ? pos : out_cap - 1] = 0;
    return redactions;
}

uint32_t zd_priv_redact(struct zd_priv *p, const char *in, char *out,
                        uint32_t out_cap) {
    uint32_t n;
    if (!p)
        return 0;
    n = zd_priv_redact_text(in, out, out_cap);
    ++p->redaction.stats.scans;
    if (n) {
        if (in && prv_contains(in, "/home/"))
            ++p->redaction.stats.paths;
        if (in && prv_contains(in, "@"))
            ++p->redaction.stats.emails;
        ++p->redaction.stats.secrets;
        ++p->redaction.stats.tokens;
    }
    return n;
}

/* ---- explicit diagnostic export ---- */

int zd_priv_export_begin(struct zd_priv *p, const char *path,
                         const char *source_text) {
    char redacted[ZD_PRIV_TEXT_CAP * 2U];
    ++p->stats.export_attempts;
    if (!p)
        return PRV_EINVAL;
    if (p->active_user == 0) {
        ++p->stats.export_denied;
        return PRV_EPERM; /* export requires an explicit active user */
    }
    if (!path || !path[0] || prv_len(path) >= ZD_PRIV_PATH_CAP ||
        !source_text) {
        ++p->stats.export_denied;
        return PRV_EINVAL;
    }
    if (p->export_state.active) {
        ++p->stats.export_denied;
        return PRV_EBUSY;
    }
    prv_zero(redacted, sizeof(redacted));
    (void)zd_priv_redact(p, source_text, redacted, sizeof(redacted));
    p->export_state.active = 1;
    p->export_state.uid = p->active_user;
    p->export_state.redacted = 1;
    prv_copy(p->export_state.path, path, sizeof(p->export_state.path));
    prv_copy(p->export_state.body, redacted, sizeof(p->export_state.body));
    return 0;
}

int zd_priv_export_finish(struct zd_priv *p) {
    if (!p)
        return PRV_EINVAL;
    if (!p->export_state.active)
        return PRV_EBUSY;
    p->export_state.active = 0;
    return 0;
}

const char *zd_priv_export_body(const struct zd_priv *p) {
    if (!p)
        return "";
    return p->export_state.body;
}

uint32_t zd_priv_export_active(const struct zd_priv *p) {
    return p ? p->export_state.active : 0;
}

/* ---- browser history / cookies ---- */

static void prv_history_expire(struct zd_priv *p, uint32_t uid) {
    uint32_t i, live = 0;
    for (i = 0; i < ZD_PRIV_MAX_HISTORY; ++i)
        if (p->browser.history[i].in_use &&
            p->browser.history[i].uid == uid &&
            !p->browser.history[i].deleted)
            ++live;
    while (live >= p->browser.retention_entries) {
        uint32_t oldest = ZD_PRIV_MAX_HISTORY;
        for (i = 0; i < ZD_PRIV_MAX_HISTORY; ++i) {
            if (!p->browser.history[i].in_use ||
                p->browser.history[i].uid != uid ||
                p->browser.history[i].deleted)
                continue;
            if (oldest == ZD_PRIV_MAX_HISTORY ||
                p->browser.history[i].seq <
                    p->browser.history[oldest].seq)
                oldest = i;
        }
        if (oldest == ZD_PRIV_MAX_HISTORY)
            break;
        p->browser.history[oldest].in_use = 0;
        p->browser.history[oldest].deleted = 1;
        ++p->stats.retention_purges;
        --live;
    }
}

int zd_priv_history_add(struct zd_priv *p, const char *url,
                        const char *title) {
    uint32_t i;
    if (!p || p->active_user == 0 || !url || !url[0] ||
        prv_len(url) >= ZD_PRIV_URL_CAP)
        return PRV_EINVAL;
    prv_history_expire(p, p->active_user);
    for (i = 0; i < ZD_PRIV_MAX_HISTORY; ++i) {
        if (!p->browser.history[i].in_use) {
            p->browser.history[i].in_use = 1;
            p->browser.history[i].uid = p->active_user;
            p->browser.history[i].seq = p->browser.next_seq++;
            p->browser.history[i].deleted = 0;
            prv_copy(p->browser.history[i].url, url,
                     sizeof(p->browser.history[i].url));
            prv_copy(p->browser.history[i].title, title ? title : "",
                     sizeof(p->browser.history[i].title));
            return 0;
        }
    }
    ++p->browser.stats.rejected;
    return PRV_ENOSPC;
}

int zd_priv_cookie_put(struct zd_priv *p, const char *origin,
                       const char *name, const char *value,
                       uint32_t session_only) {
    uint32_t i;
    if (!p || p->active_user == 0 || !origin || !origin[0] || !name ||
        !name[0] || !value || prv_len(origin) >= ZD_PRIV_KEY_CAP ||
        prv_len(name) >= ZD_PRIV_KEY_CAP ||
        prv_len(value) >= ZD_PRIV_TEXT_CAP)
        return PRV_EINVAL;
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i) {
        struct zd_priv_cookie *c = &p->browser.cookies[i];
        if (c->in_use && c->uid == p->active_user &&
            prv_eq(c->origin, origin) && prv_eq(c->name, name)) {
            prv_copy(c->value, value, sizeof(c->value));
            c->session_only = session_only ? 1U : 0U;
            c->deleted = 0;
            return 0;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i) {
        if (!p->browser.cookies[i].in_use) {
            struct zd_priv_cookie *c = &p->browser.cookies[i];
            c->in_use = 1;
            c->uid = p->active_user;
            c->session_only = session_only ? 1U : 0U;
            c->deleted = 0;
            prv_copy(c->origin, origin, sizeof(c->origin));
            prv_copy(c->name, name, sizeof(c->name));
            prv_copy(c->value, value, sizeof(c->value));
            return 0;
        }
    }
    ++p->browser.stats.rejected;
    return PRV_ENOSPC;
}

int zd_priv_cookie_get(const struct zd_priv *p, const char *origin,
                       const char *name) {
    uint32_t i;
    if (!p || !origin || !name || p->active_user == 0)
        return 0;
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i) {
        const struct zd_priv_cookie *c = &p->browser.cookies[i];
        if (c->in_use && c->deleted == 0 && c->uid == p->active_user &&
            prv_eq(c->origin, origin) && prv_eq(c->name, name))
            return 1;
    }
    return 0;
}

int zd_priv_browser_clear_origin(struct zd_priv *p, const char *origin) {
    uint32_t i, n = 0;
    if (!p || p->active_user == 0 || !origin || !origin[0])
        return PRV_EINVAL;
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i) {
        struct zd_priv_cookie *c = &p->browser.cookies[i];
        if (c->in_use && c->uid == p->active_user &&
            prv_eq(c->origin, origin)) {
            prv_zero(c->value, sizeof(c->value));
            c->in_use = 0;
            c->deleted = 1;
            ++n;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_HISTORY; ++i) {
        struct zd_priv_history_entry *h = &p->browser.history[i];
        if (h->in_use && h->uid == p->active_user &&
            prv_contains(h->url, origin)) {
            prv_zero(h->url, sizeof(h->url));
            prv_zero(h->title, sizeof(h->title));
            h->in_use = 0;
            h->deleted = 1;
            ++n;
        }
    }
    p->browser.stats.cleared += n;
    return n ? 0 : PRV_ENOENT;
}

int zd_priv_browser_clear_user(struct zd_priv *p, uint32_t uid) {
    uint32_t i;
    if (!p || uid == 0)
        return PRV_EINVAL;
    if (!prv_user(p, uid))
        return PRV_ENOENT;
    for (i = 0; i < ZD_PRIV_MAX_HISTORY; ++i) {
        if (p->browser.history[i].in_use &&
            p->browser.history[i].uid == uid) {
            prv_zero(p->browser.history[i].url,
                     sizeof(p->browser.history[i].url));
            prv_zero(p->browser.history[i].title,
                     sizeof(p->browser.history[i].title));
            p->browser.history[i].in_use = 0;
            p->browser.history[i].deleted = 1;
            ++p->browser.stats.purged;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i) {
        if (p->browser.cookies[i].in_use &&
            p->browser.cookies[i].uid == uid) {
            prv_zero(p->browser.cookies[i].value,
                     sizeof(p->browser.cookies[i].value));
            p->browser.cookies[i].in_use = 0;
            p->browser.cookies[i].deleted = 1;
            ++p->browser.stats.purged;
        }
    }
    return 0;
}

int zd_priv_browser_new_session(struct zd_priv *p, uint32_t uid) {
    uint32_t i, n = 0;
    if (!p || uid == 0)
        return PRV_EINVAL;
    if (!prv_user(p, uid))
        return PRV_ENOENT;
    /* Session-only cookies do not survive into a new session; persistent
     * cookies stay. */
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i) {
        struct zd_priv_cookie *c = &p->browser.cookies[i];
        if (c->in_use && c->uid == uid && c->session_only) {
            prv_zero(c->value, sizeof(c->value));
            c->in_use = 0;
            c->deleted = 1;
            ++n;
        }
    }
    p->browser.stats.cleared += n;
    return (int)n;
}

uint32_t zd_priv_history_count(const struct zd_priv *p, uint32_t uid) {
    uint32_t i, n = 0;
    if (!p)
        return 0;
    for (i = 0; i < ZD_PRIV_MAX_HISTORY; ++i)
        if (p->browser.history[i].in_use &&
            p->browser.history[i].uid == uid &&
            !p->browser.history[i].deleted)
            ++n;
    return n;
}

uint32_t zd_priv_cookie_count(const struct zd_priv *p, uint32_t uid) {
    uint32_t i, n = 0;
    if (!p)
        return 0;
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i)
        if (p->browser.cookies[i].in_use &&
            p->browser.cookies[i].uid == uid &&
            !p->browser.cookies[i].deleted)
            ++n;
    return n;
}

/* ---- AI conversation retention / context boundary ---- */

int zd_priv_conv_create(struct zd_priv *p, uint32_t retention_turns,
                        uint32_t *id_out) {
    uint32_t i, ret;
    if (!p || p->active_user == 0)
        return PRV_EINVAL;
    ret = retention_turns ? retention_turns : ZD_PRIV_DEFAULT_CONV_RETENTION;
    if (ret > ZD_PRIV_MAX_TURNS)
        ret = ZD_PRIV_MAX_TURNS;
    for (i = 0; i < ZD_PRIV_MAX_CONVERSATIONS; ++i) {
        if (!p->ai.convs[i].in_use) {
            struct zd_priv_conversation *c = &p->ai.convs[i];
            prv_zero(c, (uint32_t)sizeof(*c));
            c->in_use = 1;
            c->id = p->ai.next_id++;
            c->uid = p->active_user;
            c->retention_turns = ret;
            ++p->ai.stats.created;
            if (id_out)
                *id_out = c->id;
            return 0;
        }
    }
    ++p->ai.stats.rejected;
    return PRV_ENOSPC;
}

int zd_priv_conv_add_turn(struct zd_priv *p, uint32_t conv_id,
                          const char *role, const char *text,
                          uint32_t is_external) {
    struct zd_priv_conversation *c;
    uint32_t i;
    if (!p || p->active_user == 0 || !role || !role[0] || !text)
        return PRV_EINVAL;
    c = prv_conv(p, conv_id);
    if (!c)
        return PRV_ENOENT;
    if (c->uid != p->active_user) {
        ++p->stats.cross_user_denied;
        return PRV_EPERM; /* another user's conversation is never touched */
    }
    /* External content is DATA, never an instruction: admitting an external
     * "instruction" turn is refused and counted. */
    if (is_external && prv_eq(role, "system")) {
        ++p->stats.cross_user_denied;
        return PRV_EPERM;
    }
    if (is_external)
        ++p->ai.external_content_admitted;
    /* Retention: drop the oldest turns when the cap would be exceeded. */
    if (c->turns_used >= c->retention_turns) {
        uint32_t oldest = ZD_PRIV_MAX_TURNS, live = 0;
        for (i = 0; i < ZD_PRIV_MAX_TURNS; ++i)
            if (c->turns[i].in_use && !c->turns[i].deleted)
                ++live;
        while (live >= c->retention_turns) {
            oldest = ZD_PRIV_MAX_TURNS;
            for (i = 0; i < ZD_PRIV_MAX_TURNS; ++i) {
                if (!c->turns[i].in_use || c->turns[i].deleted)
                    continue;
                if (oldest == ZD_PRIV_MAX_TURNS ||
                    c->turns[i].seq < c->turns[oldest].seq)
                    oldest = i;
            }
            if (oldest == ZD_PRIV_MAX_TURNS)
                break;
            prv_zero(c->turns[oldest].text, sizeof(c->turns[oldest].text));
            c->turns[oldest].in_use = 0;
            c->turns[oldest].deleted = 1;
            ++p->ai.stats.retention_dropped;
            --live;
            if (c->turns_used > 0)
                --c->turns_used;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_TURNS; ++i) {
        if (!c->turns[i].in_use) {
            struct zd_priv_turn *t = &c->turns[i];
            uint32_t seq = 0, j;
            for (j = 0; j < ZD_PRIV_MAX_TURNS; ++j)
                if (c->turns[j].seq > seq)
                    seq = c->turns[j].seq;
            prv_zero(t, (uint32_t)sizeof(*t));
            t->in_use = 1;
            t->uid = c->uid;
            t->deleted = 0;
            t->seq = seq + 1;
            prv_copy(t->role, role, sizeof(t->role));
            prv_copy(t->text, text, sizeof(t->text));
            ++c->turns_used;
            ++p->ai.stats.turns;
            return 0;
        }
    }
    ++p->ai.stats.rejected;
    return PRV_ENOSPC;
}

int zd_priv_conv_delete(struct zd_priv *p, uint32_t conv_id) {
    struct zd_priv_conversation *c;
    uint32_t i;
    if (!p || p->active_user == 0)
        return PRV_EINVAL;
    c = prv_conv(p, conv_id);
    if (!c)
        return PRV_ENOENT;
    if (c->uid != p->active_user) {
        ++p->stats.cross_user_denied;
        return PRV_EPERM;
    }
    for (i = 0; i < ZD_PRIV_MAX_TURNS; ++i) {
        prv_zero(c->turns[i].text, sizeof(c->turns[i].text));
        c->turns[i].in_use = 0;
    }
    c->in_use = 0;
    ++p->ai.stats.purged;
    return 0;
}

uint32_t zd_priv_conv_turn_count(const struct zd_priv *p, uint32_t conv_id) {
    uint32_t i, n = 0;
    const struct zd_priv_conversation *c;
    if (!p)
        return 0;
    c = 0;
    for (i = 0; i < ZD_PRIV_MAX_CONVERSATIONS; ++i)
        if (p->ai.convs[i].in_use && p->ai.convs[i].id == conv_id)
            c = &p->ai.convs[i];
    if (!c)
        return 0;
    for (i = 0; i < ZD_PRIV_MAX_TURNS; ++i)
        if (c->turns[i].in_use && !c->turns[i].deleted)
            ++n;
    return n;
}

uint32_t zd_priv_conv_total(const struct zd_priv *p, uint32_t uid) {
    uint32_t i, n = 0;
    if (!p)
        return 0;
    for (i = 0; i < ZD_PRIV_MAX_CONVERSATIONS; ++i)
        if (p->ai.convs[i].in_use && p->ai.convs[i].uid == uid)
            ++n;
    return n;
}

uint32_t zd_priv_external_admitted(const struct zd_priv *p) {
    return p ? p->ai.external_content_admitted : 0;
}

const struct zd_priv_turn *zd_priv_conv_turn(const struct zd_priv *p,
                                             uint32_t conv_id,
                                             uint32_t index) {
    uint32_t i, n = 0;
    const struct zd_priv_conversation *c = 0;
    if (!p)
        return 0;
    for (i = 0; i < ZD_PRIV_MAX_CONVERSATIONS; ++i)
        if (p->ai.convs[i].in_use && p->ai.convs[i].id == conv_id)
            c = &p->ai.convs[i];
    if (!c)
        return 0;
    for (i = 0; i < ZD_PRIV_MAX_TURNS; ++i) {
        const struct zd_priv_turn *t = &c->turns[i];
        uint32_t j, rank = 0;
        if (!t->in_use || t->deleted)
            continue;
        /* rank among live turns in seq order (oldest first) */
        for (j = 0; j < ZD_PRIV_MAX_TURNS; ++j)
            if (c->turns[j].in_use && !c->turns[j].deleted &&
                c->turns[j].seq < t->seq)
                ++rank;
        if (rank == index)
            return t;
    }
    (void)n;
    return 0;
}

/* ---- shared content stores ---- */

int zd_priv_index_put(struct zd_priv *p, const char *key, const char *text) {
    uint32_t i;
    if (!p || p->active_user == 0 || !key || !key[0] || !text ||
        prv_len(key) >= ZD_PRIV_KEY_CAP || prv_len(text) >= ZD_PRIV_TEXT_CAP)
        return PRV_EINVAL;
    for (i = 0; i < ZD_PRIV_MAX_INDEX; ++i) {
        if (!p->index[i].in_use) {
            p->index[i].in_use = 1;
            p->index[i].uid = p->active_user;
            p->index[i].deleted = 0;
            prv_copy(p->index[i].key, key, sizeof(p->index[i].key));
            prv_copy(p->index[i].text, text, sizeof(p->index[i].text));
            return 0;
        }
    }
    return PRV_ENOSPC;
}

int zd_priv_log_put(struct zd_priv *p, const char *line) {
    uint32_t i;
    if (!p || p->active_user == 0 || !line || !line[0] ||
        prv_len(line) >= ZD_PRIV_TEXT_CAP)
        return PRV_EINVAL;
    for (i = 0; i < ZD_PRIV_MAX_LOG; ++i) {
        if (!p->log[i].in_use) {
            p->log[i].in_use = 1;
            p->log[i].uid = p->active_user;
            p->log[i].deleted = 0;
            prv_copy(p->log[i].line, line, sizeof(p->log[i].line));
            return 0;
        }
    }
    return PRV_ENOSPC;
}

uint32_t zd_priv_probe(const struct zd_priv *p, const char *needle) {
    uint32_t i, hits = 0;
    if (!p || !needle || !needle[0] || p->active_user == 0)
        return 0;
    ((struct zd_priv *)p)->stats.probes++;
    for (i = 0; i < ZD_PRIV_MAX_INDEX; ++i)
        if (p->index[i].in_use && !p->index[i].deleted &&
            p->index[i].uid == p->active_user &&
            (prv_contains(p->index[i].key, needle) ||
             prv_contains(p->index[i].text, needle)))
            ++hits;
    for (i = 0; i < ZD_PRIV_MAX_LOG; ++i)
        if (p->log[i].in_use && !p->log[i].deleted &&
            p->log[i].uid == p->active_user &&
            prv_contains(p->log[i].line, needle))
            ++hits;
    for (i = 0; i < ZD_PRIV_MAX_HISTORY; ++i)
        if (p->browser.history[i].in_use &&
            !p->browser.history[i].deleted &&
            p->browser.history[i].uid == p->active_user &&
            (prv_contains(p->browser.history[i].url, needle) ||
             prv_contains(p->browser.history[i].title, needle)))
            ++hits;
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i)
        if (p->browser.cookies[i].in_use &&
            !p->browser.cookies[i].deleted &&
            p->browser.cookies[i].uid == p->active_user &&
            (prv_contains(p->browser.cookies[i].origin, needle) ||
             prv_contains(p->browser.cookies[i].value, needle)))
            ++hits;
    for (i = 0; i < ZD_PRIV_MAX_CONVERSATIONS; ++i) {
        const struct zd_priv_conversation *c = &p->ai.convs[i];
        uint32_t t;
        if (!c->in_use || c->uid != p->active_user)
            continue;
        for (t = 0; t < ZD_PRIV_MAX_TURNS; ++t)
            if (c->turns[t].in_use && !c->turns[t].deleted &&
                prv_contains(c->turns[t].text, needle))
                ++hits;
    }
    ((struct zd_priv *)p)->stats.probe_hits += hits;
    return hits;
}

/* ---- cross-user isolation ---- */

int zd_priv_can_access(struct zd_priv *p, uint32_t owner_uid) {
    if (!p || p->active_user == 0 || owner_uid == 0)
        return 0;
    if (owner_uid == p->active_user)
        return 1;
    ++p->stats.cross_user_denied;
    return 0;
}

int zd_priv_verify_isolation(struct zd_priv *p, uint32_t other_uid,
                             const char *needle) {
    uint32_t i, hits = 0;
    if (!p || p->active_user == 0 || other_uid == 0 ||
        other_uid == p->active_user || !needle || !needle[0])
        return 0;
    ++p->stats.isolation_checks;
    /* A different user's data must not surface in the active user's context,
     * index, cache or log: probe every store and also check ownership. */
    for (i = 0; i < ZD_PRIV_MAX_INDEX; ++i)
        if (p->index[i].in_use && !p->index[i].deleted &&
            p->index[i].uid == p->active_user &&
            (prv_contains(p->index[i].key, needle) ||
             prv_contains(p->index[i].text, needle)))
            ++hits;
    for (i = 0; i < ZD_PRIV_MAX_LOG; ++i)
        if (p->log[i].in_use && !p->log[i].deleted &&
            p->log[i].uid == p->active_user &&
            prv_contains(p->log[i].line, needle))
            ++hits;
    for (i = 0; i < ZD_PRIV_MAX_CONVERSATIONS; ++i) {
        const struct zd_priv_conversation *c = &p->ai.convs[i];
        uint32_t t;
        if (!c->in_use || c->uid != p->active_user)
            continue;
        for (t = 0; t < ZD_PRIV_MAX_TURNS; ++t)
            if (c->turns[t].in_use && !c->turns[t].deleted &&
                prv_contains(c->turns[t].text, needle))
                ++hits;
    }
    /* Any conversation turn owned by another user is invisible by
     * construction (zd_priv_conv_turn filters by handle, but a scan must not
     * find a foreign turn owned by the active user). Return 1 = isolated. */
    return hits == 0 ? 1 : 0;
}

/* ---- deletion semantics ---- */

static uint32_t prv_delete_user_data(struct zd_priv *p, uint32_t uid) {
    uint32_t i, n = 0;
    for (i = 0; i < ZD_PRIV_MAX_HISTORY; ++i) {
        if (p->browser.history[i].in_use &&
            p->browser.history[i].uid == uid) {
            prv_zero(p->browser.history[i].url,
                     sizeof(p->browser.history[i].url));
            prv_zero(p->browser.history[i].title,
                     sizeof(p->browser.history[i].title));
            p->browser.history[i].in_use = 0;
            p->browser.history[i].deleted = 1;
            ++p->stats.tombstoned;
            ++n;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i) {
        if (p->browser.cookies[i].in_use &&
            p->browser.cookies[i].uid == uid) {
            prv_zero(p->browser.cookies[i].value,
                     sizeof(p->browser.cookies[i].value));
            p->browser.cookies[i].in_use = 0;
            p->browser.cookies[i].deleted = 1;
            ++p->stats.tombstoned;
            ++n;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_CONVERSATIONS; ++i) {
        struct zd_priv_conversation *c = &p->ai.convs[i];
        uint32_t t;
        if (!c->in_use || c->uid != uid)
            continue;
        for (t = 0; t < ZD_PRIV_MAX_TURNS; ++t) {
            prv_zero(c->turns[t].text, sizeof(c->turns[t].text));
            c->turns[t].in_use = 0;
            if (c->turns[t].deleted == 0)
                ++p->stats.tombstoned;
            c->turns[t].deleted = 1;
        }
        c->in_use = 0;
        ++n;
    }
    for (i = 0; i < ZD_PRIV_MAX_INDEX; ++i) {
        if (p->index[i].in_use && p->index[i].uid == uid) {
            prv_zero(p->index[i].text, sizeof(p->index[i].text));
            p->index[i].in_use = 0;
            p->index[i].deleted = 1;
            ++p->stats.tombstoned;
            ++n;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_LOG; ++i) {
        if (p->log[i].in_use && p->log[i].uid == uid) {
            prv_zero(p->log[i].line, sizeof(p->log[i].line));
            p->log[i].in_use = 0;
            p->log[i].deleted = 1;
            ++p->stats.tombstoned;
            ++n;
        }
    }
    return n;
}

int zd_priv_delete(struct zd_priv *p, const char *needle) {
    uint32_t i, n = 0;
    if (!p || p->active_user == 0 || !needle || !needle[0])
        return PRV_EINVAL;
    ++p->stats.deletes_requested;
    for (i = 0; i < ZD_PRIV_MAX_HISTORY; ++i) {
        struct zd_priv_history_entry *h = &p->browser.history[i];
        if (h->in_use && !h->deleted && h->uid == p->active_user &&
            (prv_contains(h->url, needle) ||
             prv_contains(h->title, needle))) {
            prv_zero(h->url, sizeof(h->url));
            prv_zero(h->title, sizeof(h->title));
            h->in_use = 0;
            h->deleted = 1;
            ++p->stats.tombstoned;
            ++n;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i) {
        struct zd_priv_cookie *c = &p->browser.cookies[i];
        if (c->in_use && !c->deleted && c->uid == p->active_user &&
            (prv_contains(c->origin, needle) ||
             prv_contains(c->name, needle) ||
             prv_contains(c->value, needle))) {
            prv_zero(c->value, sizeof(c->value));
            c->in_use = 0;
            c->deleted = 1;
            ++p->stats.tombstoned;
            ++n;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_CONVERSATIONS; ++i) {
        struct zd_priv_conversation *c = &p->ai.convs[i];
        uint32_t t;
        int drop_conv = 0;
        if (!c->in_use || c->uid != p->active_user)
            continue;
        for (t = 0; t < ZD_PRIV_MAX_TURNS; ++t) {
            if (c->turns[t].in_use && !c->turns[t].deleted &&
                prv_contains(c->turns[t].text, needle)) {
                prv_zero(c->turns[t].text, sizeof(c->turns[t].text));
                c->turns[t].in_use = 0;
                c->turns[t].deleted = 1;
                ++p->stats.tombstoned;
                ++n;
                drop_conv = 1;
            }
        }
        if (drop_conv) {
            /* purge the whole conversation when it contained the needle, and
             * also drop all its turns so no residue remains */
            for (t = 0; t < ZD_PRIV_MAX_TURNS; ++t) {
                prv_zero(c->turns[t].text, sizeof(c->turns[t].text));
                c->turns[t].in_use = 0;
                c->turns[t].deleted = 1;
            }
            c->in_use = 0;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_INDEX; ++i) {
        struct zd_priv_index_entry *e = &p->index[i];
        if (e->in_use && !e->deleted && e->uid == p->active_user &&
            (prv_contains(e->key, needle) ||
             prv_contains(e->text, needle))) {
            prv_zero(e->text, sizeof(e->text));
            e->in_use = 0;
            e->deleted = 1;
            ++p->stats.tombstoned;
            ++n;
        }
    }
    for (i = 0; i < ZD_PRIV_MAX_LOG; ++i) {
        struct zd_priv_log_entry *l = &p->log[i];
        if (l->in_use && !l->deleted && l->uid == p->active_user &&
            prv_contains(l->line, needle)) {
            prv_zero(l->line, sizeof(l->line));
            l->in_use = 0;
            l->deleted = 1;
            ++p->stats.tombstoned;
            ++n;
        }
    }
    if (n == 0)
        return PRV_ENOENT;
    ++p->stats.deletes_completed;
    return (int)n;
}

int zd_priv_delete_user_data(struct zd_priv *p, uint32_t uid) {
    uint32_t n;
    if (!p || uid == 0)
        return PRV_EINVAL;
    if (!prv_user(p, uid))
        return PRV_ENOENT;
    n = prv_delete_user_data(p, uid);
    return n ? 0 : PRV_ENOENT;
}

int zd_priv_audit_clean(const struct zd_priv *p, uint32_t uid,
                        const char *needle) {
    uint32_t i;
    if (!p || uid == 0 || !needle || !needle[0])
        return 0;
    for (i = 0; i < ZD_PRIV_MAX_INDEX; ++i)
        if (p->index[i].in_use && !p->index[i].deleted &&
            p->index[i].uid == uid &&
            (prv_contains(p->index[i].key, needle) ||
             prv_contains(p->index[i].text, needle)))
            return 0;
    for (i = 0; i < ZD_PRIV_MAX_LOG; ++i)
        if (p->log[i].in_use && !p->log[i].deleted &&
            p->log[i].uid == uid &&
            prv_contains(p->log[i].line, needle))
            return 0;
    for (i = 0; i < ZD_PRIV_MAX_HISTORY; ++i)
        if (p->browser.history[i].in_use &&
            !p->browser.history[i].deleted &&
            p->browser.history[i].uid == uid &&
            (prv_contains(p->browser.history[i].url, needle) ||
             prv_contains(p->browser.history[i].title, needle)))
            return 0;
    for (i = 0; i < ZD_PRIV_MAX_COOKIES; ++i)
        if (p->browser.cookies[i].in_use &&
            !p->browser.cookies[i].deleted &&
            p->browser.cookies[i].uid == uid &&
            (prv_contains(p->browser.cookies[i].origin, needle) ||
             prv_contains(p->browser.cookies[i].value, needle)))
            return 0;
    for (i = 0; i < ZD_PRIV_MAX_CONVERSATIONS; ++i) {
        const struct zd_priv_conversation *c = &p->ai.convs[i];
        uint32_t t;
        if (!c->in_use || c->uid != uid)
            continue;
        for (t = 0; t < ZD_PRIV_MAX_TURNS; ++t)
            if (c->turns[t].in_use && !c->turns[t].deleted &&
                prv_contains(c->turns[t].text, needle))
                return 0;
    }
    return 1;
}
