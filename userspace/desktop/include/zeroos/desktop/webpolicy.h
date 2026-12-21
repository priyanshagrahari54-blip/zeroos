#ifndef ZEROOS_DESKTOP_WEBPOLICY_H
#define ZEROOS_DESKTOP_WEBPOLICY_H

/* Origin and subresource policy for the browser (pure functions, no state).
 *
 * Covers:
 *   - origins (scheme, host, port) and same-origin comparison;
 *   - mixed content: an https page may not load http subresources;
 *   - scheme allow-list: only http and https subresources are fetched;
 *   - a Content-Security-Policy evaluator for URL source lists, including
 *     'self', '*', scheme sources, host sources with *. wildcards, ports and
 *     path prefixes, and 'none' with default-src fallback;
 *   - CORS Access-Control-Allow-Origin matching, where "*" is refused for
 *     credentialed requests.
 *
 * Inline script and style are governed by 'unsafe-inline' only; nonces and
 * hashes are not evaluated here, so they never grant inline execution. */

#include <zeroos/desktop/common.h>

#define WP_HOST_MAX 253
#define WP_URL_MAX 2048

struct wp_origin {
    char scheme[6];   /* "http" or "https" */
    char host[WP_HOST_MAX + 1];
    uint16_t port;    /* explicit or scheme default */
};

enum wp_decision {
    WP_ALLOW = 0,
    WP_BLOCK_MIXED = 1,    /* https page, http subresource */
    WP_BLOCK_CSP = 2,      /* CSP source list does not match */
    WP_BLOCK_SCHEME = 3,   /* scheme other than http/https */
    WP_BLOCK_CORS = 4      /* ACAO does not permit the request */
};

/* Parses an absolute http or https URL into an origin.  Rejects userinfo,
 * empty hosts and non-numeric ports.  Returns 0 or -ZD_EINVAL. */
int wp_origin_parse(const char *url, struct wp_origin *out);

/* 1 when both origins match on scheme, host and port. */
int wp_same_origin(const struct wp_origin *a, const struct wp_origin *b);

/* Serializes an origin as "scheme://host" or "scheme://host:port" (port
 * omitted when it is the scheme default).  Returns the length, or
 * -ZD_EOVERFLOW. */
int wp_origin_serialize(const struct wp_origin *o, char *out, uint32_t cap);

/* Decides whether a subresource of resource_url may be fetched by a page at
 * page_url, given an optional CSP policy string (policy may be NULL) and the
 * directive that governs the resource (for example "img-src").  Checks, in
 * order: scheme, mixed content, then CSP. */
int wp_check_subresource(const char *page_url, const char *resource_url,
                         const char *policy, uint32_t policy_len, const char *directive);

/* CSP URL check on its own.  Returns 1 if the source list for directive
 * (falling back to default-src) allows resource_url for a page at page_url,
 * or if the policy has neither directive (no restriction). */
int wp_csp_allows_url(const char *policy, uint32_t policy_len, const char *directive,
                      const char *page_url, const char *resource_url);

/* 1 if inline script/style for this directive is allowed (only the
 * 'unsafe-inline' keyword grants it). */
int wp_csp_allows_inline(const char *policy, uint32_t policy_len, const char *directive);

/* CORS: 1 when an Access-Control-Allow-Origin value (acao, may be NULL for
 * "absent") lets a page at page_url read the response.  credentialed requests
 * never accept "*". */
int wp_cors_allows(const char *acao, uint32_t acao_len, const char *page_url, int credentialed);

#endif
