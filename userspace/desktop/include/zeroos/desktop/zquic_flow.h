#ifndef ZEROOS_DESKTOP_ZQUIC_FLOW_H
#define ZEROOS_DESKTOP_ZQUIC_FLOW_H

/* QUIC stream identifiers, flow control and stream states (RFC 9000 sections
 * 2.1, 3, 4).  Pure bookkeeping: no I/O, no clock, no heap.  The connection
 * uses one tx/rx pair for the connection and one per stream; the caller
 * decides what to send (MAX_DATA, MAX_STREAM_DATA, DATA_BLOCKED, ...).
 *
 * Errors use the transport error meanings: -ZD_EOVERFLOW is
 * FLOW_CONTROL_ERROR or FINAL_SIZE_ERROR, -ZD_EAGAIN is "blocked by peer
 * credit", -ZD_ESTATE is an illegal stream state event. */

#include <zeroos/desktop/common.h>

#define ZQUIC_STREAM_ID_MAX ((((uint64_t)1) << 62) - 1)

/* Stream id: bit 0 is the initiator (0 client, 1 server), bit 1 is 1 for
 * unidirectional (RFC 9000 section 2.1). */
#define ZQUIC_STREAM_SERVER 1u
#define ZQUIC_STREAM_UNI 2u

/* Builds stream id number `index` (0-based) of the given kind.  Returns 0 and
 * sets *id, or -ZD_EOVERFLOW when the id would exceed 2^62-1. */
int zquic_stream_id_make(uint64_t index, int server, int uni, uint64_t *id);
int zquic_stream_is_server(uint64_t id);
int zquic_stream_is_uni(uint64_t id);

/* Send credit granted by the peer (MAX_DATA or MAX_STREAM_DATA). */
struct zquic_tx_credit {
    uint64_t limit; /* highest offset we may send up to */
    uint64_t sent;  /* highest offset sent so far */
    int blocked;    /* a send was refused at the current limit */
};

void zquic_tx_credit_init(struct zquic_tx_credit *t, uint64_t limit);
/* Sends n more bytes (the offset grows by n).  -ZD_EAGAIN, with blocked set,
 * when the credit does not cover n. */
int zquic_tx_consume(struct zquic_tx_credit *t, uint64_t n);
/* Applies a peer limit.  A lower limit is ignored (RFC 9000 4.1).  Returns 1
 * when the limit grew, 0 otherwise. */
int zquic_tx_raise(struct zquic_tx_credit *t, uint64_t limit);

/* Receive window we advertise, for one connection or one stream. */
struct zquic_rx_credit {
    uint64_t window;    /* size of the window we keep open */
    uint64_t limit;     /* highest offset the peer may send up to */
    uint64_t highest;   /* highest offset received */
    uint64_t consumed;  /* bytes the application has read */
};

void zquic_rx_credit_init(struct zquic_rx_credit *r, uint64_t window);
/* Records data up to end (exclusive).  -ZD_EOVERFLOW (FLOW_CONTROL_ERROR)
 * when end passes the advertised limit. */
int zquic_rx_on_data(struct zquic_rx_credit *r, uint64_t end);
/* The application read up to total bytes.  When half the window has been
 * used, the limit moves up: returns 1 and sets *new_limit to send in
 * MAX_DATA / MAX_STREAM_DATA.  Returns 0 otherwise. */
int zquic_rx_on_read(struct zquic_rx_credit *r, uint64_t total, uint64_t *new_limit);

/* Sending stream states (RFC 9000 section 3.1). */
enum zquic_send_state {
    ZQS_READY = 0,
    ZQS_SEND,
    ZQS_DATA_SENT,
    ZQS_DATA_RECVD,
    ZQS_RESET_SENT,
    ZQS_RESET_RECVD
};

/* Receiving stream states (RFC 9000 section 3.2). */
enum zquic_recv_state {
    ZQR_RECV = 0,
    ZQR_SIZE_KNOWN,
    ZQR_DATA_RECVD,
    ZQR_DATA_READ,
    ZQR_RESET_RECVD,
    ZQR_RESET_READ
};

struct zquic_send_stream {
    enum zquic_send_state state;
};

struct zquic_recv_stream {
    enum zquic_recv_state state;
    int final_known;
    uint64_t final_size;
    uint64_t highest; /* highest offset received */
};

void zquic_send_init(struct zquic_send_stream *s);
int zquic_send_data(struct zquic_send_stream *s);    /* READY -> SEND */
int zquic_send_fin(struct zquic_send_stream *s);     /* SEND -> DATA_SENT */
int zquic_send_acked(struct zquic_send_stream *s);   /* DATA_SENT -> DATA_RECVD */
int zquic_send_reset(struct zquic_send_stream *s);   /* READY/SEND -> RESET_SENT */
int zquic_send_reset_acked(struct zquic_send_stream *s); /* RESET_SENT -> RESET_RECVD */

void zquic_recv_init(struct zquic_recv_stream *s);
/* Data up to end arrived.  -ZD_EOVERFLOW (FINAL_SIZE_ERROR) when it passes a
 * known final size. */
int zquic_recv_data(struct zquic_recv_stream *s, uint64_t end);
/* FIN with final size.  -ZD_EOVERFLOW when it conflicts with data already seen
 * or with an earlier final size; -ZD_ESTATE after a reset. */
int zquic_recv_fin(struct zquic_recv_stream *s, uint64_t final_size);
int zquic_recv_all_data(struct zquic_recv_stream *s); /* SIZE_KNOWN -> DATA_RECVD (all bytes in) */
int zquic_recv_read_all(struct zquic_recv_stream *s); /* DATA_RECVD -> DATA_READ */
int zquic_recv_reset(struct zquic_recv_stream *s);    /* RECV/SIZE_KNOWN -> RESET_RECVD */
int zquic_recv_reset_read(struct zquic_recv_stream *s); /* RESET_RECVD -> RESET_READ */

#endif
