#ifndef ZEROOS_DESKTOP_ZHTTP2_H
#define ZEROOS_DESKTOP_ZHTTP2_H

/* HTTP/2 framing layer (RFC 7540 sections 3-6).  Transport-free: parses and
 * validates frame headers and payload rules, tracks SETTINGS, flow-control
 * windows and CONTINUATION sequences.  The connection/stream state machine
 * that drives these checks over TLS is not part of this module.
 *
 * Error mapping (every failure is fatal to the connection in HTTP/2):
 *   -ZD_EINVAL    PROTOCOL_ERROR
 *   -ZD_EOVERFLOW FRAME_SIZE_ERROR (frame longer than SETTINGS_MAX_FRAME_SIZE)
 *   -ZD_EPERM     FLOW_CONTROL_ERROR
 */

#include <zeroos/desktop/common.h>

#define ZHTTP2_HEADER_LEN 9
#define ZHTTP2_PREFACE_LEN 24
#define ZHTTP2_DEFAULT_MAX_FRAME 16384u
#define ZHTTP2_MAX_FRAME_LIMIT 16777215u /* 2^24 - 1 */
#define ZHTTP2_WINDOW_MAX 2147483647 /* 2^31 - 1 */
#define ZHTTP2_MAX_CONTINUATIONS 4   /* CONTINUATION flood guard (policy) */

#define ZHTTP2_T_DATA 0x0
#define ZHTTP2_T_HEADERS 0x1
#define ZHTTP2_T_PRIORITY 0x2
#define ZHTTP2_T_RST_STREAM 0x3
#define ZHTTP2_T_SETTINGS 0x4
#define ZHTTP2_T_PUSH_PROMISE 0x5
#define ZHTTP2_T_PING 0x6
#define ZHTTP2_T_GOAWAY 0x7
#define ZHTTP2_T_WINDOW_UPDATE 0x8
#define ZHTTP2_T_CONTINUATION 0x9

#define ZHTTP2_F_ACK 0x1
#define ZHTTP2_F_END_STREAM 0x1
#define ZHTTP2_F_END_HEADERS 0x4
#define ZHTTP2_F_PADDED 0x8
#define ZHTTP2_F_PRIORITY 0x20

#define ZHTTP2_S_HEADER_TABLE_SIZE 0x1
#define ZHTTP2_S_ENABLE_PUSH 0x2
#define ZHTTP2_S_MAX_CONCURRENT 0x3
#define ZHTTP2_S_INITIAL_WINDOW 0x4
#define ZHTTP2_S_MAX_FRAME_SIZE 0x5
#define ZHTTP2_S_MAX_HEADER_LIST 0x6

extern const uint8_t zhttp2_preface[ZHTTP2_PREFACE_LEN];

struct zhttp2_frame {
    uint32_t len;
    uint8_t type;
    uint8_t flags;
    uint32_t stream; /* reserved bit already masked off */
};

struct zhttp2_settings {
    uint32_t header_table_size;
    uint32_t enable_push;
    uint32_t max_concurrent;
    uint32_t initial_window;
    uint32_t max_frame;
    uint32_t max_header_list;
};

struct zhttp2_window {
    int64_t value;
};

struct zhttp2_cont_guard {
    int active;      /* a header block is open, waiting for END_HEADERS */
    uint32_t stream; /* stream that owns the open header block */
    uint32_t count;  /* CONTINUATION frames seen for it */
};

void zhttp2_settings_default(struct zhttp2_settings *s);

/* Reads the 9-byte frame header. Rejects lengths above max_frame. */
int zhttp2_parse_frame_header(const uint8_t *p, uint32_t avail, uint32_t max_frame,
                              struct zhttp2_frame *f);
int zhttp2_write_frame_header(uint8_t out[ZHTTP2_HEADER_LEN], uint32_t len,
                              uint8_t type, uint8_t flags, uint32_t stream);

/* Per-type rules from RFC 7540 section 6 (payload length and stream id). */
int zhttp2_check_frame_rules(const struct zhttp2_frame *f);

/* Applies a SETTINGS payload to s, validating each parameter (section 6.5.2).
 * Unknown identifiers are ignored. */
int zhttp2_apply_settings(struct zhttp2_settings *s, const uint8_t *payload, uint32_t len);

int zhttp2_window_credit(struct zhttp2_window *w, uint32_t inc);
int zhttp2_window_consume(struct zhttp2_window *w, uint32_t n);

/* Tracks header-block sequences: HEADERS without END_HEADERS must be followed
 * only by CONTINUATION frames on the same stream, at most
 * ZHTTP2_MAX_CONTINUATIONS of them. Call once per received frame. */
int zhttp2_cont_step(struct zhttp2_cont_guard *g, const struct zhttp2_frame *f);

#endif
