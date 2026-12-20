#ifndef ZEROOS_DESKTOP_ZH2CONN_H
#define ZEROOS_DESKTOP_ZH2CONN_H

/* HTTP/2 client connection and stream state machine (RFC 7540 sections 3.5,
 * 5.1, 6.x, 8.1), sans-IO.  Builds on zhttp2 (framing) and zhpack (HPACK).
 *
 *   zh2c_init(&c);                          zero-cost: no heap, ~30 KB static
 *   zh2c_start(&c, out, cap, &n);           preface + our SETTINGS
 *   zh2c_open_request(&c, hdrs, n, end, out, cap, &len, &stream);
 *   zh2c_send_data(&c, stream, p, len, end, out, cap, &consumed, &len);
 *   per received frame (exactly 9+len bytes):
 *       rc = zh2c_input(&c, frame, flen, out, cap, &len, &ev);
 *   zh2c_release(&c, stream, n, out, cap, &len)     app consumed n DATA bytes
 *
 * Each input frame yields at most one event.  Connection errors (rc < 0 and
 * zh2c_state() == ZH2C_FAILED) carry a GOAWAY in out[0..*out_len): send it,
 * then close.  Stream errors become RST_STREAM in out and do not fail the
 * connection.  Server push is disabled (ENABLE_PUSH=0): any PUSH_PROMISE is a
 * protocol error.  Events that carry headers point into the connection and
 * are valid until the next zh2c_input call. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zhttp2.h>
#include <zeroos/desktop/zhpack.h>

#define ZH2C_MAX_STREAMS 8
#define ZH2C_HDR_MAX 8192    /* assembled header block limit (inbound and outbound) */
#define ZH2C_OUT_MIN 64      /* output buffers smaller than this are refused */

/* RFC 7540 section 7 error codes used here */
#define ZH2C_E_NO_ERROR 0x0
#define ZH2C_E_PROTOCOL 0x1
#define ZH2C_E_INTERNAL 0x2
#define ZH2C_E_FLOW 0x3
#define ZH2C_E_STREAM_CLOSED 0x5
#define ZH2C_E_FRAME_SIZE 0x6
#define ZH2C_E_COMPRESSION 0x9
#define ZH2C_E_CALM 0xb

enum zh2c_state {
    ZH2C_NEW = 0,
    ZH2C_READY,
    ZH2C_GOAWAY_RECV, /* server is draining: no new streams */
    ZH2C_FAILED
};

enum zh2c_sstate {
    ZH2C_S_IDLE = 0,
    ZH2C_S_OPEN,
    ZH2C_S_HALF_LOCAL,  /* we sent END_STREAM */
    ZH2C_S_HALF_REMOTE, /* server sent END_STREAM */
    ZH2C_S_CLOSED
};

enum zh2c_event_type {
    ZH2C_EV_NONE = 0,
    ZH2C_EV_HEADERS,
    ZH2C_EV_DATA,
    ZH2C_EV_RST,
    ZH2C_EV_GOAWAY
};

struct zh2c_hdr {
    const uint8_t *name;
    uint32_t name_len;
    const uint8_t *value;
    uint32_t value_len;
};

struct zh2c_event {
    uint8_t type;       /* enum zh2c_event_type */
    uint8_t end_stream; /* the frame carried END_STREAM */
    uint32_t stream;
    const uint8_t *data; /* DATA payload (padding removed) */
    uint32_t len;
    const struct zhpack_out *headers; /* decoded HEADERS block */
    uint32_t code;      /* RST_STREAM / GOAWAY error code */
};

struct zh2c_stream {
    uint32_t id;      /* 0 = free slot */
    uint8_t state;    /* enum zh2c_sstate */
    int64_t send_win; /* peer's receive window for this stream */
    int64_t recv_win; /* our receive window, restored by zh2c_release */
};

struct zh2c_conn {
    uint8_t state;    /* enum zh2c_state */
    uint32_t err;     /* error code of the GOAWAY that failed the connection */
    int got_settings; /* the peer's first frame was a SETTINGS */
    struct zhttp2_settings local; /* what we advertise */
    struct zhttp2_settings peer;  /* what the server advertised */
    struct zhttp2_window conn_send;
    struct zhttp2_window conn_recv;
    struct zhttp2_cont_guard cont;
    uint32_t next_id;           /* next client stream id (odd) */
    struct zh2c_stream streams[ZH2C_MAX_STREAMS];
    uint8_t hblk[ZH2C_HDR_MAX]; /* inbound header block being assembled */
    uint32_t hblk_len;
    uint32_t hblk_stream;
    int hblk_end_stream;
    uint8_t enc[ZH2C_HDR_MAX]; /* outbound header block */
    struct zhpack_dec dec;
    struct zhpack_out hdrs;
};

int zh2c_init(struct zh2c_conn *c);
int zh2c_start(struct zh2c_conn *c, uint8_t *out, uint32_t cap, uint32_t *out_len);
int zh2c_state(const struct zh2c_conn *c);

int zh2c_open_request(struct zh2c_conn *c, const struct zh2c_hdr *hdrs, uint32_t n, int end_stream,
                      uint8_t *out, uint32_t cap, uint32_t *out_len, uint32_t *stream);

/* Sends as much of data as the windows allow, in frames of at most the peer's
 * max frame size.  *consumed reports the payload bytes emitted; a short count
 * means wait for WINDOW_UPDATE and retry with the rest. */
int zh2c_send_data(struct zh2c_conn *c, uint32_t stream, const uint8_t *data, uint32_t len, int end_stream,
                   uint8_t *out, uint32_t cap, uint32_t *consumed, uint32_t *out_len);

int zh2c_input(struct zh2c_conn *c, const uint8_t *frame, uint32_t len, uint8_t *out, uint32_t cap,
               uint32_t *out_len, struct zh2c_event *ev);

/* The application has consumed n DATA bytes on stream: returns the credit to
 * the server as WINDOW_UPDATE frames for the connection and the stream. */
int zh2c_release(struct zh2c_conn *c, uint32_t stream, uint32_t n, uint8_t *out, uint32_t cap,
                 uint32_t *out_len);

#endif
