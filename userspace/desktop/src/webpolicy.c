#include <zeroos/desktop/webpolicy.h>

/* Origin and subresource policy.  See webpolicy.h. */

static char low(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static uint32_t slen(const char *s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    return n;
}

/* Case-insensitive equality of a bounded string and a literal. */
static int eq_ci(const char *a, uint32_t al, const char *lit) {
    uint32_t i;
    if (al != slen(lit)) return 0;
    for (i = 0; i < al; ++i)
        if (low(a[i]) != low(lit[i])) return 0;
    return 1;
}

/* Characters of a plain (non-IPv6) host name. */
static int host_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '.';
}

static uint16_t default_port(const char *scheme) {
    return zd_memcmp(scheme, "https", 6) == 0 ? 443 : 80;
}

/* Returns the scheme length (http or https) and sets *rest to what follows
 * "://", or 0 if the URL is not http(s). */
static uint32_t scheme_of(const char *url, const char **rest) {
    if (low(url[0]) == 'h' && low(url[1]) == 't' && low(url[2]) == 't' && low(url[3]) == 'p') {
        if (low(url[4]) == ':' && url[5] == '/' && url[6] == '/') {
            *rest = url + 7;
            return 4;
        }
        if (low(url[4]) == 's' && url[5] == ':' && url[6] == '/' && url[7] == '/') {
            *rest = url + 8;
            return 5;
        }
    }
    *rest = 0;
    return 0;
}

int wp_origin_parse(const char *url, struct wp_origin *out) {
    const char *p;
    uint32_t sl, hl = 0, i;
    uint32_t port = 0;
    int has_port = 0;
    if (!url || !out) return -ZD_EINVAL;
    sl = scheme_of(url, &p);
    if (sl == 0) return -ZD_EINVAL;
    zd_memset(out, 0, sizeof(*out));
    zd_memcpy(out->scheme, url, sl);
    for (i = 0; i < sl; ++i) out->scheme[i] = low(out->scheme[i]);

    /* authority: up to the first '/', '?' or '#' */
    {
        const char *a = p;
        uint32_t al = 0;
        while (a[al] && a[al] != '/' && a[al] != '?' && a[al] != '#') {
            if (a[al] == '@' || a[al] <= 0x20 || a[al] >= 0x7f) return -ZD_EINVAL;
            ++al;
        }
        if (al == 0) return -ZD_EINVAL;
        if (a[0] == '[') {
            /* IPv6 literal: keep the brackets in the stored host */
            uint32_t close = 1;
            while (close < al && a[close] != ']') ++close;
            if (close >= al) return -ZD_EINVAL;
            hl = close + 1;
            if (hl < al) {
                if (a[hl] != ':') return -ZD_EINVAL;
                has_port = 1;
            }
        } else {
            for (hl = 0; hl < al && a[hl] != ':'; ++hl)
                if (!host_char(a[hl])) return -ZD_EINVAL;
            if (hl < al) has_port = 1;
        }
        if (hl == 0 || hl > WP_HOST_MAX) return -ZD_EINVAL;
        for (i = 0; i < hl; ++i) out->host[i] = low(a[i]);
        out->host[hl] = 0;
        if (has_port) {
            uint32_t k, digits = 0;
            uint32_t start = hl + 1; /* hl indexes the ':' before the port */
            for (k = start; k < al; ++k) {
                if (a[k] < '0' || a[k] > '9') return -ZD_EINVAL;
                port = port * 10 + (uint32_t)(a[k] - '0');
                if (port > 65535) return -ZD_EINVAL;
                ++digits;
            }
            if (digits == 0 || port == 0) return -ZD_EINVAL;
            out->port = (uint16_t)port;
        } else {
            out->port = default_port(out->scheme);
        }
    }
    return 0;
}

int wp_same_origin(const struct wp_origin *a, const struct wp_origin *b) {
    return zd_str_equal(a->scheme, b->scheme) && zd_str_equal(a->host, b->host) &&
           a->port == b->port;
}

int wp_origin_serialize(const struct wp_origin *o, char *out, uint32_t cap) {
    char num[8];
    uint32_t n = 0, need;
    int k;
    uint16_t port = o->port;
    uint32_t sl = slen(o->scheme), hl = slen(o->host);
    /* digits of the port */
    k = 0;
    {
        uint16_t t = port;
        char rev[6];
        int r = 0;
        do { rev[r++] = (char)('0' + t % 10); t = (uint16_t)(t / 10); } while (t);
        while (r) num[k++] = rev[--r];
    }
    num[k] = 0;
    need = sl + 3 + hl + (port != default_port(o->scheme) ? (uint32_t)(k + 1) : 0) + 1;
    if (need > cap) return -ZD_EOVERFLOW;
    zd_memcpy(out + n, o->scheme, sl); n += sl;
    zd_memcpy(out + n, "://", 3); n += 3;
    zd_memcpy(out + n, o->host, hl); n += hl;
    if (port != default_port(o->scheme)) {
        out[n++] = ':';
        zd_memcpy(out + n, num, (uint32_t)k);
        n += (uint32_t)k;
    }
    out[n] = 0;
    return (int)n;
}

/* ---- CSP ---- */

/* Finds the first directive named `name` in the policy.  Sets *value and
 * *vlen to its source list (trimmed).  Returns 1 if found. */
static int csp_find(const char *policy, uint32_t plen, const char *name, const char **value,
                    uint32_t *vlen) {
    uint32_t i = 0;
    uint32_t nl = slen(name);
    while (i < plen) {
        uint32_t s, e, t, te;
        while (i < plen && (policy[i] == ' ' || policy[i] == '\t' || policy[i] == ';')) ++i;
        s = i;
        while (i < plen && policy[i] != ';') ++i;
        e = i;
        while (e > s && (policy[e - 1] == ' ' || policy[e - 1] == '\t')) --e;
        if (e == s) continue;
        for (t = s; t < e && policy[t] != ' ' && policy[t] != '\t'; ++t) {
        }
        te = t;
        if (eq_ci(policy + s, te - s, name) && nl == te - s) {
            while (t < e && (policy[t] == ' ' || policy[t] == '\t')) ++t;
            *value = policy + t;
            *vlen = e - t;
            return 1;
        }
    }
    return 0;
}

/* Source list for a directive, falling back to default-src.  Returns 0 when
 * neither is present (no restriction). */
static int csp_effective(const char *policy, uint32_t plen, const char *directive,
                         const char **value, uint32_t *vlen) {
    if (csp_find(policy, plen, directive, value, vlen)) return 1;
    return csp_find(policy, plen, "default-src", value, vlen);
}

/* Path of a URL after the authority ("/" when absent), query and fragment cut. */
static void path_of(const char *url, const char *after_scheme, uint32_t *pl, const char **pp) {
    const char *p = after_scheme;
    uint32_t i = 0;
    while (p[i] && p[i] != '/' && p[i] != '?' && p[i] != '#') ++i;
    if (p[i] != '/') {
        *pp = "/";
        *pl = 1;
    } else {
        uint32_t j = i;
        while (p[j] && p[j] != '?' && p[j] != '#') ++j;
        *pp = p + i;
        *pl = j - i;
    }
    (void)url;
}

/* Matches a host-source token against the resource.  Token forms accepted:
 *   [scheme://]host[:port][/path]     host may be *.example.com or *
 * Returns 1 on match. */
static int host_source_match(const char *tok, uint32_t tl, const struct wp_origin *res,
                             const char *res_path, uint32_t res_path_len) {
    uint32_t i = 0, sl = 0, hs, he, port_start = 0, path_start = 0;
    int has_scheme = 0, has_port = 0, has_path = 0;
    const char *tail;
    /* optional scheme */
    for (i = 0; i + 2 < tl; ++i) {
        if (tok[i] == ':' && tok[i + 1] == '/' && tok[i + 2] == '/') {
            has_scheme = 1;
            sl = i;
            break;
        }
        if (tok[i] == '/' ) break;
    }
    if (has_scheme) {
        if (!eq_ci(tok, sl, res->scheme)) return 0;
        hs = sl + 3;
    } else {
        hs = 0;
    }
    /* host runs to ':' or '/' */
    for (he = hs; he < tl && tok[he] != ':' && tok[he] != '/'; ++he) {
    }
    if (he == hs) return 0;
    if (he < tl && tok[he] == ':') {
        has_port = 1;
        port_start = he + 1;
        {
            uint32_t k = port_start;
            while (k < tl && tok[k] != '/') ++k;
            if (k == port_start) return 0;
        }
    }
    for (i = he; i < tl; ++i)
        if (tok[i] == '/') { has_path = 1; path_start = i; break; }
    (void)tail;

    /* host */
    {
        uint32_t hl = he - hs;
        if (hl == 1 && tok[hs] == '*') {
            /* any host */
        } else if (hl > 2 && tok[hs] == '*' && tok[hs + 1] == '.') {
            uint32_t suffix = hl - 1; /* ".example.com" */
            uint32_t rl = slen(res->host);
            if (rl <= suffix) return 0;
            {
                uint32_t k;
                for (k = 0; k < suffix; ++k)
                    if (low(res->host[rl - suffix + k]) != low(tok[hs + 1 + k])) return 0;
            }
        } else {
            if (hl != slen(res->host)) return 0;
            if (!eq_ci(tok + hs, hl, res->host)) return 0;
        }
    }
    /* port: absent means the scheme default */
    if (has_port) {
        uint32_t pe = has_path ? path_start : tl;
        uint32_t pl = pe - port_start;
        if (pl == 1 && tok[port_start] == '*') {
            /* any port */
        } else {
            uint32_t k, v = 0;
            for (k = port_start; k < pe; ++k) {
                if (tok[k] < '0' || tok[k] > '9') return 0;
                v = v * 10 + (uint32_t)(tok[k] - '0');
            }
            if (v != res->port) return 0;
        }
    } else {
        if (res->port != default_port(res->scheme)) return 0;
    }
    /* path: a trailing '/' is a prefix match; otherwise exact */
    if (has_path) {
        uint32_t pl = tl - path_start;
        if (pl > 0 && tok[tl - 1] == '/') {
            if (res_path_len < pl) return 0;
            if (zd_memcmp(res_path, tok + path_start, pl) != 0) return 0;
        } else {
            if (res_path_len != pl) return 0;
            if (zd_memcmp(res_path, tok + path_start, pl) != 0) return 0;
        }
    }
    return 1;
}

int wp_csp_allows_url(const char *policy, uint32_t policy_len, const char *directive,
                      const char *page_url, const char *resource_url) {
    const char *value = 0, *after_scheme = 0, *p;
    uint32_t vlen = 0, i = 0;
    struct wp_origin res, page;
    int page_ok;
    const char *rp = "/";
    uint32_t rpl = 1;
    if (!policy) return 1;
    if (!csp_effective(policy, policy_len, directive, &value, &vlen)) return 1;
    if (wp_origin_parse(resource_url, &res) != 0) return 0;
    page_ok = (wp_origin_parse(page_url, &page) == 0);
    scheme_of(resource_url, &after_scheme);
    path_of(resource_url, after_scheme, &rpl, &rp);
    p = value;
    /* empty list is 'none' */
    while (i < vlen) {
        uint32_t s, e;
        while (i < vlen && (p[i] == ' ' || p[i] == '\t')) ++i;
        s = i;
        while (i < vlen && p[i] != ' ' && p[i] != '\t') ++i;
        e = i;
        if (e == s) continue;
        {
            const char *tok = p + s;
            uint32_t tl = e - s;
            if (eq_ci(tok, tl, "'none'")) continue;
            if (eq_ci(tok, tl, "'self'")) {
                if (page_ok && wp_same_origin(&page, &res)) return 1;
                continue;
            }
            if (tl == 1 && tok[0] == '*') {
                return 1; /* any http(s) URL: scheme was checked by the caller */
            }
            if (tok[0] == '\'') continue; /* nonce, hash, unsafe-* keywords: no URL meaning */
            if (tl >= 2 && tok[tl - 1] == ':' && tok[0] != '*') {
                /* scheme-source such as "https:" */
                if (eq_ci(tok, tl - 1, res.scheme)) return 1;
                continue;
            }
            if (host_source_match(tok, tl, &res, rp, rpl)) return 1;
        }
    }
    return 0;
}

int wp_csp_allows_inline(const char *policy, uint32_t policy_len, const char *directive) {
    const char *value = 0;
    uint32_t vlen = 0, i = 0;
    if (!policy) return 1;
    if (!csp_effective(policy, policy_len, directive, &value, &vlen)) return 1;
    while (i < vlen) {
        uint32_t s, e;
        while (i < vlen && (value[i] == ' ' || value[i] == '\t')) ++i;
        s = i;
        while (i < vlen && value[i] != ' ' && value[i] != '\t') ++i;
        e = i;
        if (e > s && eq_ci(value + s, e - s, "'unsafe-inline'")) return 1;
    }
    return 0;
}

int wp_check_subresource(const char *page_url, const char *resource_url, const char *policy,
                         uint32_t policy_len, const char *directive) {
    struct wp_origin res, page;
    const char *rest = 0;
    if (!resource_url) return WP_BLOCK_SCHEME;
    if (scheme_of(resource_url, &rest) == 0) return WP_BLOCK_SCHEME;
    if (wp_origin_parse(resource_url, &res) != 0) return WP_BLOCK_SCHEME;
    if (page_url && wp_origin_parse(page_url, &page) == 0) {
        if (zd_str_equal(page.scheme, "https") && zd_str_equal(res.scheme, "http"))
            return WP_BLOCK_MIXED;
    }
    if (policy && !wp_csp_allows_url(policy, policy_len, directive, page_url, resource_url))
        return WP_BLOCK_CSP;
    return WP_ALLOW;
}

int wp_cors_allows(const char *acao, uint32_t acao_len, const char *page_url, int credentialed) {
    struct wp_origin page;
    char buf[WP_URL_MAX];
    int n;
    if (!acao || acao_len == 0) return 0;
    if (acao_len == 1 && acao[0] == '*') return !credentialed;
    if (wp_origin_parse(page_url, &page) != 0) return 0;
    n = wp_origin_serialize(&page, buf, sizeof(buf));
    if (n < 0) return 0;
    if ((uint32_t)n != acao_len) return 0;
    return zd_memcmp(buf, acao, acao_len) == 0;
}
