#ifndef ZEROOS_DESKTOP_ZHTTP3_H
#define ZEROOS_DESKTOP_ZHTTP3_H

/* HTTP/3 framing and static-only QPACK (RFC 9114, RFC 9204).
 *
 * Scope: frame and stream-type codec, SETTINGS, control-stream rules, and
 * QPACK field sections that use only the static table (RFC 9204 Appendix A).
 * The encoder never inserts into the dynamic table: it advertises
 * QPACK_MAX_TABLE_CAPACITY 0 and sends Required Insert Count 0, so every
 * field section is self-contained.  The decoder refuses any reference to the
 * dynamic table.  Huffman-coded strings are decoded with the RFC 7541 code
 * shared with HPACK (zhpack_huff_decode).
 *
 * Return convention for protocol checks: 0 on success, a positive HTTP/3 or
 * QPACK error code (ZH3_ERR_*, the connection closes with it), or a negative
 * -ZD_E* for caller misuse or a full output buffer.  zhttp3_frame_get returns
 * -ZD_EAGAIN when the buffer ends inside the frame header. */

#include <zeroos/desktop/common.h>

/* RFC 9114 section 7.2 frame types */
#define ZH3_FRAME_DATA 0x00u
#define ZH3_FRAME_HEADERS 0x01u
#define ZH3_FRAME_CANCEL_PUSH 0x03u
#define ZH3_FRAME_SETTINGS 0x04u
#define ZH3_FRAME_PUSH_PROMISE 0x05u
#define ZH3_FRAME_GOAWAY 0x07u
#define ZH3_FRAME_MAX_PUSH_ID 0x0du

/* RFC 9114 section 6.2 unidirectional stream types */
#define ZH3_STREAM_CONTROL 0x00u
#define ZH3_STREAM_PUSH 0x01u
#define ZH3_STREAM_QPACK_ENC 0x02u
#define ZH3_STREAM_QPACK_DEC 0x03u

/* RFC 9114 section 8.1 and RFC 9204 section 6 error codes */
#define ZH3_ERR_NO_ERROR 0x0100u
#define ZH3_ERR_GENERAL_PROTOCOL 0x0101u
#define ZH3_ERR_FRAME_UNEXPECTED 0x0105u
#define ZH3_ERR_FRAME_ERROR 0x0106u
#define ZH3_ERR_SETTINGS_ERROR 0x0109u
#define ZH3_ERR_MISSING_SETTINGS 0x010au
#define ZH3_ERR_MESSAGE_ERROR 0x010eu
#define ZH3_ERR_CLOSED_CRITICAL 0x0104u
#define ZH3_ERR_INTERNAL 0x0102u
#define ZH3_ERR_STREAM_CREATION 0x0103u
#define ZH3_ERR_EXCESSIVE_LOAD 0x0107u
#define ZH3_ERR_ID 0x0108u
#define ZH3_ERR_REQUEST_REJECTED 0x010bu
#define ZH3_ERR_REQUEST_CANCELLED 0x010cu
#define ZH3_ERR_REQUEST_INCOMPLETE 0x010du
#define ZH3_ERR_CONNECT 0x010fu
#define ZH3_ERR_VERSION_FALLBACK 0x0110u
#define ZH3_ERR_QPACK_DECOMPRESSION_FAILED 0x0200u

/* RFC 9114 section 7.2.4 setting identifiers used here */
#define ZH3_SETTING_QPACK_MAX_TABLE_CAPACITY 0x01u
#define ZH3_SETTING_MAX_FIELD_SECTION_SIZE 0x06u
#define ZH3_SETTING_QPACK_BLOCKED_STREAMS 0x07u

#define ZH3_STATIC_COUNT 99u /* RFC 9204 Appendix A: indices 0..98 */

struct zhttp3_field {
    const char *name;
    size_t name_len;
    const char *value;
    size_t value_len;
};

struct zhttp3_setting {
    uint64_t id;
    uint64_t value;
};

struct zhttp3_settings {
    int have_qpack_capacity, have_field_size, have_blocked;
    uint64_t qpack_max_table_capacity; /* default 0 */
    uint64_t max_field_section_size;   /* default unlimited */
    uint64_t qpack_blocked_streams;    /* default 0 */
};

struct zhttp3_ctrl {
    int got_settings; /* the first frame on the control stream must be SETTINGS */
};

/* Frame header: type and length, both varints (RFC 9114 section 7.1). */
int zhttp3_frame_put(uint8_t *out, size_t cap, uint64_t type, const uint8_t *payload, size_t len);
int zhttp3_frame_get(const uint8_t *in, size_t len, uint64_t *type, uint64_t *payload_len);

/* SETTINGS payload from a list of settings (each id is written once). */
int zhttp3_settings_put(uint8_t *out, size_t cap, const struct zhttp3_setting *set, size_t n);
int zhttp3_settings_parse(const uint8_t *payload, size_t len, struct zhttp3_settings *s);

/* Control-stream rules: the first frame must be SETTINGS (MISSING_SETTINGS);
 * a second SETTINGS, or DATA, HEADERS or PUSH_PROMISE, is FRAME_UNEXPECTED.
 * Other frame types, including unknown ones, are accepted. */
void zhttp3_ctrl_init(struct zhttp3_ctrl *c);
int zhttp3_ctrl_frame(struct zhttp3_ctrl *c, uint64_t type);

/* Frame types 0x02, 0x06, 0x08, 0x09 are HTTP/2 frames that HTTP/3 does not
 * have (RFC 9114 7.2.8, A.2.5).  Returns 1 for them.  Receipt of one is
 * H3_FRAME_UNEXPECTED on every stream, so request streams call this too. */
int zhttp3_frame_reserved_h2(uint64_t type);

/* Field section with Required Insert Count 0 and static references only.
 * Field names must be lowercase (RFC 9114 section 4.2): -ZD_EINVAL otherwise. */
int zhttp3_qpack_encode(uint8_t *out, size_t cap, const struct zhttp3_field *fields, size_t n);

/* Decodes a field section.  Names and values are copied into scratch, and the
 * fields point into it.  Returns 0, ZH3_ERR_QPACK_DECOMPRESSION_FAILED
 * (dynamic table reference, Required Insert Count != 0, malformed input,
 * uppercase name), or -ZD_ENOSPC when fields or scratch are full. */
int zhttp3_qpack_decode(const uint8_t *in, size_t len, struct zhttp3_field *fields,
                        size_t max_fields, size_t *count, uint8_t *scratch,
                        size_t scratch_cap);

#endif
