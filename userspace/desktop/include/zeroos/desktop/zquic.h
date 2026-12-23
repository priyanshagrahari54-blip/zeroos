/* zquic — QUIC v1 transport (RFC 9000/9001/9002), freestanding C11.
 *
 * Scope: packet/header codec, packet protection (header protection +
 * AES-128-GCM), frames, loss recovery (RFC 9002 with NewReno §B.1),
 * streams with flow control and out-of-order reassembly, connection IDs,
 * and TLS handshake integration through ztls_io (CRYPTO streams).
 * UDP sockets are the host's job; packets are byte buffers here.
 *
 * RAM budget (fixed pools, zero heap):
 *   struct zquic_conn: streams 32 x 32KB recv + 32KB send  = 2 MB
 *   CRYPTO reassembly 3 spaces x 20KB (mirrors ZTLS13_HS_MAX) = 60KB
 *   sent-packet ring 256 x 24B, ACK ranges 16 per space.
 *   Total ~ 2.2MB per connection (G560: max 2 connections documented).
 *
 * All time-dependent functions take now_ms as a parameter. */

#ifndef ZEROOS_DESKTOP_ZQUIC_H
#define ZEROOS_DESKTOP_ZQUIC_H

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zaes.h>
#include <zeroos/desktop/zaes_gcm.h>
#include <zeroos/desktop/ztls13.h>

#define ZQUIC_VERSION_1       0x00000001u
#define ZQUIC_MAX_CID         20u
#define ZQUIC_MAX_TOKEN       256u
#define ZQUIC_SENT_PKTS       256u
#define ZQUIC_STREAMS         32u
#define ZQUIC_STREAM_BUF      (32u * 1024u) /* per-stream recv + send ring */
#define ZQUIC_CRYPTO_BUF      (20u * 1024u) /* CRYPTO stream reassembly */
#define ZQUIC_ACK_RANGES      16u
#define ZQUIC_MAX_SEGS        8u   /* out-of-order segments tracked/stream */
#define ZQUIC_MAX_FRAME       1280u
#define ZQUIC_MIN_INITIAL     1200u /* datagram size floor for Initial */

/* packet types (long header, RFC 9000 §17.2) */
#define ZQUIC_PKT_INITIAL     0
#define ZQUIC_PKT_0RTT        1
#define ZQUIC_PKT_HANDSHAKE   2
#define ZQUIC_PKT_RETRY       3
#define ZQUIC_PKT_SHORT       4   /* 1-RTT */

/* packet number spaces */
#define ZQUIC_SPACE_INITIAL   0
#define ZQUIC_SPACE_HANDSHAKE 1
#define ZQUIC_SPACE_APP       2
#define ZQUIC_SPACES          3

/* frame types (RFC 9000 §12.4) */
#define ZQUIC_FT_PADDING          0x00u
#define ZQUIC_FT_PING             0x01u
#define ZQUIC_FT_ACK              0x02u
#define ZQUIC_FT_ACK_ECN          0x03u
#define ZQUIC_FT_RESET_STREAM     0x04u
#define ZQUIC_FT_STOP_SENDING     0x05u
#define ZQUIC_FT_CRYPTO           0x06u
#define ZQUIC_FT_NEW_TOKEN        0x07u
#define ZQUIC_FT_STREAM           0x08u /* 0x08..0x0f */
#define ZQUIC_FT_MAX_DATA         0x10u
#define ZQUIC_FT_MAX_STREAM_DATA  0x11u
#define ZQUIC_FT_MAX_STREAMS_BIDI 0x12u
#define ZQUIC_FT_MAX_STREAMS_UNI  0x13u
#define ZQUIC_FT_DATA_BLOCKED     0x14u
#define ZQUIC_FT_STREAM_DATA_BLOCKED 0x15u
#define ZQUIC_FT_STREAMS_BLOCKED_BIDI 0x16u
#define ZQUIC_FT_STREAMS_BLOCKED_UNI  0x17u
#define ZQUIC_FT_NEW_CONNECTION_ID 0x18u
#define ZQUIC_FT_RETIRE_CONNECTION_ID 0x19u
#define ZQUIC_FT_PATH_CHALLENGE   0x1au
#define ZQUIC_FT_PATH_RESPONSE    0x1bu
#define ZQUIC_FT_CONNECTION_CLOSE 0x1cu
#define ZQUIC_FT_CONNECTION_CLOSE_APP 0x1du
#define ZQUIC_FT_HANDSHAKE_DONE   0x1eu

/* transport error codes (subset, RFC 9000 §20) */
#define ZQUIC_ERR_NONE            0x00u
#define ZQUIC_ERR_INTERNAL        0x01u
#define ZQUIC_ERR_PROTOCOL_VIOLATION 0x0au
#define ZQUIC_ERR_FRAME_ENCODING  0x07u
#define ZQUIC_ERR_FLOW_CONTROL    0x03u
#define ZQUIC_ERR_STREAM_LIMIT    0x04u
#define ZQUIC_ERR_STREAM_STATE    0x05u
#define ZQUIC_ERR_FINAL_SIZE      0x06u

/* ---- varint codec (RFC 9000 §16) ---- */
uint32_t zquic_varint_len(uint64_t v);
/* Returns bytes written, 0 if cap too small or v out of range. */
uint32_t zquic_put_varint(uint8_t *p, uint32_t cap, uint64_t v);
/* Bounds-checked read; -ZD_EINVAL on truncation/empty, -ZD_EOVERFLOW on
 * a non-minimal encoding.  *used is set only on success. */
int zquic_get_varint(const uint8_t *p, uint32_t len, uint64_t *v,
                     uint32_t *used);

/* ---- keys + packet protection (RFC 9001) ---- */
struct zquic_keys {
    struct zaes_key key, hp;
    uint8_t iv[12];
};

/* Initial secrets from the destination CID (v1 salt, RFC 9001 §5.2). */
void zquic_initial_secrets(const uint8_t *dcid, uint32_t dlen,
                           uint8_t client_secret[32], uint8_t server_secret[32]);
/* key/iv/hp from a traffic secret (labels "quic key/iv/hp"). */
void zquic_keys_derive(struct zquic_keys *k, const uint8_t secret[32]);

/* Decodes a truncated packet number (RFC 9000 A.3). */
uint64_t zquic_decode_pn(uint64_t largest_received, uint32_t truncated,
                         uint32_t pn_len);

/* Header protection + AEAD seal, in place.  pn_off = offset of the packet
 * number field, pn_len 1..4, pn the plaintext packet number.  `hdr_len` is
 * pn_off + pn_len (the AAD length / payload start).  Returns 0 or -ZD_E*. */
int zquic_protect(uint8_t *pkt, uint32_t len, uint32_t pn_off, uint32_t pn_len,
                  uint64_t pn, const struct zquic_keys *k);
/* Reverse.  On success writes the plaintext payload length minus the tag
 * position: payload starts at pn_off + pn_len and has *payload_len bytes. */
int zquic_unprotect(uint8_t *pkt, uint32_t len, uint32_t pn_off,
                    uint64_t largest_received, const struct zquic_keys *k,
                    uint64_t *pn, uint32_t *payload_len);
/* Derive the client Initial keys from the peer's DCID and decrypt one
 * Initial packet in place (header protection removed, AEAD opened).
 * On success pn and payload_len are set as in zquic_unprotect and the
 * plaintext payload starts at hdr.pn_off + hdr.pn_len. */
int zquic_initial_decrypt(uint8_t *pkt, uint32_t len,
                          const uint8_t *dcid, uint32_t dlen,
                          uint64_t largest_received, uint64_t *pn,
                          uint32_t *payload_len);

/* ---- packet headers (RFC 9000 §17) ---- */
struct zquic_hdr {
    int type;                    /* ZQUIC_PKT_* */
    uint32_t version;            /* 0 = version negotiation */
    uint8_t dcid[ZQUIC_MAX_CID], dcid_len;
    uint8_t scid[ZQUIC_MAX_CID], scid_len;
    const uint8_t *token;        /* points into the packet */
    uint32_t token_len;
    uint32_t pn_off, pn_len;     /* packet number field: offset + size 1..4 */
    uint64_t length;             /* long header length varint (pn+payload+tag) */
};
/* Parses a packet header (protected or not; pn bytes are not decoded).
 * Returns the header length (pn_off + pn_len), or -ZD_E*. */
int zquic_parse_hdr(const uint8_t *pkt, uint32_t len,
                    uint32_t short_dcid_len, struct zquic_hdr *h);

/* Builds an unprotected Initial packet (caller pads + protects after).
 * Returns total length or -ZD_E*. */
uint32_t zquic_build_initial(uint8_t *out, uint32_t cap,
                             const uint8_t *dcid, uint32_t dlen,
                             const uint8_t *scid, uint32_t slen,
                             const uint8_t *token, uint32_t tlen,
                             uint64_t pn, uint32_t pn_len,
                             const uint8_t *payload, uint32_t plen);
/* Builds an unprotected short-header (1-RTT) packet. */
uint32_t zquic_build_short(uint8_t *out, uint32_t cap, const uint8_t *dcid,
                           uint32_t dlen, uint64_t pn, uint32_t pn_len,
                           int key_phase, const uint8_t *payload,
                           uint32_t plen);

/* ---- frames (RFC 9000 §12-19) ---- */
struct zquic_frame {
    uint8_t type;
    /* ACK */
    uint64_t largest, ack_delay, first_range;
    uint64_t ranges[ZQUIC_ACK_RANGES][2]; /* gap, range len after first */
    uint32_t range_count;
    /* CRYPTO / STREAM */
    uint64_t offset, len;
    const uint8_t *data;         /* points into the packet */
    uint64_t stream_id;
    int fin, has_len;            /* STREAM: FIN bit, length present */
    /* common */
    uint64_t a, b, c;            /* type-specific: max_data / error codes */
};
/* Parses one frame; returns 0 or -ZD_E*.  *used advances past the frame.
 * Unknown/reserved frame types return -ZD_EINVAL (FRAME_ENCODING_ERROR). */
int zquic_frame_parse(const uint8_t *p, uint32_t len, struct zquic_frame *f,
                      uint32_t *used);

/* Serializers (return bytes written or 0 on cap too small). */
uint32_t zquic_frame_write_ack(uint8_t *p, uint32_t cap,
                               const struct zquic_frame *f);
uint32_t zquic_frame_write_crypto(uint8_t *p, uint32_t cap, uint64_t offset,
                                  const uint8_t *data, uint32_t dlen);
uint32_t zquic_frame_write_stream(uint8_t *p, uint32_t cap, uint64_t sid,
                                  uint64_t offset, const uint8_t *data,
                                  uint32_t dlen, int fin);
uint32_t zquic_frame_write_padding(uint8_t *p, uint32_t cap, uint32_t n);
uint32_t zquic_frame_write_ping(uint8_t *p, uint32_t cap);

/* ---- ACK tracking (received packet numbers per space) ---- */
struct zquic_recv_pns {
    uint64_t largest;
    uint64_t ranges[ZQUIC_ACK_RANGES][2]; /* [0]=start pn, [1]=end pn */
    uint32_t range_count;
    uint8_t any;
};
void zquic_recv_pns_init(struct zquic_recv_pns *r);
/* Records a received packet number (bounded range list). */
void zquic_recv_pns_add(struct zquic_recv_pns *r, uint64_t pn);
/* Builds an ACK frame describing the received set.  Returns bytes or 0. */
uint32_t zquic_recv_pns_write_ack(const struct zquic_recv_pns *r,
                                  uint8_t *p, uint32_t cap,
                                  uint64_t ack_delay);

/* ---- loss recovery (RFC 9002) ---- */
struct zquic_sent_pkt {
    uint64_t pn;
    uint32_t size;
    uint64_t sent_ms;
    uint8_t ack_eliciting, in_flight;
};
struct zquic_recovery {
    struct zquic_sent_pkt sent[ZQUIC_SENT_PKTS];
    uint32_t sent_head, sent_count;
    uint64_t largest_acked;      /* per space; UINT64_MAX = none yet */
    uint64_t largest_acked_sent_ms; /* send time of the largest acked */
    uint64_t latest_rtt_us, min_rtt_us, smoothed_rtt_us, rttvar_us;
    uint64_t pto_count;
    uint64_t bytes_in_flight, cwnd, ssthresh;
    uint64_t lost_bytes;         /* total bytes declared lost */
};
void zquic_rec_init(struct zquic_recovery *r);
void zquic_rec_on_sent(struct zquic_recovery *r, uint64_t pn, uint32_t size,
                       uint64_t now_ms, int ack_eliciting);
/* Processes an ACK frame: updates RTT (when largest newly acked), frees
 * acked packets, runs the time-threshold loss detector and NewReno.
 * newly_acked receives the count of packets newly acknowledged. */
int zquic_rec_on_ack(struct zquic_recovery *r, uint64_t largest,
                     uint64_t ack_delay_us, const uint64_t *starts,
                     const uint64_t *ends, uint32_t nrange, uint64_t now_ms,
                     uint32_t *newly_acked);
/* Declares lost all sent packets older than the time threshold
 * (9/8 x max(latest, smoothed) after the largest acked).  Fills
 * lost_pns[0..*nlost) and shrinks in-flight.  Hard cap 64 per call. */
int zquic_rec_detect_loss(struct zquic_recovery *r, uint64_t now_ms,
                          uint64_t *lost_pns, uint32_t *nlost);
/* Next PTO deadline in ms (0 = none), RFC 9002 §6.2.1. */
uint64_t zquic_rec_pto(const struct zquic_recovery *r, uint64_t now_ms,
                       uint64_t max_ack_delay_ms);
/* Send time of `pn` if still in the sent ring (0 = gone). */
uint64_t zquic_rec_sent_time(const struct zquic_recovery *r, uint64_t pn);
/* Applies an RTT sample (RFC 9002 §5). */
void zquic_rec_note_rtt(struct zquic_recovery *r, uint64_t sent_ms,
                        uint64_t now_ms, uint64_t ack_delay_us);

/* ---- streams ---- */
struct zquic_stream {
    uint8_t used, fin_recv, fin_sent, reset_recv, reset_sent;
    uint64_t final_size;         /* from FIN or RESET; UINT64_MAX = unknown */
    /* recv: linear reassembly of the first ZQUIC_STREAM_BUF bytes */
    uint8_t recv_buf[ZQUIC_STREAM_BUF];
    uint64_t recv_contig;        /* contiguous bytes readable from 0 */
    uint64_t recv_high;          /* highest offset received + 1 */
    uint64_t seg_off[ZQUIC_MAX_SEGS], seg_len[ZQUIC_MAX_SEGS];
    uint32_t seg_count;
    uint64_t read_off;           /* application cursor */
    /* send */
    uint8_t send_buf[ZQUIC_STREAM_BUF];
    uint64_t send_len, send_off; /* buffered bytes / bytes put on wire */
    int send_fin;
    /* flow control */
    uint64_t max_stream_data;
};
int zquic_stream_recv(struct zquic_stream *s, uint64_t offset,
                      const uint8_t *data, uint32_t len, int fin,
                      uint64_t *err);
/* Reads contiguous received data.  Returns bytes read. */
uint32_t zquic_stream_read(struct zquic_stream *s, uint8_t *out, uint32_t cap);
/* Queues data for sending (copy).  Returns 0 or -ZD_E*. */
int zquic_stream_send(struct zquic_stream *s, const uint8_t *data,
                      uint32_t len, int fin);
/* Pops the next STREAM frame payload for the wire.  Returns length placed
 * in out, sets *offset and *fin_out; 0 with *offset=0 and nothing to send. */
uint32_t zquic_stream_next_send(struct zquic_stream *s, uint8_t *out,
                                uint32_t cap, uint64_t *offset, int *fin_out);

/* ---- connection ---- */
struct zquic_crypto_rx {
    uint8_t buf[ZQUIC_CRYPTO_BUF];
    uint64_t contig;             /* contiguous bytes from offset 0 */
    uint64_t high;
    uint64_t seg_off[ZQUIC_MAX_SEGS], seg_len[ZQUIC_MAX_SEGS];
    uint32_t seg_count;
};

struct zquic_conn {
    struct zquic_keys tx[ZQUIC_SPACES], rx[ZQUIC_SPACES];
    uint8_t have_tx[ZQUIC_SPACES], have_rx[ZQUIC_SPACES];
    uint64_t tx_pn[ZQUIC_SPACES], rx_pn[ZQUIC_SPACES];
    struct zquic_recv_pns recv_pns[ZQUIC_SPACES];
    struct zquic_recovery rec[ZQUIC_SPACES];
    struct zquic_crypto_rx crypto_rx[ZQUIC_SPACES];
    uint64_t crypto_feed_off[ZQUIC_SPACES]; /* bytes fed to ztls_io */
    uint8_t crypto_tx[ZQUIC_SPACES][1024];
    uint32_t crypto_tx_len[ZQUIC_SPACES], crypto_tx_off[ZQUIC_SPACES];

    struct ztls13_conn tls;
    uint8_t tls_out[36];          /* client Finished staging */
    uint32_t tls_out_len;
    int handshake_done;           /* HANDSHAKE_DONE seen / state machine end */

    struct zquic_stream streams[ZQUIC_STREAMS];
    uint64_t max_data, data_sent, data_recv;       /* connection flow control */
    uint64_t max_streams_bidi, max_streams_uni;
    uint64_t peer_max_data, peer_max_stream_data;

    uint8_t odcid[ZQUIC_MAX_CID], odcid_len;  /* original DCID (server) */
    uint8_t scid[ZQUIC_MAX_CID], scid_len;    /* our source CID */
    uint64_t err_code;            /* first transport error, 0 = none */
    int closed;
};

int zquic_conn_init(struct zquic_conn *c, const uint8_t *odcid, uint32_t olen,
                    const char *host, const uint8_t *ca_pool, uint32_t ca_len,
                    uint32_t now_unix, const uint8_t entropy[64]);
/* Picks up initial keys from odcid (client side). */
void zquic_conn_setup_initial(struct zquic_conn *c);

/* Feeds one received packet (any space).  Returns 0 (processed) or a
 * negative ZD_E* (not a QUIC packet / failed to parse).  Transport errors
 * are recorded in c->err_code and c->closed instead. */
int zquic_conn_recv(struct zquic_conn *c, const uint8_t *pkt, uint32_t len,
                    uint64_t now_ms);

/* Builds the next packet for `space` into out (protected, padded to
 * ZQUIC_MIN_INITIAL for Initial space).  Returns length or 0 (nothing to
 * send) or negative.  ack_eliciting content = CRYPTO/STREAM/PING. */
uint32_t zquic_conn_send(struct zquic_conn *c, int space, uint8_t *out,
                         uint32_t cap, uint64_t now_ms);

/* True when there is CRYPTO or STREAM data (or an ACK) pending. */
int zquic_conn_wants_send(const struct zquic_conn *c, int space);

#endif /* ZEROOS_DESKTOP_ZQUIC_H */
