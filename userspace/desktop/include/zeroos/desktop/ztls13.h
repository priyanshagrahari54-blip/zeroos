#ifndef ZEROOS_DESKTOP_ZTLS13_H
#define ZEROOS_DESKTOP_ZTLS13_H

/* TLS 1.3 client (RFC 8446), transport-free.
 *
 * The caller owns the byte stream: it frames records with ztls13_record_len()
 * and hands exactly one complete record at a time to the engine.  The engine
 * never touches sockets, clocks or random sources.  Entropy (client random
 * and the X25519 scalar) is passed in by the caller.
 *
 * Supported subset (everything else is rejected, never silently ignored):
 *   - cipher suite TLS_AES_128_GCM_SHA256 (0x1301) only
 *   - key exchange x25519 (0x001d) only, no PSK, no session resumption
 *   - server authentication with RSA certificates (rsa_pss_rsae_sha256,
 *     0x0804) or P-256 certificates (ecdsa_secp256r1_sha256, 0x0403);
 *     chain validation via zx509
 *   - no HelloRetryRequest, no client certificates, no 0-RTT, no KeyUpdate
 *     (a KeyUpdate handshake message after the handshake is returned to the
 *     caller as type 22 and must be handled by the caller; not implemented)
 *
 * Usage:
 *   ztls13_client_init(c, host, pool, pool_len, now, entropy64);
 *   n = ztls13_client_hello(c, buf, cap);         -> send buf[0..n)
 *   loop: total = ztls13_record_len(in, avail);   -> when total > 0:
 *         k = ztls13_handshake_record(c, in, total, out, cap)  -> send out[0..k)
 *   when ztls13_state(c) == ZTLS13_CONNECTED:
 *         n = ztls13_write(c, pt, len, buf, cap);  -> send
 *         n = ztls13_read(c, rec, total, pt, cap, &type);
 *
 * RAM: struct ztls13_conn is ~ 45 KB (handshake and certificate buffers).
 * Must not be moved after ztls13_client_init: the parsed chain points into
 * the connection's own certificate buffer. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zsha.h>
#include <zeroos/desktop/zaes.h>
#include <zeroos/desktop/zx509.h>

#define ZTLS13_MAX_PLAIN 16384u
#define ZTLS13_MAX_CIPHER (ZTLS13_MAX_PLAIN + 256u)
#define ZTLS13_HS_MAX 20480u   /* reassembly buffer for one handshake message */
#define ZTLS13_CERT_MAX 16384u /* copied certificate_list */
#define ZTLS13_HOST_MAX 255u
#define ZTLS13_CH_MAX 512u     /* minimum cap for ztls13_client_hello */
#define ZTLS13_FIN_MAX 64u     /* minimum cap for ztls13_handshake_record */
#define ZTLS13_QTP_MAX 256u    /* QUIC transport parameters, each direction */

#define ZTLS13_CT_ALERT 21
#define ZTLS13_CT_HANDSHAKE 22
#define ZTLS13_CT_APPDATA 23
#define ZTLS13_CT_CCS 20

enum ztls13_state {
    ZTLS13_INIT = 0,
    ZTLS13_WAIT_SH,
    ZTLS13_WAIT_EE,
    ZTLS13_WAIT_CERT,
    ZTLS13_WAIT_CV,
    ZTLS13_WAIT_FIN,
    ZTLS13_CONNECTED,
    ZTLS13_FAILED
};

struct ztls13_conn {
    int state;
    char host[ZTLS13_HOST_MAX + 1];
    const uint8_t *ca_pool;
    uint32_t ca_len;
    uint32_t now;

    uint8_t x_priv[32];
    uint8_t x_pub[32];
    uint8_t client_random[32];
    struct zsha256 transcript;

    uint8_t hs_secret[32];
    uint8_t c_hs_traffic[32];
    uint8_t s_hs_traffic[32];
    struct zaes_key hs_c_key, hs_s_key;
    uint8_t hs_c_iv[12], hs_s_iv[12];
    uint64_t hs_c_seq, hs_s_seq;

    struct zaes_key app_c_key, app_s_key;
    uint8_t app_c_iv[12], app_s_iv[12];
    uint64_t app_c_seq, app_s_seq;
    uint8_t app_c_traffic[32], app_s_traffic[32]; /* exported, see ztls13_app_secrets */
    int quic;                                      /* set by ztls13_enable_quic */
    uint8_t qtp_local[ZTLS13_QTP_MAX];
    uint32_t qtp_local_len;
    uint8_t qtp_peer[ZTLS13_QTP_MAX];
    uint32_t qtp_peer_len;

    uint8_t hsbuf[ZTLS13_HS_MAX];
    uint32_t hs_len;

    uint8_t certbuf[ZTLS13_CERT_MAX];
    uint32_t cert_len;
    struct zx509_cert chain[ZX509_MAX_CHAIN];
    uint32_t chain_n;
};

/* Stores the hostname, trust store, validation time and 64 bytes of caller
 * entropy (bytes 0..31 client random, 32..63 X25519 scalar).  host must be a
 * non-empty ASCII name of at most 255 bytes without a trailing dot. */
int ztls13_client_init(struct ztls13_conn *c, const char *host,
                       const uint8_t *ca_pool, uint32_t ca_len,
                       uint32_t now_unix, const uint8_t entropy[64]);

/* Writes the ClientHello record into out.  Returns its length, or a negative
 * ZD_E* code.  Must be called once, in state INIT. */
int ztls13_client_hello(struct ztls13_conn *c, uint8_t *out, uint32_t cap);

/* Length of the first record in buf[0..len): 5 + body length, 0 if the
 * record is still incomplete, or -ZD_EINVAL for an invalid header. */
int ztls13_record_len(const uint8_t *buf, uint32_t len);

/* Processes one complete handshake-phase record.  Returns the number of bytes
 * written to out (the client Finished record once the server Finished is
 * accepted, otherwise 0), or a negative ZD_E* code.  Any error moves the
 * connection to ZTLS13_FAILED.  out must hold at least ZTLS13_FIN_MAX bytes. */
int ztls13_handshake_record(struct ztls13_conn *c, const uint8_t *rec,
                            uint32_t len, uint8_t *out, uint32_t cap);

/* Encrypts pt as one application_data record.  Returns the record length, or
 * a negative code (-ZD_ESTATE before CONNECTED, -ZD_EOVERFLOW if cap is too
 * small: needs len + 22 bytes). */
int ztls13_write(struct ztls13_conn *c, const uint8_t *pt, uint32_t len,
                 uint8_t *out, uint32_t cap);

/* Decrypts one complete application-phase record.  Returns the plaintext
 * length (written to pt) and sets *inner_type to the real content type
 * (23 application data, 22 post-handshake handshake, 21 alert).  Returns a
 * negative code on authentication failure (-ZD_EPERM), malformed records,
 * or pt capacity below the record's plaintext size (-ZD_EOVERFLOW). */
int ztls13_read(struct ztls13_conn *c, const uint8_t *rec, uint32_t len,
                uint8_t *pt, uint32_t cap, uint8_t *inner_type);

/* QUIC mode (RFC 9001): call once, after ztls13_client_init and before
 * ztls13_client_hello.  Handshake bytes then come from CRYPTO frames through
 * ztls13_handshake_bytes instead of TLS records; ztls13_handshake_record,
 * ztls13_write and ztls13_read return -ZD_ESTATE.  Packet protection is the
 * caller's job, using the secrets exported below. */
int ztls13_enable_quic(struct ztls13_conn *c);

/* Local QUIC transport parameters (encoded body of the extension, 1..256
 * bytes).  Sent in ClientHello as quic_transport_parameters (0x0039).  Must be
 * called in quic mode, in state INIT; ztls13_client_hello then requires it. */
int ztls13_set_quic_tp(struct ztls13_conn *c, const uint8_t *tp, uint32_t len);

/* Peer transport parameters from EncryptedExtensions.  Quic mode requires
 * them; outside quic mode their presence is rejected during the handshake.
 * Returns -ZD_ESTATE until EncryptedExtensions has been processed. */
int ztls13_peer_quic_tp(const struct ztls13_conn *c, const uint8_t **tp, uint32_t *len);

/* Processes plaintext handshake messages (CRYPTO stream data, back to back,
 * not record framed).  Returns 36 (the plaintext client Finished message) once
 * the server Finished is accepted, otherwise 0, or a negative ZD_E* code.
 * Any error moves the connection to ZTLS13_FAILED.  cap >= ZTLS13_FIN_MAX.
 * Requires quic mode. */
int ztls13_handshake_bytes(struct ztls13_conn *c, const uint8_t *data, uint32_t len,
                           uint8_t *out, uint32_t cap);

/* Handshake traffic secrets, available from ServerHello until server Finished
 * is accepted (states WAIT_EE..WAIT_FIN).  Returns -ZD_ESTATE otherwise. */
int ztls13_hs_secrets(const struct ztls13_conn *c, uint8_t client[32], uint8_t server[32]);

/* Application traffic secrets, available in state CONNECTED only. */
int ztls13_app_secrets(const struct ztls13_conn *c, uint8_t client[32], uint8_t server[32]);

int ztls13_state(const struct ztls13_conn *c);

#endif
