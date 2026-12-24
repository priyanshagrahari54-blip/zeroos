/* ZBrowser HTTP/1.1 fetch engine (Stage 7 browser core).
 *
 * The network edge of the browser: request building, an incremental
 * response parser (identity + chunked bodies), a TTL DNS cache with
 * negative caching, and a keep-alive connection pool so repeated loads
 * to the same origin skip DNS + TCP setup (the G560 profile is latency
 * bound on 802.11n / 100M Ethernet).
 *
 * Contract (house rules):
 *  - zero heap: every buffer is inline in `struct zd_webhttp`;
 *  - clock injected: `now_ms` is always a parameter;
 *  - transport injected: connect/read/write/close/resolve hooks bind
 *    the same engine to the kernel net stack or a host test double;
 *  - bounded work: pump() advances a state machine by at most the
 *    bytes the transport hands over — no unbounded loops;
 *  - fail closed: protocol violations end the exchange and close the
 *    connection; redirects are capped and HTTPS->HTTP downgrades are
 *    refused unless explicitly allowed.
 */
#ifndef ZEROOS_DESKTOP_WEBHTTP_H
#define ZEROOS_DESKTOP_WEBHTTP_H

#include <stdint.h>
#include <zeroos/desktop/common.h>

struct zd_cookiejar; /* webcookie.h */

#define ZD_WEBHTTP_HOST_MAX    128
#define ZD_WEBHTTP_URL_MAX     1024
#define ZD_WEBHTTP_ORIGIN_MAX  (ZD_WEBHTTP_HOST_MAX + 8)
#define ZD_WEBHTTP_REQ_MAX     1536
#define ZD_WEBHTTP_HEAD_MAX    16384 /* real sites (github: ~7KB of headers) */
#define ZD_WEBHTTP_HEADERS     48 /* real sites (pypi/npm send ~30) */
#define ZD_WEBHTTP_HNAME_MAX   40
#define ZD_WEBHTTP_HVAL_MAX    256
#define ZD_WEBHTTP_DNS_SLOTS   8
#define ZD_WEBHTTP_CONN_SLOTS  4
#define ZD_WEBHTTP_MAX_REDIRECTS 5
#define ZD_WEBHTTP_DNS_TTL_MS      600000u /* 10 min positive */
#define ZD_WEBHTTP_DNS_NEG_TTL_MS  30000u  /* 30 s negative */

/* Transport hooks.  Read returns >0 bytes, 0 = would block, -ZD_ENOENT
 * = EOF; write returns >0 bytes written (may be short), 0 = would
 * block, <0 error.  Connect returns a connection id >= 0 or <0 error. */
typedef int (*zd_webhttp_connect_fn)(void *ctx, const char *host,
                                     uint16_t port);
/* Scheme-aware connect: `https` is 1 when the request URL is https://.
 * Transports that support TLS on non-443 ports (local test servers,
 * unusual mirrors) register this instead of connect. */
typedef int (*zd_webhttp_connect_ex_fn)(void *ctx, const char *host,
                                        uint16_t port, int https);
typedef int (*zd_webhttp_read_fn)(void *ctx, int conn, void *buf,
                                  uint32_t capacity);
typedef int (*zd_webhttp_write_fn)(void *ctx, int conn, const void *buf,
                                   uint32_t length);
typedef void (*zd_webhttp_close_fn)(void *ctx, int conn);
typedef int (*zd_webhttp_resolve_fn)(void *ctx, const char *host,
                                     uint32_t *addr_out);

enum zd_webhttp_state {
    ZD_WEBHTTP_IDLE = 0,
    ZD_WEBHTTP_CONNECTING,
    ZD_WEBHTTP_SENDING,
    ZD_WEBHTTP_HEAD,        /* reading status line + headers */
    ZD_WEBHTTP_BODY,        /* identity or chunked */
    ZD_WEBHTTP_DONE,
    ZD_WEBHTTP_FAILED
};

/* pump() outcomes. */
enum zd_webhttp_pump {
    ZD_WEBHTTP_P_PROGRESS = 0,
    ZD_WEBHTTP_P_DONE = 1,
    ZD_WEBHTTP_P_REDIRECT = 2,  /* re-begin() at zd_webhttp_location() */
    ZD_WEBHTTP_P_FAILED = -1
};

enum zd_webhttp_method {
    ZD_WEBHTTP_M_GET = 0,
    ZD_WEBHTTP_M_HEAD = 1
};

struct zd_webhttp_header {
    char name[ZD_WEBHTTP_HNAME_MAX];
    char value[ZD_WEBHTTP_HVAL_MAX];
    uint8_t used;
};

struct zd_webhttp_dns_slot {
    char host[ZD_WEBHTTP_HOST_MAX];
    uint32_t addr;
    uint64_t expires_ms;
    uint8_t used;
    uint8_t negative;
};

struct zd_webhttp_conn_slot {
    char origin[ZD_WEBHTTP_ORIGIN_MAX];
    int id;                  /* transport connection id, -1 = free */
    uint16_t port;
    uint64_t last_used_ms;
    uint8_t busy;
};

struct zd_webhttp_timing {
    uint64_t start_ms, connected_ms, first_byte_ms, done_ms;
};

struct zd_webhttp {
    /* hooks */
    zd_webhttp_connect_fn connect;
    zd_webhttp_connect_ex_fn connect_ex; /* optional, wins over connect */
    struct zd_cookiejar *cookie_jar; /* optional cookie store */
    uint64_t cookie_now_ms;   /* clock latched at begin() for cookies */
    zd_webhttp_read_fn read;
    zd_webhttp_write_fn write;
    zd_webhttp_close_fn close;
    zd_webhttp_resolve_fn resolve;
    void *io_ctx;

    /* transport selection (latched at begin from request flags + policy) */
    const struct zd_webpolicy *policy;
    uint8_t prefer_h3;
    uint8_t use_doh;
    const char *accept_hdr;
    char doh_url[ZD_WEBHTTP_URL_MAX]; /* DoH request scratch */

    /* active exchange */
    int state;                 /* enum zd_webhttp_state */
    int https;                 /* current request scheme is https */
    int conn_reused;           /* current conn came from the keep-alive pool */
    int conn_retries;          /* stale-connection retries used this request */
    int method;                /* enum zd_webhttp_method */
    char url[ZD_WEBHTTP_URL_MAX];
    char host[ZD_WEBHTTP_HOST_MAX];
    uint16_t port;
    char path[ZD_WEBHTTP_URL_MAX];
    char request[ZD_WEBHTTP_REQ_MAX];
    uint32_t request_len, request_sent;
    int conn;                  /* in-flight connection id, -1 none */

    char head[ZD_WEBHTTP_HEAD_MAX];
    uint32_t head_len;
    uint32_t status;
    struct zd_webhttp_header headers[ZD_WEBHTTP_HEADERS];
    uint32_t header_count;

    /* body handling */
    uint8_t *sink;             /* caller body buffer (may be NULL) */
    uint32_t sink_cap, sink_len;
    uint64_t content_length;   /* UINT64_MAX = unknown/close-delimited */
    uint64_t body_seen;
    uint8_t chunked;
    uint8_t chunk_crlf;        /* expect chunk terminator CRLF */
    uint8_t chunk_eof;         /* terminal chunk consumed */
    uint8_t keep_alive;
    uint8_t truncated;         /* sink filled before body ended */
    uint8_t hops;              /* redirect hops so far */
    uint8_t allow_downgrade;   /* permit https -> http redirect */

    char location[ZD_WEBHTTP_URL_MAX]; /* redirect target (raw) */
    struct zd_webhttp_timing timing;

    /* caches */
    struct zd_webhttp_dns_slot dns[ZD_WEBHTTP_DNS_SLOTS];
    struct zd_webhttp_conn_slot conns[ZD_WEBHTTP_CONN_SLOTS];
    uint64_t dns_ttl_ms, dns_neg_ttl_ms;

    struct {
        uint32_t requests, redirects, dns_hits, dns_misses, dns_negative,
                 connects, conn_reuses, conn_closes, bytes_in, bytes_out,
                 protocol_errors, blocked;
    } stats;
};

struct zd_webhttp_request {
    const char *url;
    int method;                /* enum zd_webhttp_method */
    uint8_t *sink;             /* body destination, may be NULL */
    uint32_t sink_cap;
    const char *if_none_match; /* validators (may be NULL) */
    const char *if_modified_since;
    const char *cookie;        /* prebuilt Cookie: value (may be NULL) */
    uint8_t allow_downgrade;
    uint8_t hops;              /* redirect hops already taken */
    uint8_t prefer_h3;         /* flag: try HTTP/3 when Alt-Svc offers */
    uint8_t use_doh;           /* flag: resolve names via DoH (zdoh)   */
    const char *accept;        /* override Accept header (may be NULL) */
};

/* Transport capability flags — which network stacks are linked into this
 * build.  The fetch engine advertises these to callers so the transport
 * layer can pick HTTP/3 (zquic + zhttp3) and DNS-over-HTTPS (zdoh). */
#define ZD_WEBHTTP_CAP_H3  0x01u
#define ZD_WEBHTTP_CAP_DOH 0x02u
uint32_t zd_webhttp_caps(void);

/* Scan an Alt-Svc header value ("h3=\":443\"; ma=86400", "h2, h3").
 * Returns 1 when an h3 alternative is advertised, 0 otherwise. */
int zd_webhttp_alt_svc_h3(const char *value);

/* Bind a policy block (may be NULL to unbind).  zd_webhttp_begin latches
 * transport selection from it: prefer_h3 when policy->use_http3 is set
 * and the h3 capability is linked, use_doh when policy->doh_endpoint is
 * non-empty.  Caller-set request flags are OR'd in. */
struct zd_webpolicy;
void zd_webhttp_set_policy(struct zd_webhttp *h,
                           const struct zd_webpolicy *policy);

/* RFC 8484 DNS-over-HTTPS resolution: GET <policy->doh_endpoint>?dns=
 * <base64url(query)> with Accept: application/dns-message.  Requires the
 * policy binding and a non-empty doh_endpoint.  Synchronous convenience:
 * drives the fetch to completion through the injected transport.  Returns
 * 0 and the first A record, -ZD_ENOENT when the name has no A answer,
 * -ZD_EPERM when DoH is not configured, or the fetch error. */
int zd_webhttp_doh_resolve(struct zd_webhttp *h, const char *host,
                           uint32_t *addr_out, uint64_t now_ms);

/* Register a scheme-aware connect hook (see zd_webhttp_connect_ex_fn). */
void zd_webhttp_set_connect_ex(struct zd_webhttp *h,
                               zd_webhttp_connect_ex_fn connect_ex);
/* Attach a cookie jar: Set-Cookie response headers are stored in it and
 * matching Cookie request headers are sent (RFC 6265 subset, see
 * webcookie.h).  NULL detaches. */
void zd_webhttp_set_cookie_jar(struct zd_webhttp *h,
                               struct zd_cookiejar *jar);
void zd_webhttp_init(struct zd_webhttp *h, zd_webhttp_connect_fn connect,
                     zd_webhttp_read_fn read, zd_webhttp_write_fn write,
                     zd_webhttp_close_fn close,
                     zd_webhttp_resolve_fn resolve, void *io_ctx);

/* Validate + parse `url`, resolve (DNS cache first), open or reuse a
 * keep-alive connection and build the request.  Returns 0 on accept,
 * -ZD_EINVAL malformed/blocked URL, -ZD_ENOSPC internal capacity,
 * -ZD_ENOENT DNS failure, -ZD_EPERM downgrade refused. */
int zd_webhttp_begin(struct zd_webhttp *h,
                     const struct zd_webhttp_request *req, uint64_t now_ms);

/* Advance the active exchange.  Returns enum zd_webhttp_pump.  The
 * caller loops until DONE/REDIRECT/FAILED; each call is bounded by the
 * transport's readiness. */
int zd_webhttp_pump(struct zd_webhttp *h, uint64_t now_ms);

/* Abort the active exchange and release its connection. */
void zd_webhttp_cancel(struct zd_webhttp *h);

/* Header lookup (case-insensitive); NULL when absent. */
const char *zd_webhttp_header(const struct zd_webhttp *h, const char *name);
/* Redirect target of the last pump (valid after P_REDIRECT). */
const char *zd_webhttp_location(const struct zd_webhttp *h);

/* Resolve `rel` against `base` into `out`.  Handles absolute URLs,
 * scheme-relative (//host/p), root-relative (/p) and path-relative. */
int zd_webhttp_resolve_relative(const char *base, const char *rel,
                                char *out, uint32_t out_cap);

/* Policy: may a redirect chain that took `hops` hops move `from` ->
 * `to`?  0 allow, -ZD_EPERM downgrade refused, -ZD_ENOSPC too many. */
int zd_webhttp_redirect_allowed(const char *from, const char *to,
                                uint32_t hops, uint8_t allow_downgrade);

/* DNS cache maintenance (hostnames are lowercased for identity). */
int zd_webhttp_dns_lookup(struct zd_webhttp *h, const char *host,
                          uint32_t *addr_out, uint64_t now_ms);
void zd_webhttp_dns_flush(struct zd_webhttp *h);

#endif /* ZEROOS_DESKTOP_WEBHTTP_H */
