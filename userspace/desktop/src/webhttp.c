/* ZBrowser HTTP/1.1 fetch engine.  See webhttp.h. */
#include <zeroos/desktop/webhttp.h>
#include <zeroos/desktop/webcookie.h>
#include <zeroos/desktop/webpolicy.h>
#include <zeroos/desktop/zdoh.h>
#include <zeroos/desktop/url.h>

/* ---- small helpers (freestanding: no libc) ---- */

static uint32_t h_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

static void h_copy(char *d, uint32_t cap, const char *s) {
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

static void h_copy_n(char *d, uint32_t cap, const char *s, uint32_t n) {
    uint32_t i = 0;
    if (!d || !cap)
        return;
    while (i < n && i + 1 < cap) {
        d[i] = s[i];
        ++i;
    }
    d[i] = 0;
}

static char h_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int h_equal_ci_n(const char *a, const char *b, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; ++i) {
        if (!a[i] || h_lower(a[i]) != h_lower(b[i]))
            return 0;
    }
    return 1;
}

static int h_starts_ci(const char *s, const char *prefix) {
    uint32_t i = 0;
    while (prefix[i]) {
        if (h_lower(s[i]) != h_lower(prefix[i]))
            return 0;
        ++i;
    }
    return 1;
}

static int h_is_space(char c) {
    return c == ' ' || c == '\t';
}

static uint32_t h_trim(const char *s, uint32_t n, uint32_t *start_out) {
    uint32_t a = 0, b = n;
    while (a < b && h_is_space(s[a]))
        ++a;
    while (b > a && h_is_space(s[b - 1]))
        --b;
    *start_out = a;
    return b - a;
}

static int h_parse_u64(const char *s, uint32_t n, uint64_t *out) {
    uint64_t v = 0;
    uint32_t i;
    if (!n)
        return -ZD_EINVAL;
    for (i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9')
            return -ZD_EINVAL;
        if (v > (UINT64_MAX - (uint64_t)(s[i] - '0')) / 10u)
            return -ZD_EOVERFLOW;
        v = v * 10u + (uint64_t)(s[i] - '0');
    }
    *out = v;
    return 0;
}

static int h_parse_hex(const char *s, uint32_t n, uint64_t *out) {
    uint64_t v = 0;
    uint32_t i;
    if (!n || n > 16)
        return -ZD_EINVAL;
    for (i = 0; i < n; ++i) {
        char c = s[i];
        uint64_t d;
        if (c >= '0' && c <= '9')
            d = (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            d = (uint64_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            d = (uint64_t)(c - 'A' + 10);
        else
            return -ZD_EINVAL;
        v = (v << 4) | d;
    }
    *out = v;
    return 0;
}

static int h_is_status_no_body(const struct zd_webhttp *h) {
    return h->method == ZD_WEBHTTP_M_HEAD || h->status == 204 ||
           h->status == 304 || (h->status >= 100 && h->status < 200);
}

static int h_is_redirect(uint32_t status) {
    return status == 301 || status == 302 || status == 303 ||
           status == 307 || status == 308;
}

/* ---- URL assembly ---- */

static void h_make_origin(char *out, uint32_t cap, const char *host,
                          uint16_t port) {
    uint32_t i = 0, j = 0;
    if (!out || !cap)
        return;
    while (host[j] && i + 1 < cap)
        out[i++] = host[j++];
    if (port) {
        char digits[6];
        uint32_t n = 0, p = port;
        while (p && n < 6) {
            digits[n++] = (char)('0' + (p % 10u));
            p /= 10u;
        }
        if (i + 1 < cap)
            out[i++] = ':';
        while (n && i + 1 < cap)
            out[i++] = digits[--n];
    }
    out[i] = 0;
}

/* ---- DNS cache ---- */

static struct zd_webhttp_dns_slot *dns_find(struct zd_webhttp *h,
                                           const char *host) {
    uint32_t i;
    for (i = 0; i < ZD_WEBHTTP_DNS_SLOTS; ++i) {
        struct zd_webhttp_dns_slot *d = &h->dns[i];
        uint32_t j = 0;
        if (!d->used)
            continue;
        while (host[j] && d->host[j] &&
               h_lower(host[j]) == h_lower(d->host[j]))
            ++j;
        if (!host[j] && !d->host[j])
            return d;
    }
    return 0;
}

static struct zd_webhttp_dns_slot *dns_evict(struct zd_webhttp *h) {
    uint32_t i;
    struct zd_webhttp_dns_slot *oldest = &h->dns[0];
    for (i = 0; i < ZD_WEBHTTP_DNS_SLOTS; ++i) {
        if (!h->dns[i].used)
            return &h->dns[i];
        if (h->dns[i].expires_ms < oldest->expires_ms)
            oldest = &h->dns[i];
    }
    return oldest;
}

int zd_webhttp_dns_lookup(struct zd_webhttp *h, const char *host,
                          uint32_t *addr_out, uint64_t now_ms) {
    struct zd_webhttp_dns_slot *d;

    if (!h || !host || !host[0] || !addr_out)
        return -ZD_EINVAL;
    d = dns_find(h, host);
    if (d && d->expires_ms > now_ms) {
        if (d->negative) {
            h->stats.dns_negative++;
            return -ZD_ENOENT;
        }
        h->stats.dns_hits++;
        *addr_out = d->addr;
        return 0;
    }
    h->stats.dns_misses++;
    if (!h->resolve)
        return -ZD_ENODEV;
    {
        uint32_t addr = 0;
        int r = h->resolve(h->io_ctx, host, &addr);
        d = dns_evict(h);
        d->used = 1;
        h_copy(d->host, ZD_WEBHTTP_HOST_MAX, host);
        if (r < 0) {
            d->negative = 1;
            d->addr = 0;
            d->expires_ms = now_ms + h->dns_neg_ttl_ms;
            return -ZD_ENOENT;
        }
        d->negative = 0;
        d->addr = addr;
        d->expires_ms = now_ms + h->dns_ttl_ms;
        *addr_out = addr;
    }
    return 0;
}

void zd_webhttp_dns_flush(struct zd_webhttp *h) {
    uint32_t i;
    if (!h)
        return;
    for (i = 0; i < ZD_WEBHTTP_DNS_SLOTS; ++i)
        h->dns[i].used = 0;
}

/* ---- connection pool ---- */

static struct zd_webhttp_conn_slot *conn_find(struct zd_webhttp *h,
                                             const char *origin) {
    uint32_t i;
    for (i = 0; i < ZD_WEBHTTP_CONN_SLOTS; ++i) {
        struct zd_webhttp_conn_slot *c = &h->conns[i];
        uint32_t j = 0;
        if (c->id < 0 || c->busy)
            continue;
        while (origin[j] && c->origin[j] &&
               h_lower(origin[j]) == h_lower(c->origin[j]))
            ++j;
        if (!origin[j] && !c->origin[j])
            return c;
    }
    return 0;
}

static struct zd_webhttp_conn_slot *conn_alloc(struct zd_webhttp *h) {
    uint32_t i;
    struct zd_webhttp_conn_slot *oldest = 0;
    for (i = 0; i < ZD_WEBHTTP_CONN_SLOTS; ++i) {
        struct zd_webhttp_conn_slot *c = &h->conns[i];
        if (c->id < 0)
            return c;
        if (!c->busy && (!oldest || c->last_used_ms < oldest->last_used_ms))
            oldest = c;
    }
    if (oldest) { /* evict coldest idle keep-alive connection */
        if (h->close)
            h->close(h->io_ctx, oldest->id);
        h->stats.conn_closes++;
        oldest->id = -1;
        oldest->origin[0] = 0;
        return oldest;
    }
    return 0; /* all busy */
}

static void conn_release(struct zd_webhttp *h,
                         struct zd_webhttp_conn_slot *c, uint64_t now_ms,
                         int keep_alive) {
    if (!c)
        return;
    c->busy = 0;
    c->last_used_ms = now_ms;
    if (!keep_alive) {
        if (h->close)
            h->close(h->io_ctx, c->id);
        h->stats.conn_closes++;
        c->id = -1;
        c->origin[0] = 0;
    }
}

/* Return the active connection to the pool.  Keep-alive is honoured
 * only when the response framing was fully consumed, so a pooled
 * connection never carries unread bytes into the next exchange. */
static void h_release_conn(struct zd_webhttp *h, uint64_t now_ms) {
    uint32_t i;
    int framed;

    if (h->conn < 0)
        return;
    framed = h_is_status_no_body(h) ? 1
           : h->chunked ? (h->chunk_eof ? 1 : 0)
           : (h->content_length == 0 ? 1 : 0);
    for (i = 0; i < ZD_WEBHTTP_CONN_SLOTS; ++i) {
        if (h->conns[i].id == h->conn) {
            conn_release(h, &h->conns[i], now_ms,
                         h->keep_alive && framed);
            break;
        }
    }
    h->conn = -1;
}

/* ---- request building ---- */

static int req_append(char *buf, uint32_t cap, uint32_t *len,
                      const char *text) {
    uint32_t i = 0;
    while (text[i]) {
        if (*len + 1 >= cap)
            return -ZD_ENOSPC;
        buf[(*len)++] = text[i++];
    }
    return 0;
}

static int req_append_num(char *buf, uint32_t cap, uint32_t *len,
                          uint32_t value) {
    char digits[10];
    uint32_t n = 0, v = value;
    if (!v)
        digits[n++] = '0';
    while (v && n < 10) {
        digits[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n) {
        if (*len + 1 >= cap)
            return -ZD_ENOSPC;
        buf[(*len)++] = digits[--n];
    }
    return 0;
}

static int h_build_request(struct zd_webhttp *h) {
    uint32_t len = 0;
    int r;

    r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len,
                   h->method == ZD_WEBHTTP_M_HEAD ? "HEAD " : "GET ");
    if (r < 0)
        return r;
    r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len,
                   h->path[0] ? h->path : "/");
    if (r < 0)
        return r;
    r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, " HTTP/1.1\r\nHost: ");
    if (r < 0)
        return r;
    r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, h->host);
    if (r < 0)
        return r;
    if (h->port && h->port != 80 && h->port != 443) {
        r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, ":");
        if (r < 0)
            return r;
        r = req_append_num(h->request, ZD_WEBHTTP_REQ_MAX, &len, h->port);
        if (r < 0)
            return r;
    }
    r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len,
                   "\r\nUser-Agent: ZBrowser/1.0 (ZEROOS; G560)"
                   "\r\nAccept: ");
    if (r < 0)
        return r;
    r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len,
                   h->accept_hdr ? h->accept_hdr
                                 : "text/html,application/xhtml+xml,*/*;q=0.8");
    if (r < 0)
        return r;
    r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len,
                   "\r\nAccept-Encoding: identity"
                   "\r\nConnection: keep-alive\r\n");
    if (r < 0)
        return r;
    if (h->cookie_jar) {
        char cbuf[256];
        uint32_t cl = zd_cookiejar_header(h->cookie_jar, h->host, h->path,
                                          h->https, h->cookie_now_ms, cbuf,
                                          sizeof(cbuf));
        if (cl > 0) {
            r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, "Cookie: ");
            if (r < 0)
                return r;
            r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, cbuf);
            if (r < 0)
                return r;
            r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, "\r\n");
            if (r < 0)
                return r;
        }
    }
    h->request_len = len;
    return 0;
}

static int h_build_validators(struct zd_webhttp *h, const char *if_none_match,
                              const char *if_modified_since,
                              const char *cookie) {
    uint32_t len = h->request_len;
    int r;

    if (if_none_match && if_none_match[0]) {
        r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len,
                       "If-None-Match: ");
        if (r < 0)
            return r;
        r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, if_none_match);
        if (r < 0)
            return r;
        r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, "\r\n");
        if (r < 0)
            return r;
    }
    if (if_modified_since && if_modified_since[0]) {
        r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len,
                       "If-Modified-Since: ");
        if (r < 0)
            return r;
        r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, if_modified_since);
        if (r < 0)
            return r;
        r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, "\r\n");
        if (r < 0)
            return r;
    }
    if (cookie && cookie[0]) {
        r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, "Cookie: ");
        if (r < 0)
            return r;
        r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, cookie);
        if (r < 0)
            return r;
        r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, "\r\n");
        if (r < 0)
            return r;
    }
    r = req_append(h->request, ZD_WEBHTTP_REQ_MAX, &len, "\r\n");
    if (r < 0)
        return r;
    h->request_len = len;
    return 0;
}

/* ---- response parsing ---- */

/* Find the end of the head ("\r\n\r\n" or "\n\n"); returns the offset
 * of the first body byte, or -1 while the head is incomplete. */
static int h_find_head_end(const char *buf, uint32_t len) {
    uint32_t i;
    for (i = 0; i + 1 < len; ++i) {
        if (buf[i] == '\n') {
            if (buf[i + 1] == '\n')
                return (int)(i + 2);
            if (i + 2 < len && buf[i + 1] == '\r' && buf[i + 2] == '\n')
                return (int)(i + 3);
        }
    }
    return -1;
}

static int h_add_header(struct zd_webhttp *h, const char *line,
                        uint32_t name_len, uint32_t val_off,
                        uint32_t val_len) {
    struct zd_webhttp_header *hd;

    if (name_len == 0 || name_len >= ZD_WEBHTTP_HNAME_MAX)
        return -ZD_EINVAL;
    if (h->header_count >= ZD_WEBHTTP_HEADERS)
        return -ZD_ENOSPC;
    hd = &h->headers[h->header_count];
    h_copy_n(hd->name, ZD_WEBHTTP_HNAME_MAX, line, name_len);
    {
        uint32_t start = 0;
        val_len = h_trim(line + val_off, val_len, &start);
        h_copy_n(hd->value, ZD_WEBHTTP_HVAL_MAX, line + val_off + start,
                 val_len);
    }
    hd->used = 1;
    h->header_count++;
    return 0;
}

static int h_parse_head(struct zd_webhttp *h, uint32_t head_end) {
    uint32_t i = 0, line_start;

    /* status line: HTTP/1.x NNN reason */
    if (head_end < 12 || !h_equal_ci_n(h->head, "HTTP/1.", 7))
        return -ZD_EINVAL;
    i = 8; /* past "HTTP/1.x" */
    if (i >= head_end || !h_is_space(h->head[i]))
        return -ZD_EINVAL;
    while (i < head_end && h_is_space(h->head[i]))
        ++i;
    {
        uint32_t start = i;
        uint64_t code = 0;
        while (i < head_end && h->head[i] >= '0' && h->head[i] <= '9')
            ++i;
        if (h_parse_u64(h->head + start, i - start, &code) < 0 ||
            code < 100 || code > 599)
            return -ZD_EINVAL;
        h->status = (uint32_t)code;
    }
    /* advance to the end of the status line */
    while (i < head_end && h->head[i] != '\n')
        ++i;
    line_start = i + 1;

    while (line_start < head_end) {
        uint32_t line_end = line_start;
        uint32_t n, colon, name_len;

        while (line_end < head_end && h->head[line_end] != '\n')
            ++line_end;
        n = line_end - line_start;
        if (n && h->head[line_start + n - 1] == '\r')
            --n;
        if (n == 0)
            break; /* end of headers */
        colon = 0;
        while (colon < n && h->head[line_start + colon] != ':')
            ++colon;
        if (colon == 0 || colon >= n)
            return -ZD_EINVAL; /* obs-fold / garbage: refuse */
        name_len = colon;
        if (h_add_header(h, h->head + line_start, name_len, colon + 1,
                         n - colon - 1) < 0)
            return -ZD_EINVAL;
        line_start = line_end + 1;
    }
    return 0;
}

static int h_header_is(const struct zd_webhttp *h, const char *name,
                       const char *value) {
    const char *v = zd_webhttp_header(h, name);
    return v && h_starts_ci(v, value);
}

const char *zd_webhttp_header(const struct zd_webhttp *h, const char *name) {
    uint32_t i, n;
    if (!h || !name)
        return 0;
    n = h_len(name);
    for (i = 0; i < ZD_WEBHTTP_HEADERS; ++i) {
        if (h->headers[i].used && h_equal_ci_n(h->headers[i].name, name, n) &&
            !h->headers[i].name[n])
            return h->headers[i].value;
    }
    return 0;
}

const char *zd_webhttp_location(const struct zd_webhttp *h) {
    return h ? h->location : 0;
}

/* ---- redirect policy ---- */

static int h_scheme_secure(const char *url) {
    return h_starts_ci(url, "https://");
}

int zd_webhttp_redirect_allowed(const char *from, const char *to,
                                uint32_t hops, uint8_t allow_downgrade) {
    if (!from || !to || !to[0])
        return -ZD_EINVAL;
    if (hops >= ZD_WEBHTTP_MAX_REDIRECTS)
        return -ZD_ENOSPC;
    if (!h_scheme_secure(to) && h_scheme_secure(from) && !allow_downgrade)
        return -ZD_EPERM;
    return 0;
}

int zd_webhttp_resolve_relative(const char *base, const char *rel,
                                char *out, uint32_t out_cap) {
    uint32_t i = 0, j = 0;

    if (!base || !rel || !out || !out_cap)
        return -ZD_EINVAL;
    if (h_starts_ci(rel, "http://") || h_starts_ci(rel, "https://")) {
        h_copy(out, out_cap, rel);
        return out[0] ? 0 : -ZD_ENOSPC;
    }
    if (rel[0] == '/' && rel[1] == '/') {
        /* scheme-relative: reuse the base scheme, then rel's authority */
        out[i++] = 'h';
        out[i++] = 't';
        out[i++] = 't';
        out[i++] = 'p';
        if (h_scheme_secure(base))
            out[i++] = 's';
        out[i++] = ':';
        out[i++] = '/';
        out[i++] = '/';
        j = 2;
        while (rel[j] && i + 1 < out_cap)
            out[i++] = rel[j++];
        out[i] = 0;
        return 0;
    }
    /* copy scheme://host[:port]/path */
    {
        uint32_t slashes = 0;
        while (base[i] && i + 1 < out_cap) {
            out[i] = base[i];
            if (base[i] == '/') {
                ++slashes;
                if (slashes == 2) {
                    ++i;
                    break;
                }
            }
            ++i;
        }
        if (slashes != 2)
            return -ZD_EINVAL;
        while (base[i] && i + 1 < out_cap) {
            out[i] = base[i];
            ++i;
        }
        if (i + 1 >= out_cap)
            return -ZD_ENOSPC;
    }
    {
        /* locate the start of the path (first '/' after the authority) */
        uint32_t slashes = 0, a = 0, path;
        while (out[a] && slashes < 2) {
            if (out[a] == '/')
                ++slashes;
            ++a;
        }
        path = a;
        while (out[path] && out[path] != '/')
            ++path;
        if (rel[0] == '/') {
            i = path; /* replace the whole path */
            j = 0;
        } else {
            if (rel[0] == '.' && rel[1] == '/')
                j = 2;
            else
                j = 0;
            /* path-relative: strip the last base segment */
            i = path;
            while (out[i])
                ++i;
            while (i > path && out[i - 1] != '/')
                --i;
            if (i == path && (i == 0 || out[i - 1] != '/'))
                out[i++] = '/';
        }
        while (rel[j] && i + 1 < out_cap)
            out[i++] = rel[j++];
    }
    out[i] = 0;
    return 0;
}

/* ---- lifecycle ---- */

void zd_webhttp_set_connect_ex(struct zd_webhttp *h,
                               zd_webhttp_connect_ex_fn connect_ex) {
    if (h)
        h->connect_ex = connect_ex;
}

void zd_webhttp_set_cookie_jar(struct zd_webhttp *h,
                               struct zd_cookiejar *jar) {
    if (h)
        h->cookie_jar = jar;
}

void zd_webhttp_init(struct zd_webhttp *h, zd_webhttp_connect_fn connect,
                     zd_webhttp_read_fn read, zd_webhttp_write_fn write,
                     zd_webhttp_close_fn close,
                     zd_webhttp_resolve_fn resolve, void *io_ctx) {
    uint32_t i;

    if (!h)
        return;
    zd_memset(h, 0, sizeof(*h));
    h->connect = connect;
    h->read = read;
    h->write = write;
    h->close = close;
    h->resolve = resolve;
    h->io_ctx = io_ctx;
    h->conn = -1;
    h->content_length = UINT64_MAX;
    h->dns_ttl_ms = ZD_WEBHTTP_DNS_TTL_MS;
    h->dns_neg_ttl_ms = ZD_WEBHTTP_DNS_NEG_TTL_MS;
    for (i = 0; i < ZD_WEBHTTP_CONN_SLOTS; ++i)
        h->conns[i].id = -1;
    h->state = ZD_WEBHTTP_IDLE;
}

void zd_webhttp_cancel(struct zd_webhttp *h) {
    uint32_t i;
    if (!h)
        return;
    if (h->conn >= 0) {
        if (h->close)
            h->close(h->io_ctx, h->conn);
        h->stats.conn_closes++;
        for (i = 0; i < ZD_WEBHTTP_CONN_SLOTS; ++i) {
            if (h->conns[i].id == h->conn) {
                h->conns[i].id = -1;
                h->conns[i].busy = 0;
                h->conns[i].origin[0] = 0;
            }
        }
        h->conn = -1;
    }
    h->state = ZD_WEBHTTP_IDLE;
}

int zd_webhttp_begin(struct zd_webhttp *h,
                     const struct zd_webhttp_request *req, uint64_t now_ms) {
    struct zd_url parsed;
    struct zd_webhttp_conn_slot *slot;
    char origin[ZD_WEBHTTP_ORIGIN_MAX];
    uint32_t addr = 0;
    int r;

    if (!h || !req || !req->url)
        return -ZD_EINVAL;
    h->cookie_now_ms = now_ms;
    if (h->state != ZD_WEBHTTP_IDLE && h->state != ZD_WEBHTTP_DONE &&
        h->state != ZD_WEBHTTP_FAILED)
        return -ZD_EBUSY;
    /* latch transport selection: request flags OR policy gating */
    {
        int is_https = req->url[0] == 'h' && req->url[1] == 't' &&
                       req->url[2] == 't' && req->url[3] == 'p' &&
                       req->url[4] == 's' && req->url[5] == ':' &&
                       req->url[6] == '/' && req->url[7] == '/';
        h->prefer_h3 = req->prefer_h3;
        h->use_doh = req->use_doh;
        h->accept_hdr = req->accept;
        if (h->policy) {
            if (is_https && h->policy->use_http3 &&
                (zd_webhttp_caps() & ZD_WEBHTTP_CAP_H3))
                h->prefer_h3 = 1;
            if (h->policy->doh_endpoint[0] != 0)
                h->use_doh = 1;
        }
    }
    if (req->hops >= ZD_WEBHTTP_MAX_REDIRECTS)
        return -ZD_ENOSPC;

    r = zd_url_parse(req->url, &parsed);
    if (r < 0 || parsed.scheme == ZD_URL_SCHEME_ABOUT) {
        h->stats.blocked++;
        return -ZD_EINVAL;
    }

    /* reset the exchange */
    h->state = ZD_WEBHTTP_CONNECTING;
    h->method = req->method == ZD_WEBHTTP_M_HEAD ? ZD_WEBHTTP_M_HEAD
                                               : ZD_WEBHTTP_M_GET;
    h_copy(h->url, ZD_WEBHTTP_URL_MAX, req->url);
    h_copy(h->host, ZD_WEBHTTP_HOST_MAX, parsed.host);
    h->port = parsed.port ? parsed.port
                          : (parsed.scheme == ZD_URL_SCHEME_HTTPS ? 443u
                                                                  : 80u);
    h->https = parsed.scheme == ZD_URL_SCHEME_HTTPS ? 1 : 0;
    h_copy(h->path, ZD_WEBHTTP_URL_MAX, parsed.path[0] ? parsed.path : "/");
    h->request_len = h->request_sent = 0;
    h->head_len = 0;
    h->status = 0;
    h->header_count = 0;
    zd_memset(h->headers, 0, sizeof(h->headers));
    h->sink = req->sink;
    h->sink_cap = req->sink_cap;
    h->sink_len = 0;
    h->content_length = UINT64_MAX;
    h->body_seen = 0;
    h->chunked = 0;
    h->chunk_crlf = 0;
    h->chunk_eof = 0;
    h->keep_alive = 1;
    h->truncated = 0;
    h->hops = req->hops;
    h->allow_downgrade = req->allow_downgrade;
    h->location[0] = 0;
    h->timing.start_ms = now_ms;
    h->timing.connected_ms = 0;
    h->timing.first_byte_ms = 0;
    h->timing.done_ms = 0;
    h->stats.requests++;

    r = h_build_request(h);
    if (r < 0) {
        h->state = ZD_WEBHTTP_FAILED;
        return r;
    }
    r = h_build_validators(h, req->if_none_match, req->if_modified_since,
                           req->cookie);
    if (r < 0) {
        h->state = ZD_WEBHTTP_FAILED;
        return r;
    }

    /* DNS (cache first) */
    r = zd_webhttp_dns_lookup(h, h->host, &addr, now_ms);
    if (r < 0) {
        h->state = ZD_WEBHTTP_FAILED;
        return -ZD_ENOENT;
    }
    (void)addr;

    /* keep-alive reuse */
    h_make_origin(origin, sizeof(origin), h->host, h->port);
    slot = conn_find(h, origin);
    if (slot) {
        slot->busy = 1;
        h->conn = slot->id;
        h->conn_reused = 1;
        h->stats.conn_reuses++;
    } else {
        slot = conn_alloc(h);
        if (!slot || (!h->connect && !h->connect_ex)) {
            h->state = ZD_WEBHTTP_FAILED;
            return -ZD_ENOSPC;
        }
        if (h->connect_ex)
            h->conn = h->connect_ex(h->io_ctx, h->host, h->port, h->https);
        else
            h->conn = h->connect(h->io_ctx, h->host, h->port);
        if (h->conn < 0) {
            h->conn = -1;
            h->state = ZD_WEBHTTP_FAILED;
            return -ZD_EBUSY;
        }
        slot->id = h->conn;
        slot->port = h->port;
        slot->busy = 1;
        slot->last_used_ms = now_ms;
        h_copy(slot->origin, ZD_WEBHTTP_ORIGIN_MAX, origin);
        h->stats.connects++;
    }
    return 0;
}

/* Decide body mode once the head is parsed.  Returns 1 = exchange over
 * (no body), 2 = redirect (location captured), 0 = body follows. */
/* Store every Set-Cookie of the response in the jar (all headers, not
 * just the first match).  Query strings are stripped from the request
 * path first — they never form part of the default cookie path. */
static void h_store_cookies(struct zd_webhttp *h) {
    uint32_t i, qpos = 0;
    char req_path[ZD_WEBHTTP_URL_MAX];
    if (!h->cookie_jar)
        return;
    while (h->path[qpos] && h->path[qpos] != '?')
        ++qpos;
    if (qpos >= sizeof(req_path))
        qpos = sizeof(req_path) - 1;
    zd_memcpy(req_path, h->path, qpos);
    req_path[qpos] = 0;
    for (i = 0; i < ZD_WEBHTTP_HEADERS; ++i) {
        if (h->headers[i].used && h_equal_ci_n(h->headers[i].name,
                                                "set-cookie", 10) &&
            h_len(h->headers[i].name) == 10)
            (void)zd_cookiejar_set(h->cookie_jar, h->host, req_path,
                                   h->headers[i].value, h->cookie_now_ms);
    }
}

static int h_after_head(struct zd_webhttp *h) {
    const char *v;

    h_store_cookies(h);

    v = zd_webhttp_header(h, "content-length");
    if (v) {
        uint64_t n = 0;
        uint32_t start = 0, len = h_trim(v, h_len(v), &start);
        if (h_parse_u64(v + start, len, &n) < 0) {
            h->stats.protocol_errors++;
            return -ZD_EINVAL;
        }
        h->content_length = n;
    }
    if (h_header_is(h, "transfer-encoding", "chunked")) {
        h->chunked = 1;
        h->content_length = UINT64_MAX;
    }
    /* HTTP/1.0 responses default to connection close (RFC 7230 6.3);
     * only an explicit keep-alive header overrides that. */
    if (h->head_len >= 8 && h->head[5] == '1' && h->head[6] == '.' &&
        h->head[7] == '0')
        h->keep_alive = 0;
    v = zd_webhttp_header(h, "connection");
    if (v && h_starts_ci(v, "close"))
        h->keep_alive = 0;
    else if (v && h_starts_ci(v, "keep-alive"))
        h->keep_alive = 1;

    if (h_is_status_no_body(h)) {
        h->chunk_eof = 1;
        return 1;
    }
    if (h_is_redirect(h->status)) {
        const char *loc = zd_webhttp_header(h, "location");
        if (loc && loc[0]) {
            h_copy(h->location, ZD_WEBHTTP_URL_MAX, loc);
            return 2;
        }
    }
    if (!h->chunked && h->content_length == 0)
        return 1;
    return 0;
}

static void h_body_byte(struct zd_webhttp *h, uint8_t byte) {
    if (h->sink && h->sink_len < h->sink_cap)
        h->sink[h->sink_len++] = byte;
    else if (h->sink)
        h->truncated = 1;
    h->body_seen++;
}

/* Chunked framing: size lines and payload alternate; after the
 * terminal 0-chunk, trailer lines drain until a blank line. */
static int h_chunk_feed(struct zd_webhttp *h, const uint8_t *data,
                        uint32_t len, uint32_t *consumed) {
    while (*consumed < len) {
        char c = (char)data[(*consumed)++];

        if (h->chunk_eof) {
            if (c == '\n') {
                if (h->head_len == 0 ||
                    (h->head_len == 1 && h->head[0] == '\r')) {
                    h->head_len = 0;
                    return 1; /* end of trailers */
                }
                h->head_len = 0; /* discard trailer line */
            } else if (h->head_len < ZD_WEBHTTP_HEAD_MAX) {
                h->head[h->head_len++] = c;
            }
        } else if (h->chunk_crlf) {
            /* chunk terminator: CRLF (or bare LF) after the payload */
            if (c == '\n')
                h->chunk_crlf = 0;
            else if (c != '\r') {
                h->stats.protocol_errors++;
                return -ZD_EINVAL;
            }
        } else if (h->content_length == UINT64_MAX) {
            /* chunk-size line */
            if (c == '\n') {
                uint32_t n = h->head_len;
                uint64_t size = 0;
                while (n && (h->head[n - 1] == '\r' || h->head[n - 1] == ' '))
                    --n;
                if (h_parse_hex(h->head, n, &size) < 0) {
                    h->stats.protocol_errors++;
                    return -ZD_EINVAL;
                }
                h->head_len = 0;
                if (size == 0) {
                    h->chunk_eof = 1;
                } else {
                    h->content_length = size;
                }
            } else {
                if (h->head_len >= ZD_WEBHTTP_HEAD_MAX) {
                    h->stats.protocol_errors++;
                    return -ZD_EINVAL;
                }
                h->head[h->head_len++] = c;
            }
        } else {
            h_body_byte(h, (uint8_t)c);
            h->content_length--;
            if (h->content_length == 0) {
                h->content_length = UINT64_MAX; /* next size line */
                h->chunk_crlf = 1;              /* ...after the CRLF */
            }
        }
    }
    return 0;
}

/* A pooled keep-alive connection can be stale (server closed it between
 * exchanges).  Close it, open a fresh one and let the caller resend the
 * request — done at most once per request.  Returns 0 when a fresh
 * connection is ready. */
static int h_retry_fresh_conn(struct zd_webhttp *h) {
    uint32_t i;
    if (!h->conn_reused || h->conn_retries > 0)
        return -1;
    if (h->close && h->conn >= 0)
        h->close(h->io_ctx, h->conn);
    for (i = 0; i < ZD_WEBHTTP_CONN_SLOTS; ++i)
        if (h->conns[i].id == h->conn) {
            h->conns[i].id = -1;
            h->conns[i].busy = 0;
        }
    h->conn = -1;
    if (!h->connect && !h->connect_ex)
        return -1;
    if (h->connect_ex)
        h->conn = h->connect_ex(h->io_ctx, h->host, h->port, h->https);
    else
        h->conn = h->connect(h->io_ctx, h->host, h->port);
    if (h->conn < 0) {
        h->conn = -1;
        return -1;
    }
    {
        struct zd_webhttp_conn_slot *slot = conn_alloc(h);
        if (!slot)
            return -1;
        slot->id = h->conn;
        slot->port = h->port;
        slot->busy = 1;
        h_copy(slot->origin, ZD_WEBHTTP_ORIGIN_MAX, h->host);
    }
    h->conn_reused = 0;
    h->conn_retries = 1;
    h->request_sent = 0;
    h->head_len = 0;
    h->state = ZD_WEBHTTP_SENDING;
    return 0;
}

/* Close out an exchange: timestamp, pool release, terminal state. */
static int h_finish(struct zd_webhttp *h, uint64_t now_ms, int failed) {
    h->timing.done_ms = now_ms;
    h_release_conn(h, now_ms);
    h->state = failed ? ZD_WEBHTTP_FAILED : ZD_WEBHTTP_DONE;
    return failed ? ZD_WEBHTTP_P_FAILED
                  : (h->location[0] ? ZD_WEBHTTP_P_REDIRECT
                                    : ZD_WEBHTTP_P_DONE);
}

int zd_webhttp_pump(struct zd_webhttp *h, uint64_t now_ms) {
    uint8_t scratch[256];
    uint8_t rest[512];
    int r;

    if (!h)
        return ZD_WEBHTTP_P_FAILED;
    if (h->state == ZD_WEBHTTP_DONE)
        return h->location[0] ? ZD_WEBHTTP_P_REDIRECT : ZD_WEBHTTP_P_DONE;
    if (h->state == ZD_WEBHTTP_FAILED || h->state == ZD_WEBHTTP_IDLE)
        return ZD_WEBHTTP_P_FAILED;

    if (h->state == ZD_WEBHTTP_CONNECTING) {
        /* the connection is opened in begin(); go straight to send */
        h->state = ZD_WEBHTTP_SENDING;
        h->timing.connected_ms = now_ms;
    }

    if (h->state == ZD_WEBHTTP_SENDING) {
        while (h->request_sent < h->request_len) {
            uint32_t left = h->request_len - h->request_sent;
            r = h->write ? h->write(h->io_ctx, h->conn,
                                    h->request + h->request_sent, left)
                         : -ZD_ENODEV;
            if (r == 0)
                return ZD_WEBHTTP_P_PROGRESS; /* would block */
            if (r < 0) {
                if (h_retry_fresh_conn(h) == 0)
                    return ZD_WEBHTTP_P_PROGRESS; /* resend on fresh conn */
                h->stats.protocol_errors++;
                return h_finish(h, now_ms, 1);
            }
            h->request_sent += (uint32_t)r;
            h->stats.bytes_out += (uint32_t)r;
        }
        h->state = ZD_WEBHTTP_HEAD;
    }

    if (h->state == ZD_WEBHTTP_HEAD) {
        for (;;) {
            int head_end;
            uint32_t n, take;

            if (h->head_len >= ZD_WEBHTTP_HEAD_MAX) {
                h->stats.protocol_errors++;
                return h_finish(h, now_ms, 1);
            }
            r = h->read ? h->read(h->io_ctx, h->conn, scratch,
                                  sizeof(scratch))
                        : -ZD_ENODEV;
            if (r == 0)
                return ZD_WEBHTTP_P_PROGRESS;
            if (r < 0) {
                if (h->head_len == 0 && h_retry_fresh_conn(h) == 0)
                    return ZD_WEBHTTP_P_PROGRESS; /* stale conn: retry */
                h->stats.protocol_errors++;
                return h_finish(h, now_ms, 1);
            }
            if (!h->timing.first_byte_ms)
                h->timing.first_byte_ms = now_ms;
            n = (uint32_t)r;
            take = n;
            if (take > ZD_WEBHTTP_HEAD_MAX - h->head_len)
                take = ZD_WEBHTTP_HEAD_MAX - h->head_len;
            zd_memcpy(h->head + h->head_len, scratch, take);
            h->head_len += take;
            h->stats.bytes_in += take;

            head_end = h_find_head_end(h->head, h->head_len);
            if (head_end >= 0) {
                uint32_t body_off = (uint32_t)head_end;
                uint32_t body_bytes = h->head_len - body_off;

                if (body_bytes > sizeof(rest)) {
                    h->stats.protocol_errors++;
                    return h_finish(h, now_ms, 1);
                }
                if (body_bytes)
                    zd_memcpy(rest, h->head + body_off, body_bytes);
                if (h_parse_head(h, body_off) < 0) {
                    h->stats.protocol_errors++;
                    return h_finish(h, now_ms, 1);
                }
                r = h_after_head(h);
                if (r < 0) {
                    h->stats.protocol_errors++;
                    return h_finish(h, now_ms, 1);
                }
                if (r > 0) {
                    /* no body: r == 2 is a redirect */
                    if (r == 2 && !h_is_status_no_body(h) &&
                        h->content_length != 0 &&
                        h->content_length != UINT64_MAX)
                        h->keep_alive = 0; /* unread body: drop the conn */
                    return h_finish(h, now_ms, 0);
                }
                h->state = ZD_WEBHTTP_BODY;
                h->head_len = 0; /* head scratch is reused below */
                if (body_bytes) {
                    if (h->chunked) {
                        uint32_t consumed = 0;
                        r = h_chunk_feed(h, rest, body_bytes, &consumed);
                        if (r > 0)
                            return h_finish(h, now_ms, 0);
                        if (r < 0)
                            return h_finish(h, now_ms, 1);
                    } else {
                        uint32_t i;
                        for (i = 0; i < body_bytes; ++i) {
                            h_body_byte(h, rest[i]);
                            if (h->content_length != UINT64_MAX) {
                                h->content_length--;
                                if (h->content_length == 0)
                                    return h_finish(h, now_ms, 0);
                            }
                        }
                    }
                }
                goto body_stage;
            }
            if (take < n) {
                /* filled the head buffer with no terminator */
                h->stats.protocol_errors++;
                return h_finish(h, now_ms, 1);
            }
        }
    }

body_stage:
    if (h->state == ZD_WEBHTTP_BODY) {
        for (;;) {
            r = h->read ? h->read(h->io_ctx, h->conn, scratch,
                                  sizeof(scratch))
                        : -ZD_ENODEV;
            if (r == 0)
                return ZD_WEBHTTP_P_PROGRESS;
            if (r < 0) {
                /* EOF */
                if (h->chunked) {
                    h->stats.protocol_errors++;
                    return h_finish(h, now_ms, 1);
                }
                if (h->content_length != UINT64_MAX) {
                    h->stats.protocol_errors++;
                    return h_finish(h, now_ms, 1);
                }
                /* close-delimited body: complete at EOF */
                h->keep_alive = 0;
                return h_finish(h, now_ms, 0);
            }
            {
                uint32_t n = (uint32_t)r, i, consumed = 0;
                h->stats.bytes_in += n;
                if (h->chunked) {
                    r = h_chunk_feed(h, scratch, n, &consumed);
                    if (r > 0)
                        return h_finish(h, now_ms, 0);
                    if (r < 0)
                        return h_finish(h, now_ms, 1);
                } else {
                    for (i = 0; i < n; ++i) {
                        h_body_byte(h, scratch[i]);
                        if (h->content_length != UINT64_MAX) {
                            h->content_length--;
                            if (h->content_length == 0)
                                return h_finish(h, now_ms, 0);
                        }
                    }
                }
            }
        }
    }
    return ZD_WEBHTTP_P_PROGRESS;
}

/* ---- capability flags + Alt-Svc (h3/DoH integration) ---- */

uint32_t zd_webhttp_caps(void) {
    /* zquic + zhttp3 + zdoh are linked into the desktop build */
    return ZD_WEBHTTP_CAP_H3 | ZD_WEBHTTP_CAP_DOH;
}

int zd_webhttp_alt_svc_h3(const char *value) {
    const char *p = value;
    if (!value)
        return 0;
    /* scan comma-separated tokens for a bare "h3" or "h3=..." entry */
    while (*p) {
        const char *tok = p;
        uint32_t n = 0;
        while (*p && *p != ',') {
            ++p;
            ++n;
        }
        /* trim spaces around the token */
        while (n && (*tok == ' ' || *tok == '\t')) {
            ++tok;
            --n;
        }
        while (n && (tok[n - 1] == ' ' || tok[n - 1] == '\t'))
            --n;
        if (n >= 2 && tok[0] == 'h' && tok[1] == '3' &&
            (n == 2 || tok[2] == '=' || tok[2] == ' ' || tok[2] == '\t'))
            return 1;
        if (*p == ',')
            ++p;
    }
    return 0;
}

void zd_webhttp_set_policy(struct zd_webhttp *h,
                           const struct zd_webpolicy *policy) {
    if (!h)
        return;
    h->policy = policy;
}

/* ---- RFC 8484 DoH over the fetch engine ---- */

static uint32_t b64url(const uint8_t *in, uint32_t n, char *out,
                       uint32_t cap) {
    static const char tab[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    uint32_t i = 0, o = 0;
    while (i < n) {
        uint32_t v = (uint32_t)in[i] << 16;
        uint32_t left = n - i;
        if (left > 1)
            v |= (uint32_t)in[i + 1] << 8;
        if (left > 2)
            v |= in[i + 2];
        if (o + 4 >= cap)
            return 0;
        out[o++] = tab[(v >> 18) & 63];
        out[o++] = tab[(v >> 12) & 63];
        if (left > 1)
            out[o++] = tab[(v >> 6) & 63];
        if (left > 2)
            out[o++] = tab[v & 63];
        i += 3;
    }
    out[o] = 0;
    return o;
}

int zd_webhttp_doh_resolve(struct zd_webhttp *h, const char *host,
                           uint32_t *addr_out, uint64_t now_ms) {
    uint8_t query[512], rsp[1024];
    char enc[1024];
    struct zd_webhttp_request req;
    struct zdoh_response resp;
    uint32_t qlen, elen, i, ulen;
    int r, guard = 0;
    if (!h || !host || !addr_out)
        return -ZD_EINVAL;
    if (!h->policy || !h->policy->doh_endpoint[0] || !h->use_doh)
        return -ZD_EPERM;
    qlen = (uint32_t)zdoh_build_query(host, ZDOH_TYPE_A, query,
                                      sizeof(query));
    if (qlen == 0)
        return -ZD_EINVAL;
    elen = b64url(query, qlen, enc, sizeof(enc));
    if (elen == 0)
        return -ZD_EOVERFLOW;
    ulen = 0;
    while (h->policy->doh_endpoint[ulen] && ulen + 1 < ZD_WEBHTTP_URL_MAX) {
        h->doh_url[ulen] = h->policy->doh_endpoint[ulen];
        ++ulen;
    }
    if (ulen + elen + 6 >= ZD_WEBHTTP_URL_MAX)
        return -ZD_EOVERFLOW;
    h->doh_url[ulen++] = '?';
    h->doh_url[ulen++] = 'd';
    h->doh_url[ulen++] = 'n';
    h->doh_url[ulen++] = 's';
    h->doh_url[ulen++] = '=';
    for (i = 0; i < elen; ++i)
        h->doh_url[ulen++] = enc[i];
    h->doh_url[ulen] = 0;

    zd_memset(&req, 0, sizeof(req));
    req.url = h->doh_url;
    req.method = ZD_WEBHTTP_M_GET;
    req.sink = rsp;
    req.sink_cap = sizeof(rsp);
    req.accept = "application/dns-message";
    r = zd_webhttp_begin(h, &req, now_ms);
    if (r != 0)
        return r;
    do {
        r = zd_webhttp_pump(h, now_ms);
        now_ms += 1;
    } while (r == 0 && ++guard < 10000);
    if (r != ZD_WEBHTTP_P_DONE)
        return r < 0 ? r : -ZD_ESTATE;
    if (zdoh_parse_response(rsp, (uint32_t)h->sink_len, &resp) != 0)
        return -ZD_EINVAL;
    for (i = 0; i < resp.stored; ++i) {
        if (resp.rr[i].type == ZDOH_TYPE_A && resp.rr[i].data_len == 4) {
            *addr_out = (uint32_t)resp.rr[i].data[0] |
                        ((uint32_t)resp.rr[i].data[1] << 8) |
                        ((uint32_t)resp.rr[i].data[2] << 16) |
                        ((uint32_t)resp.rr[i].data[3] << 24);
            return 0;
        }
    }
    return -ZD_ENOENT;
}
