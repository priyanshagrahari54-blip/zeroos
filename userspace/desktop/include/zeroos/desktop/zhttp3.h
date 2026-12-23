#ifndef ZEROOS_DESKTOP_ZHTTP3_H
#define ZEROOS_DESKTOP_ZHTTP3_H

/* zhttp3 — HTTP/3 framing + QPACK static-only (RFC 9114 / RFC 9220).
 *
 * Design (zbrowser "zhttp3" module):
 *  - H3 frames: varint type + varint length + payload (RFC 9114 §7.2).
 *  - SETTINGS on the control stream; QPACK_MAX_TABLE_CAPACITY must be 0
 *    in both directions here (static-only: no dynamic table, no blocked
 *    streams).
 *  - QPACK header blocks: Required Insert Count must decode to 0 (never
 *    blocked); static-table references + literals only (RFC 9220 §2.2).
 *  - Unidirectional stream type preface dispatch: control 0x00, push 0x01,
 *    QPACK encoder stream 0x02, QPACK decoder stream 0x03; ALPN "h3".
 *  - Strings: HPACK huffman (RFC 7541 App. B) via zhpack_huff_decode; the
 *    encoder emits plain strings (a legal, decodable choice).
 *
 * Errors: -ZD_EINVAL encoding, -ZD_EOVERFLOW bounds, -ZD_EPERM policy
 * violations (dynamic references with capacity 0, non-zero RIC).
 * All parsers are bounds-checked; lengths are varints, never trusted.
 * RAM: struct zhttp3_qlist 4 KB decode arena; zero heap. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zquic.h> /* zquic varints shared */

/* ---- H3 frame types (RFC 9114 §7.2) ---- */
#define ZHTTP3_FT_DATA          0x00u
#define ZHTTP3_FT_HEADERS       0x01u
#define ZHTTP3_FT_CANCEL_PUSH   0x03u
#define ZHTTP3_FT_SETTINGS      0x04u
#define ZHTTP3_FT_PUSH_PROMISE  0x05u
#define ZHTTP3_FT_GOAWAY        0x07u
#define ZHTTP3_FT_MAX_PUSH_ID   0x0du

/* ---- unidirectional stream types (§6.2) ---- */
#define ZHTTP3_STREAM_CONTROL   0x00u
#define ZHTTP3_STREAM_PUSH      0x01u
#define ZHTTP3_STREAM_QPACK_ENC 0x02u
#define ZHTTP3_STREAM_QPACK_DEC 0x03u

/* ---- settings identifiers (§7.2.4.1) ---- */
#define ZHTTP3_SET_QPACK_MAX_TABLE 0x01u
#define ZHTTP3_SET_MAX_FIELD_SIZE  0x06u
#define ZHTTP3_SET_QPACK_BLOCKED   0x07u

#define ZHTTP3_MAX_HEADERS 32
#define ZHTTP3_QLIST_BUF   4096

struct zhttp3_frame {
    uint64_t type;
    uint64_t len;           /* payload length; NOT trusted past the buffer */
    const uint8_t *payload; /* into the caller's buffer */
};

struct zhttp3_settings {
    uint64_t qpack_max_table_capacity; /* must be 0 for static-only */
    uint64_t qpack_blocked_streams;    /* must be 0 */
    uint64_t max_field_section_size;   /* 0 = unset (unlimited) */
};

struct zhttp3_qpair {
    const uint8_t *name;
    const uint8_t *value;
    uint32_t name_len;
    uint32_t value_len;
};

struct zhttp3_qlist {
    uint8_t buf[ZHTTP3_QLIST_BUF]; /* decoded name/value bytes, back to back */
    uint32_t used;
    struct zhttp3_qpair hdrs[ZHTTP3_MAX_HEADERS];
    uint32_t count;
};

/* Parse one H3 frame; returns 0 or -ZD_EINVAL (short/empty). Does not
 * validate payload length against transport credit — the payload pointer
 * only spans bytes actually present; *used is the full frame footprint. */
int zhttp3_frame_parse(const uint8_t *p, uint32_t len, struct zhttp3_frame *f,
                       uint32_t *used);

/* Write one frame; returns bytes or 0 if cap is too small. */
uint32_t zhttp3_frame_write(uint8_t *out, uint32_t cap, uint64_t type,
                            const uint8_t *payload, uint32_t plen);

/* Parse a SETTINGS payload; duplicate identifiers are an error; capacity
 * must be 0 (static-only) — -ZD_EPERM otherwise. */
int zhttp3_settings_parse(struct zhttp3_settings *s, const uint8_t *p,
                          uint32_t len);

/* Settings payload with QPACK_MAX_TABLE_CAPACITY=0, QPACK_BLOCKED_STREAMS=0.
 * Returns bytes written. */
uint32_t zhttp3_settings_write0(uint8_t *out, uint32_t cap);

/* Decode a QPACK header block (static-only). Returns header count or
 * negative error. RIC must be 0; dynamic references are -ZD_EPERM. */
int zhttp3_qpack_decode(struct zhttp3_qlist *out, const uint8_t *block,
                        uint32_t len);

/* Encode a header list with static-table references and literal strings.
 * Returns bytes written or negative error. */
int zhttp3_qpack_encode(uint8_t *out, uint32_t cap,
                        const struct zhttp3_qpair *hdrs, uint32_t n);

/* Static table (RFC 9220 Appendix A): 99 entries, index 0..98. */
struct zhttp3_qpair zhttp3_qstatic(uint32_t idx); /* empty pair on bad idx */
int zhttp3_qstatic_find(const uint8_t *name, uint32_t nlen,
                        const uint8_t *value, uint32_t vlen,
                        uint32_t *idx); /* 0 found exact; -ZD_ENOENT else */
int zhttp3_qstatic_find_name(const uint8_t *name, uint32_t nlen,
                             uint32_t *idx); /* first name match */

/* Unidirectional stream preface dispatch: parses the stream-type varint.
 * Returns stream type or negative; *off consumes the varint. */
int zhttp3_uni_type(const uint8_t *p, uint32_t len, uint32_t *off);

#define ZHTTP3_ALPN "h3"
#define ZHTTP3_ALPN_LEN 2

#endif
