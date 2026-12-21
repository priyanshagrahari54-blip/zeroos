#ifndef ZEROOS_DESKTOP_ZQUIC_FRAME_H
#define ZEROOS_DESKTOP_ZQUIC_FRAME_H

/* QUIC version 1 frame encoding and decoding (RFC 9000 section 19).  Every
 * frame type defined by RFC 9000 is supported.  Frames are decoded one at a
 * time from a decrypted packet payload; byte fields point into the caller's
 * buffer and are valid only while that buffer is.
 *
 * Validation follows the RFC: malformed encodings, ranges that run past the
 * payload, impossible ACK ranges, out-of-range connection ID lengths and
 * unknown frame types are all rejected with -ZD_EINVAL.  Packet-level rules
 * (which frame may appear at which encryption level) are the caller's job. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zquic.h>

#define ZQUIC_ACK_RANGES_MAX 64u
#define ZQUIC_TOKEN_LEN 16u     /* stateless reset token */
#define ZQUIC_CID_MAX_FRAME 20u /* connection IDs in NEW_CONNECTION_ID */

enum zquic_frame_type {
    ZQF_PADDING = 0x00,
    ZQF_PING = 0x01,
    ZQF_ACK = 0x02,
    ZQF_ACK_ECN = 0x03,
    ZQF_RESET_STREAM = 0x04,
    ZQF_STOP_SENDING = 0x05,
    ZQF_CRYPTO = 0x06,
    ZQF_NEW_TOKEN = 0x07,
    ZQF_STREAM = 0x08, /* 0x08..0x0f: OFF 0x04, LEN 0x02, FIN 0x01 */
    ZQF_MAX_DATA = 0x10,
    ZQF_MAX_STREAM_DATA = 0x11,
    ZQF_MAX_STREAMS_BIDI = 0x12,
    ZQF_MAX_STREAMS_UNI = 0x13,
    ZQF_DATA_BLOCKED = 0x14,
    ZQF_STREAM_DATA_BLOCKED = 0x15,
    ZQF_STREAMS_BLOCKED_BIDI = 0x16,
    ZQF_STREAMS_BLOCKED_UNI = 0x17,
    ZQF_NEW_CONNECTION_ID = 0x18,
    ZQF_RETIRE_CONNECTION_ID = 0x19,
    ZQF_PATH_CHALLENGE = 0x1a,
    ZQF_PATH_RESPONSE = 0x1b,
    ZQF_CONNECTION_CLOSE_TRANSPORT = 0x1c,
    ZQF_CONNECTION_CLOSE_APP = 0x1d,
    ZQF_HANDSHAKE_DONE = 0x1e,
};

struct zquic_ack_range {
    uint64_t gap;    /* unacknowledged packets below the previous range */
    uint64_t length; /* acknowledged packets in this range, minus one */
};

struct zquic_frame {
    uint64_t type;   /* a zquic_frame_type value; STREAM is 0x08 with flags folded in */
    union {
        struct {
            uint64_t largest, delay, first_range;
            uint32_t range_count;
            struct zquic_ack_range ranges[ZQUIC_ACK_RANGES_MAX];
            int has_ecn;
            uint64_t ect0, ect1, ecn_ce;
        } ack;
        struct { uint64_t stream, error, final_size; } reset;
        struct { uint64_t stream, error; } stop;
        struct { uint64_t offset; const uint8_t *data; size_t len; } crypto;
        struct { const uint8_t *token; size_t len; } new_token;
        struct {
            uint64_t stream, offset;
            const uint8_t *data;
            size_t len;
            int fin;
        } stream;
        struct { uint64_t value; } max_data;
        struct { uint64_t stream, value; } max_stream_data;
        struct { uint64_t value; int bidi; } max_streams;
        struct { uint64_t value; } data_blocked;
        struct { uint64_t stream, value; } stream_data_blocked;
        struct { uint64_t value; int bidi; } streams_blocked;
        struct {
            uint64_t seq, retire_prior;
            uint8_t cid_len;
            uint8_t cid[ZQUIC_CID_MAX_FRAME];
            uint8_t token[ZQUIC_TOKEN_LEN];
        } new_cid;
        struct { uint64_t seq; } retire_cid;
        struct { uint8_t data[8]; } path;
        struct {
            uint64_t error;
            uint64_t frame_type; /* transport close only */
            const uint8_t *reason;
            size_t reason_len;
        } close;
    } u;
};

/* Decodes one frame at buf[0..len).  Returns the number of bytes consumed
 * (PADDING is one byte per frame), or -ZD_EINVAL. */
int zquic_frame_parse(const uint8_t *buf, size_t len, struct zquic_frame *f);

/* Encodes f into out[0..cap).  Returns the number of bytes written, -ZD_EINVAL
 * for an invalid frame, or -ZD_EOVERFLOW when cap is too small.  STREAM frames
 * always carry explicit OFF and LEN fields. */
int zquic_frame_write(uint8_t *out, size_t cap, const struct zquic_frame *f);

#endif
