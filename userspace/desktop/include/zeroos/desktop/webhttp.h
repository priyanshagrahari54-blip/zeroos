#ifndef ZEROOS_DESKTOP_WEBHTTP_H
#define ZEROOS_DESKTOP_WEBHTTP_H

/* HTTP message layer for the browser network stack (sans-IO).
 *
 * This module does not own sockets or TLS.  The caller moves bytes:
 *   - HTTP/1.1: wh_request_build() produces the request; the caller sends it
 *     over a ztls connection (ALPN http/1.1) and feeds received bytes to
 *     wh_feed() until it reports completion.
 *   - HTTP/2: the caller opens a stream with zh2conn, and converts the decoded
 *     header list into a response with wh_response_from_fields().  Body bytes
 *     come from zh2conn DATA events and are handed to wh_body_append().
 *
 * Framing rules are strict, because framing mismatches are how request
 * smuggling happens: Content-Length together with Transfer-Encoding is
 * rejected, conflicting Content-Length values are rejected, bare CR or LF is
 * rejected, and obsolete line folding is rejected.  Only the "identity" and
 * "chunked" codings are supported; the request always asks for identity
 * (Accept-Encoding: identity), so a compressed body is a protocol error. */

#include <zeroos/desktop/common.h>

#define WH_MAX_HEADERS 64
#define WH_BLOCK_MAX 16384   /* raw header block, status line included */
#define WH_STORE_MAX 8192    /* name+value bytes kept for parsed headers */
#define WH_LINE_MAX 8192
#define WH_CHUNK_SIZE_DIGITS 12

enum wh_method {
    WH_GET = 1,
    WH_HEAD = 2,
    WH_POST = 3
};

/* Result of wh_feed(). */
enum wh_feed_result {
    WH_NEED_MORE = 0,  /* all input consumed (or body buffer full); call again */
    WH_DONE = 1        /* message complete; *used says how much input it took */
};

struct wh_header {
    uint16_t name_off;
    uint16_t name_len;
    uint16_t value_off;
    uint16_t value_len;
};

struct wh_response {
    uint16_t status;          /* 100..599 */
    uint8_t version_minor;    /* 0 or 1 for HTTP/1.x; 2 for HTTP/2 mapping */
    uint8_t chunked;
    uint8_t connection_close;
    uint8_t has_length;
    uint64_t content_length;  /* valid when has_length */
    uint16_t count;
    struct wh_header hdr[WH_MAX_HEADERS];
    uint16_t store_used;
    char store[WH_STORE_MAX];
};

/* Field of a decoded header list (HTTP/2 HEADERS, or an HTTP/1 header). */
struct wh_field {
    const char *name;
    uint32_t name_len;
    const char *value;
    uint32_t value_len;
};

enum wh_parse_phase {
    WH_PH_HEAD = 0,
    WH_PH_BODY_LENGTH,
    WH_PH_BODY_CHUNK_SIZE,
    WH_PH_BODY_CHUNK_EXT,
    WH_PH_BODY_CHUNK_SIZE_LF,
    WH_PH_BODY_CHUNK_DATA,
    WH_PH_BODY_CHUNK_DATA_CR,
    WH_PH_BODY_CHUNK_DATA_LF,
    WH_PH_BODY_TRAILER,
    WH_PH_BODY_UNTIL_CLOSE,
    WH_PH_DONE
};

struct wh_parser {
    uint8_t phase;
    uint8_t no_body;          /* request was HEAD */
    uint8_t headers_ready;
    uint16_t block_len;
    uint64_t body_left;       /* content-length remaining, or chunk remaining */
    uint64_t body_total;      /* body bytes delivered so far */
    uint32_t chunk_digits;
    uint8_t trailer_line_len; /* 0 means at line start */
    struct wh_response resp;
    uint8_t block[WH_BLOCK_MAX];
};

/* Builds an HTTP/1.1 request for GET, HEAD or POST with no body.  host is the
 * authority (name or name:port) with no path, path begins with '/'.  Returns
 * the request length, or -ZD_EINVAL (bad token, CR/LF/space in a field,
 * unknown method) / -ZD_EOVERFLOW (cap too small). */
int wh_request_build(uint8_t *out, uint32_t cap, uint8_t method,
                     const char *host, const char *path, uint8_t connection_close);

void wh_parser_init(struct wh_parser *p, uint8_t no_body);

/* Feeds bytes.  Consumes from in[] into *used.  Body bytes are written to
 * body[] (cap body_cap), count in *body_n.  The parser stops consuming when
 * body[] is full; call again with the rest of the input.
 * Returns WH_NEED_MORE, WH_DONE, or -ZD_EINVAL for any framing or syntax
 * violation (the parser is then unusable).  -ZD_EOVERFLOW for a header block
 * or chunk-size field over its limit. */
int wh_feed(struct wh_parser *p, const uint8_t *in, uint32_t in_len, uint32_t *used,
            uint8_t *body, uint32_t body_cap, uint32_t *body_n);

/* Signals end of the connection.  Returns WH_DONE for a close-delimited body,
 * 0 if the message was already complete, or -ZD_EINVAL if the message was cut
 * short (headers incomplete, content-length not reached, or chunked body open). */
int wh_eof(struct wh_parser *p);

/* Parsed response (valid once the header block is complete). */
const struct wh_response *wh_parser_response(const struct wh_parser *p);

/* Case-insensitive lookup of the first header with this name. */
int wh_response_get(const struct wh_response *r, const char *name,
                    const char **value, uint32_t *value_len);

/* Builds a response from a decoded header list (HTTP/2 path).  The first
 * field must be ":status".  Pseudo-headers other than :status are rejected,
 * as are uppercase names (RFC 9113 8.2.1).  Returns 0 or -ZD_EINVAL /
 * -ZD_EOVERFLOW. */
int wh_response_from_fields(struct wh_response *out, const struct wh_field *fields,
                            uint32_t count);

/* Checks received body bytes against the declared content-length for the
 * HTTP/2 path, where DATA frames carry no framing of their own.  Call with
 * the running total and whether END_STREAM was seen.  Returns 0 when
 * consistent, -ZD_EOVERFLOW when the body exceeds content-length, or
 * -ZD_EINVAL when END_STREAM arrives before content-length is reached. */
int wh_body_check(const struct wh_response *r, uint64_t received, uint8_t end_stream);

/* Protocol selection (docs/zbrowser.md: negotiate HTTP/3 and QUIC, fall back,
 * do not force them).  The caller reports what it has already established:
 *   h3_ready      QUIC handshake completed and the origin advertised h3
 *                 (Alt-Svc); only then is HTTP/3 used.
 *   h2_negotiated ALPN selected h2 on the TLS connection.
 * Plain http: never uses HTTP/2 or HTTP/3 (no h2c, and QUIC is TLS 1.3 only).
 * Preference: HTTP/3, then HTTP/2, then HTTP/1.1.  Returns 0 and sets *out,
 * or -ZD_EINVAL for a null out pointer. */
enum wh_version {
    WH_V_1_1 = 1,
    WH_V_2 = 2,
    WH_V_3 = 3
};

int wh_select_version(uint8_t https, uint8_t h3_ready, uint8_t h2_negotiated,
                      enum wh_version *out);

#endif
