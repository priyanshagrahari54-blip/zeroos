/* ZBrowser security policy.  See webpolicy.h. */
#include <zeroos/desktop/webpolicy.h>
#include <zeroos/desktop/url.h>

static char p_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static uint32_t p_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

static void p_copy(char *d, uint32_t cap, const char *s) {
    uint32_t i = 0;
    if (!d || !cap)
        return;
    if (!s) {
        d[0] = 0;
        return;
    }
    while (s[i] && i + 1 < cap) {
        d[i] = s[i];
        ++i;
    }
    d[i] = 0;
}

static int p_equal_ci(const char *a, const char *b) {
    uint32_t i = 0;
    while (a[i] && b[i]) {
        if (p_lower(a[i]) != p_lower(b[i]))
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static int p_suffix(const char *host, const char *suffix) {
    uint32_t hl = p_len(host), sl = p_len(suffix);
    if (!sl || sl > hl)
        return 0;
    return p_equal_ci(host + hl - sl, suffix);
}

static int p_prefix(const char *path, const char *prefix) {
    uint32_t i = 0;
    if (!prefix || !prefix[0])
        return 1;
    while (prefix[i]) {
        if (p_lower(path[i]) != p_lower(prefix[i]))
            return 0;
        ++i;
    }
    return 1;
}

/* Split "scheme://host[:port]/path" without allocating. */
static void p_split(const char *url, char *host, uint32_t host_cap,
                    const char **path_out) {
    uint32_t i = 0, o = 0;
    *path_out = "";
    while (url[i] && url[i] != ':')
        ++i;
    if (url[i] == ':' && url[i + 1] == '/' && url[i + 2] == '/')
        i += 3;
    while (url[i] && url[i] != '/' && o + 1 < host_cap)
        host[o++] = url[i++];
    host[o] = 0;
    if (url[i] == '/')
        *path_out = url + i;
}

int zd_webpolicy_url_secure(const char *url) {
    uint32_t i = 0;
    if (!url)
        return 0;
    while (url[i] == ' ')
        ++i;
    if (p_lower(url[i]) != 'h' || p_lower(url[i + 1]) != 't' ||
        p_lower(url[i + 2]) != 't' || p_lower(url[i + 3]) != 'p')
        return 0;
    return p_lower(url[i + 4]) == 's';
}

void zd_webpolicy_init(struct zd_webpolicy *p) {
    if (!p)
        return;
    zd_memset(p, 0, sizeof(*p));
}

void zd_webpolicy_set_private(struct zd_webpolicy *p, uint8_t on) {
    if (!p)
        return;
    p->private_mode = on ? 1 : 0;
}

int zd_webpolicy_block(struct zd_webpolicy *p, const char *host_suffix,
                       const char *path_prefix) {
    uint32_t i;
    if (!p || !host_suffix || p_len(host_suffix) >= ZD_WEBPOLICY_RULE_LEN)
        return -ZD_EINVAL;
    if (!host_suffix[0] && (!path_prefix || !path_prefix[0]))
        return -ZD_EINVAL;
    if (path_prefix && p_len(path_prefix) >= ZD_WEBPOLICY_RULE_LEN)
        return -ZD_EINVAL;
    for (i = 0; i < ZD_WEBPOLICY_RULES; ++i) {
        struct zd_webpolicy_rule *r = &p->rules[i];
        if (!r->used) {
            r->used = 1;
            p_copy(r->host_suffix, ZD_WEBPOLICY_RULE_LEN, host_suffix);
            p_copy(r->path_prefix, ZD_WEBPOLICY_RULE_LEN,
                   path_prefix ? path_prefix : "");
            return 0;
        }
    }
    return -ZD_ENOSPC;
}

void zd_webpolicy_load_defaults(struct zd_webpolicy *p) {
    /* Common tracker / ad networks (representative EasyList core). */
    static const char *hosts[] = {
        "doubleclick.net", "googlesyndication.com", "google-analytics.com",
        "googleadservices.com", "adservice.google.com", "adnxs.com",
        "scorecardresearch.com", "criteo.com", "taboola.com",
        "outbrain.com", "hotjar.com", "connect.facebook.net",
        "adsrvr.org", "moatads.com", "zedo.com", "advertising.com",
        "amazon-adsystem.com", "popads.net", "propellerads.com",
        "mgid.com"
    };
    uint32_t i;
    if (!p)
        return;
    for (i = 0; i < ZD_ARRAY_COUNT(hosts); ++i)
        zd_webpolicy_block(p, hosts[i], "");
    /* path-level trackers on first-party hosts */
    zd_webpolicy_block(p, "", "/pagead/");
    zd_webpolicy_block(p, "", "/ads/");
    zd_webpolicy_block(p, "", "/analytics.js");
    zd_webpolicy_block(p, "", "/gtag/js");
    zd_webpolicy_block(p, "", "/facebook/plugins/");
}

int zd_webpolicy_blocked(const struct zd_webpolicy *p, const char *url) {
    char host[ZD_WEBPOLICY_ORIGIN];
    const char *path = "";
    uint32_t i;

    if (!p || !url || !url[0])
        return 0;
    p_split(url, host, sizeof(host), &path);
    if (!host[0])
        return 0;
    for (i = 0; i < ZD_WEBPOLICY_RULES; ++i) {
        const struct zd_webpolicy_rule *r = &p->rules[i];
        if (!r->used)
            continue;
        if (r->host_suffix[0]) {
            if (p_suffix(host, r->host_suffix) &&
                p_prefix(path, r->path_prefix))
                return 1;
        } else if (p_prefix(path, r->path_prefix)) {
            return 1;
        }
    }
    return 0;
}

static struct zd_webpolicy_origin *o_find(struct zd_webpolicy *p,
                                          const char *origin) {
    uint32_t i;
    for (i = 0; i < ZD_WEBPOLICY_ORIGINS; ++i) {
        struct zd_webpolicy_origin *o = &p->origins[i];
        if (o->used && p_equal_ci(o->origin, origin))
            return o;
    }
    return 0;
}

int zd_webpolicy_state(const struct zd_webpolicy *p, const char *origin,
                       int perm) {
    const struct zd_webpolicy_origin *o;
    if (!p || !origin || perm < 0 || perm >= ZD_WP_COUNT)
        return ZD_WP_ASK;
    o = o_find((struct zd_webpolicy *)p, origin);
    if (!o)
        return ZD_WP_ASK;
    return o->state[perm];
}

int zd_webpolicy_grant(struct zd_webpolicy *p, const char *origin,
                       int perm, int state) {
    struct zd_webpolicy_origin *o;
    uint32_t i;

    if (!p || !origin || !origin[0] || perm < 0 || perm >= ZD_WP_COUNT)
        return -ZD_EINVAL;
    if (state != ZD_WP_ASK && state != ZD_WP_ALLOW && state != ZD_WP_DENY)
        return -ZD_EINVAL;
    if (p->private_mode)
        return -ZD_EPERM; /* private browsing stores no grants */
    o = o_find(p, origin);
    if (!o) {
        for (i = 0; i < ZD_WEBPOLICY_ORIGINS; ++i) {
            if (!p->origins[i].used) {
                o = &p->origins[i];
                zd_memset(o, 0, sizeof(*o));
                p_copy(o->origin, ZD_WEBPOLICY_ORIGIN, origin);
                o->used = 1;
                break;
            }
        }
        if (!o)
            return -ZD_ENOSPC;
    }
    o->state[perm] = (uint8_t)state;
    if (state == ZD_WP_ALLOW)
        p->stats.grants++;
    else if (state == ZD_WP_DENY)
        p->stats.denies++;
    return 0;
}

int zd_webpolicy_check_fetch(struct zd_webpolicy *p, const char *origin,
                             const char *url, int perm, int page_secure) {
    if (!p || !url || !url[0])
        return -ZD_EINVAL;

    /* mixed content: https page may not load http subresources */
    if (page_secure && !zd_webpolicy_url_secure(url) && !p->allow_mixed) {
        p->stats.mixed_blocked++;
        p->stats.blocked++;
        return -ZD_EPERM;
    }
    /* content blocklist */
    if (zd_webpolicy_blocked(p, url)) {
        p->stats.rules_hit++;
        p->stats.blocked++;
        return -ZD_EPERM;
    }
    /* per-origin permission: ASK fails closed */
    if (perm >= 0 && perm < ZD_WP_COUNT && origin) {
        int st = zd_webpolicy_state(p, origin, perm);
        if (st == ZD_WP_DENY || st == ZD_WP_ASK) {
            if (st == ZD_WP_ASK && perm != ZD_WP_POPUPS &&
                perm != ZD_WP_GEO && perm != ZD_WP_NOTIFICATIONS) {
                /* benign content (cookies/images/media): default allow */
                p->stats.allowed++;
                return 0;
            }
            p->stats.blocked++;
            return -ZD_EPERM;
        }
    }
    p->stats.allowed++;
    return 0;
}
