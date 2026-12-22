#ifndef ZEROOS_DESKTOP_ZDOH_H
#define ZEROOS_DESKTOP_ZDOH_H

/* DNS wire format for DNS-over-HTTPS (RFC 8484 section 4.1, RFC 1035).
 *
 * This module is the message codec only.  The HTTPS exchange itself
 * (POST or GET with application/dns-message) belongs to the HTTP client,
 * which is not part of this module.
 *
 * Queries use message ID 0 (RFC 8484 section 4.1 recommends it so that
 * responses are cacheable), RD=1, one question, no compression.
 * Responses: names are decoded with compression pointers allowed only to
 * EARLIER offsets, so pointer chains always terminate. */

#include <zeroos/desktop/common.h>

#define ZDOH_TYPE_A 1
#define ZDOH_TYPE_CNAME 5
#define ZDOH_TYPE_AAAA 28
#define ZDOH_CLASS_IN 1
#define ZDOH_MAX_NAME 255   /* RFC 1035 2.3.4 */
#define ZDOH_MAX_ANSWERS 16

struct zdoh_rr {
    uint16_t type;
    uint32_t ttl;
    uint8_t data[16]; /* A (4 bytes) or AAAA (16 bytes) */
    uint16_t data_len;
};

struct zdoh_response {
    uint16_t rcode;   /* low 4 bits of the header flags */
    uint16_t ancount; /* answers present in the message */
    uint16_t stored;  /* answers kept in rr[] (A/AAAA only) */
    struct zdoh_rr rr[ZDOH_MAX_ANSWERS];
};

/* Builds a standard query for name (dotted ASCII, no trailing dot) and qtype
 * into out. Returns the message length, or -ZD_EINVAL (bad name: empty or
 * >63-byte label, >255 bytes total) / -ZD_EOVERFLOW (cap too small). */
int zdoh_build_query(const char *name, uint16_t qtype, uint8_t *out, uint32_t cap);

/* Parses a response message. Returns 0 on success (rcode is reported in out,
 * a non-zero rcode is not a parse error), -ZD_EINVAL for any malformed or
 * truncated input, including pointer loops and forward pointers. */
int zdoh_parse_response(const uint8_t *msg, uint32_t len, struct zdoh_response *out);

/* DNS-over-HTTPS over HTTP/3 (RFC 8484 section 4.1 on RFC 9114).  The request
 * stream is a HEADERS frame (POST /dns-query, application/dns-message, the
 * content length) followed by a DATA frame holding the query.  The query
 * message is the one zdoh_build_query produces.  Returns bytes written, or
 * -ZD_EINVAL (host empty or longer than ZDOH_MAX_NAME, empty or oversize query),
 * -ZD_ENOSPC, or a positive HTTP/3 error code from zhttp3. */
int zdoh_h3_post_request(uint8_t *out, size_t cap, const char *host, const uint8_t *query,
                         size_t qlen);

/* Parses a response stream: the first HEADERS frame gives :status (decoded
 * with the static-only QPACK decoder), DATA frames are appended to body, and
 * unknown frames are skipped.  Trailing HEADERS are ignored.  Returns 0, a
 * positive HTTP/3 error code (missing :status, DATA before HEADERS, a frame cut
 * short), -ZD_EINVAL (Huffman-coded header, which this build cannot decode), or
 * -ZD_ENOSPC when body is too small.  The caller must check status == 200. */
int zdoh_h3_response(const uint8_t *in, size_t len, uint16_t *status, uint8_t *body, size_t cap,
                     size_t *body_len);

#endif
