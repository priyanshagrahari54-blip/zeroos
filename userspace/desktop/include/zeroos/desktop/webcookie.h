#ifndef ZEROOS_DESKTOP_WEBCOOKIE_H
#define ZEROOS_DESKTOP_WEBCOOKIE_H

/* webcookie — bounded cookie jar + cookie manager (Sprint 6).
 *
 * RFC 6265 subset, house rules: zero heap (fixed slot array), clock is a
 * parameter, every parse is bounds-checked and length-capped, no libc
 * string helpers.  Storage policy:
 *  - name/value/domain/path are length-capped (truncation rejects, never
 *    overflows);
 *  - a Domain= attribute must domain-match the response host or the
 *    cookie is rejected (no super-cookies);
 *  - Max-Age beats Expires; a non-positive Max-Age deletes the cookie;
 *  - Secure / HttpOnly / host-only flags are recorded;
 *  - PRIVATE MODE: cookies are never stored (stats.private_blocks
 *    counts the attempts) and the jar always builds empty headers. */

#include <zeroos/desktop/common.h>

#define ZD_COOKIE_MAX   32
#define ZD_COOKIE_NAME  32
#define ZD_COOKIE_VALUE 96
#define ZD_COOKIE_DOMAIN 64
#define ZD_COOKIE_PATH  64

struct zd_cookie {
    uint8_t used;
    char name[ZD_COOKIE_NAME];
    char value[ZD_COOKIE_VALUE];
    char domain[ZD_COOKIE_DOMAIN]; /* stored lowercase, no leading dot */
    char path[ZD_COOKIE_PATH];
    uint64_t expires_ms;  /* 0 = session cookie */
    uint8_t secure;       /* send only over https */
    uint8_t http_only;
    uint8_t host_only;    /* no Domain= attribute was given */
};

struct zd_cookiejar {
    struct zd_cookie cookies[ZD_COOKIE_MAX];
    uint32_t used;
    uint32_t accepted, rejected, private_blocks, expired;
    uint8_t private_mode;
};

void zd_cookiejar_init(struct zd_cookiejar *j, uint8_t private_mode);

/* Runtime private toggle: while private the jar stores nothing and the
 * header builder emits nothing; enabling wipes all stored cookies. */
void zd_cookiejar_set_private(struct zd_cookiejar *j, uint8_t on);

/* Parse one Set-Cookie value received from `host` (request host) while
 * fetching `req_path` (used for the default Path).  `now_ms` is the
 * current time.  Returns 0 when stored or updated, 1 when deliberately
 * rejected (policy/limits — counted in stats), negative on bad args. */
int zd_cookiejar_set(struct zd_cookiejar *j, const char *host,
                     const char *req_path, const char *set_cookie,
                     uint64_t now_ms);

/* Build the Cookie: request header value for (host, path, is_https).
 * Writes NUL-terminated text (may be empty) and returns its length. */
uint32_t zd_cookiejar_header(const struct zd_cookiejar *j, const char *host,
                             const char *path, int is_https,
                             uint64_t now_ms, char *out, uint32_t cap);

/* Cookie manager surface. */
int zd_cookiejar_get(const struct zd_cookiejar *j, const char *name,
                     const char *domain, struct zd_cookie *out);
int zd_cookiejar_delete(struct zd_cookiejar *j, const char *name,
                        const char *domain);
uint32_t zd_cookiejar_clear(struct zd_cookiejar *j);   /* returns removed */
uint32_t zd_cookiejar_sweep(struct zd_cookiejar *j, uint64_t now_ms);
uint32_t zd_cookiejar_count(const struct zd_cookiejar *j);

#endif
