#ifndef ZEROOS_DESKTOP_ZQUIC_CONN_H
#define ZEROOS_DESKTOP_ZQUIC_CONN_H

/* QUIC client connection (RFC 9000 sections 7, 10, 13-14, RFC 9001 section 4).
 * Sans-IO: the caller moves datagrams and supplies the time in microseconds.
 * Nothing here reads a clock, opens sockets, or allocates; the caller owns the
 * zquic_conn (it is large, keep it static) and the ztls13_conn it drives.
 *
 * What it does:
 *   - Client handshake over CRYPTO frames: ClientHello in Initial packets,
 *     Handshake keys from ServerHello, client Finished in Handshake packets,
 *     1-RTT keys once TLS is CONNECTED.  Initial keys are discarded when the
 *     first Handshake packet is sent; Handshake keys when HANDSHAKE_DONE is
 *     received (RFC 9001 4.9).
 *   - Peer transport parameters: initial_max_data, the stream limits, and
 *     ack_delay_exponent are parsed from EncryptedExtensions.  Missing
 *     parameters take the RFC default of 0 (streams are blocked until the
 *     peer sends MAX_STREAM_DATA).
 *   - Streams: client-initiated bidi and uni streams (fixed pool, fixed send
 *     and receive buffers).  Flow control in both directions (MAX_DATA and
 *     MAX_STREAM_DATA), with window updates as the application reads.
 *   - ACKs for every ack-eliciting packet; loss detection by packet threshold
 *     and time threshold (zquic_loss); lost CRYPTO and STREAM ranges and
 *     flow-control updates are retransmitted.
 *   - CONNECTION_CLOSE from the peer moves the connection to CLOSED.
 *
 * What it does not do yet (listed so nothing is silently assumed):
 *   - Probe timeouts (PTO, zqc_timeout / zqc_on_timeout): the caller must
 *     poll zqc_timeout and call zqc_on_timeout at that time.  Each probe is a
 *     PING.  Persistent congestion is detected per loss sweep, which only
 *     approximates RFC 9002 7.6.2.
 *   - Congestion window (zquic_cc, NewReno) gates new CRYPTO and STREAM data.
 *     Pacing is not implemented.
 *   - Server role, 0-RTT, Retry, connection migration, key update.
 *   - PATH_CHALLENGE responses, NEW_CONNECTION_ID handling, stateless reset.
 *   - Transport-parameter validation beyond the values listed above.
 *   - Sending CONNECTION_CLOSE; a local error just moves the state to CLOSED.
 *   - Packets that arrive before their keys are dropped, not buffered.
 *
 * The caller must set the ztls13 client up (ztls13_client_init) and call
 * zqc_start() before anything else.  The local transport parameters are
 * opaque here; the caller must advertise initial_max_data of at least
 * ZQC_CONN_WINDOW and initial_max_stream_data of at least ZQC_STREAM_RX. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zquic.h>
#include <zeroos/desktop/zquic_ack.h>
#include <zeroos/desktop/zquic_cc.h>
#include <zeroos/desktop/zquic_crypto.h>
#include <zeroos/desktop/zquic_flow.h>
#include <zeroos/desktop/zquic_frame.h>
#include <zeroos/desktop/zquic_loss.h>
#include <zeroos/desktop/zquic_pkt.h>
#include <zeroos/desktop/ztls13.h>

#define ZQC_STREAMS 4u
#define ZQC_STREAM_TX 4096u        /* send buffer per stream, whole connection life */
#define ZQC_STREAM_RX ZQC_WINDOW   /* receive window per stream */
#define ZQC_CONN_WINDOW 16384u     /* connection receive window */
#define ZQC_CH_MAX 1024u           /* ClientHello (CRYPTO, Initial) */
#define ZQC_DGRAM_MAX 1400u        /* datagram size we build */
#define ZQC_INITIAL_MIN 1200u      /* client Initial datagrams (RFC 9000 14.1) */
#define ZQC_CHUNK 800u             /* payload bytes per CRYPTO or STREAM frame */
#define ZQC_MAX_ACK_DELAY_US 25000u /* RFC 9002 6.2.1 default max_ack_delay (25 ms) */

enum zqc_state {
    ZQC_IDLE = 0,
    ZQC_HANDSHAKE,
    ZQC_ESTABLISHED,
    ZQC_CLOSED
};

/* transport error codes used when closing (RFC 9000 20.1) */
#define ZQC_ERR_FLOW 0x03u
#define ZQC_ERR_STREAM_STATE 0x05u
#define ZQC_ERR_FINAL_SIZE 0x06u
#define ZQC_ERR_FRAME_ENCODING 0x07u
#define ZQC_ERR_TRANSPORT_PARAM 0x08u
#define ZQC_ERR_PROTOCOL 0x0au
#define ZQC_ERR_CRYPTO_BUFFER 0x0du

struct zqc_sent {
    uint64_t pn;
    uint8_t used;
    uint8_t eliciting;   /* ack-eliciting: carries anything but ACK/PADDING */
    uint8_t has_crypto;
    uint8_t has_stream;
    uint8_t s_fin;
    uint8_t has_max_data;
    uint8_t has_max_sd;
    uint64_t c_off;
    uint64_t s_off;
    uint64_t sd_id;
    uint32_t c_len;
    uint32_t s_len;
    uint32_t bytes;      /* datagram bytes, as counted by the loss tracker */
    uint64_t sent_us;
};

struct zqc_level {
    struct zquic_kspace ks;
    struct zquic_space loss;
    struct zquic_ack_tracker ack;
    struct zqc_sent sent[ZQUIC_INFLIGHT_MAX];
    int ack_pending;
};

struct zqc_cout {
    const uint8_t *buf;
    uint64_t len;
    uint64_t next;   /* first offset never sent */
    int lost;        /* [lo, hi) must be sent again */
    uint64_t lo, hi;
};

struct zqc_stream {
    uint64_t id;
    int used;
    uint8_t tx[ZQC_STREAM_TX];
    uint64_t tx_len;
    uint64_t tx_next;
    int tx_lost;
    uint64_t lost_lo, lost_hi;
    int fin_wanted;  /* the application closed the send side */
    int fin_pending; /* a frame carrying FIN must still go out */
    struct zquic_tx_credit txc;
    struct zquic_rx_credit rxc;
    struct zquic_crypto_rx rx; /* reassembly; rx.delivered is the read offset */
    int rx_fin;
    uint64_t rx_final;
    int upd_pending;
    uint64_t upd_limit;
};

struct zquic_conn {
    enum zqc_state state;
    struct ztls13_conn *tls;
    uint8_t dcid[ZQUIC_CID_MAX];
    size_t dcid_len;
    int server_cid_known;
    uint8_t scid[ZQUIC_CID_MAX];
    size_t scid_len;

    struct zqc_level lv[3]; /* Initial, Handshake, 1-RTT */
    struct zqc_cout co[2];  /* CRYPTO send state: Initial, Handshake */
    struct zquic_crypto_rx crx[2];
    uint8_t ch[ZQC_CH_MAX];
    size_t ch_len;
    uint8_t fin[ZTLS13_FIN_MAX];
    size_t fin_len;

    int hs_installed;
    int app_installed;
    int hs_done;
    int tp_parsed;
    uint64_t ack_delay_exp;
    uint64_t peer_sd_bidi_local;  /* streams the server opens */
    uint64_t peer_sd_bidi_remote; /* streams we open */
    uint64_t peer_sd_uni;         /* uni streams we open */
    struct zquic_rtt rtt;
    struct zquic_cc cc;       /* congestion window over all packets (RFC 9002 7) */
    uint32_t pto_count;       /* consecutive probe timeouts; reset by an ACK */
    int probe_pending;        /* a PING probe must go out */
    int probe_lvl;            /* level that carries the probe */

    struct zquic_tx_credit conn_tx;
    struct zquic_rx_credit conn_rx;
    uint64_t conn_read;
    int conn_upd_pending;
    uint64_t conn_upd_limit;

    struct zqc_stream streams[ZQC_STREAMS];

    int close_pending_error;
    uint64_t close_error;

    uint8_t scratch[ZQC_WINDOW];
};

/* Starts a client connection.  dcid is the random original Destination CID
 * (8..20 bytes, it keys the Initial secrets); scid is our Source CID.  tp is
 * our encoded transport parameters, sent in the ClientHello.  tls must be
 * initialised with ztls13_client_init and must not have sent anything yet. */
int zqc_start(struct zquic_conn *c, struct ztls13_conn *tls, const uint8_t *dcid, size_t dcid_len,
              const uint8_t *scid, size_t scid_len, const uint8_t *tp, uint32_t tp_len);

/* Processes one received datagram in place (header protection is removed from
 * buf).  Returns 0, or a negative ZD_E* code for a malformed datagram.  Bad
 * packets are dropped; protocol violations close the connection. */
int zqc_recv(struct zquic_conn *c, uint64_t now_us, uint8_t *buf, size_t len);

/* Builds one datagram into out (cap >= ZQC_DGRAM_MAX).  *n is 0 when there is
 * nothing to send.  Returns 0 or a negative ZD_E* code. */
int zqc_send(struct zquic_conn *c, uint64_t now_us, uint8_t *out, size_t cap, size_t *n);

/* Writes up to len bytes to a client-initiated stream (id from
 * zquic_stream_id_make with server = 0).  fin closes the send side, and is
 * only applied when all len bytes were accepted.  Returns the number of bytes
 * accepted (0 when the buffer is full), or a negative ZD_E* code: -ZD_ESTATE
 * before the 1-RTT keys exist, -ZD_ENOSPC when the stream pool is full,
 * -ZD_EINVAL for a server-initiated id. */
int zqc_stream_write(struct zquic_conn *c, uint64_t id, const uint8_t *data, size_t len, int fin);

/* Reads received stream data.  *fin is set when the final byte has been read.
 * Returns 0, -ZD_EINVAL, or -ZD_ENOENT when the stream is unknown. */
int zqc_stream_read(struct zquic_conn *c, uint64_t id, uint8_t *out, size_t cap, size_t *n,
                    int *fin);

enum zqc_state zqc_state(const struct zquic_conn *c);

/* Next probe timeout deadline in microseconds, or 0 when no ack-eliciting
 * packet is in flight (nothing to probe).  The earliest of the per-space
 * deadlines (RFC 9002 6.2.1); max_ack_delay applies to the 1-RTT space only. */
uint64_t zqc_timeout(const struct zquic_conn *c);

/* Call when the clock reaches zqc_timeout.  Returns 1 when a probe timeout
 * fired: the next zqc_send carries a PING probe (RFC 9002 6.2.4). */
int zqc_on_timeout(struct zquic_conn *c, uint64_t now_us);

/* Non-zero when the peer closed the connection; *code is its error code. */
int zqc_closed_by_peer(const struct zquic_conn *c, uint64_t *code);

#endif
