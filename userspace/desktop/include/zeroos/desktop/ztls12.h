#ifndef ZEROOS_DESKTOP_ZTLS12_H
#define ZEROOS_DESKTOP_ZTLS12_H

/* TLS 1.2 client (RFC 5246), transport-free.  Same calling convention as
 * ztls13: the caller frames records (ztls13_record_len) and hands over one
 * complete record at a time.  Entropy is supplied by the caller.
 *
 * Supported subset (anything else is refused):
 *   - TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256 (0xC02B), P-256 leaf
 *   - TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256 (0xC02F), RSA leaf
 *   - key exchange x25519 (named curve 0x001d) only
 *   - ServerKeyExchange signatures: ecdsa_secp256r1_sha256 (0x0403) for the
 *     ECDSA suite; rsa_pkcs1_sha256 (0x0401) or rsa_pss_rsae_sha256 (0x0804)
 *     for the RSA suite
 *   - Extended Master Secret (RFC 7627) is REQUIRED: a server that does not
 *     echo the extension is refused, which closes the triple-handshake attack
 *     that the plain master secret is open to
 *   - no session resumption, no renegotiation, no compression, no client
 *     certificates, no TLS 1.3 fallback
 *
 * Usage:
 *   ztls12_client_init(c, host, pool, pool_len, now, entropy64);
 *   n = ztls12_client_hello(c, buf, cap);            -> send buf[0..n)
 *   per complete record: k = ztls12_handshake_record(c, rec, len, out, cap)
 *     -> when k > 0, send out[0..k)  (CKE + CCS + Finished, sent after ServerHelloDone)
 *   when ztls12_state(c) == ZTLS12_CONNECTED:
 *     n = ztls12_write(c, pt, len, buf, cap);  ztls12_read(c, rec, len, pt, cap, &type)
 *
 * RAM: struct ztls12_conn is ~ 45 KB.  Must not be moved after init (the
 * parsed chain points into the connection's own certificate buffer). */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zsha.h>
#include <zeroos/desktop/zaes.h>
#include <zeroos/desktop/zx509.h>

#define ZTLS12_HS_MAX 20480u
#define ZTLS12_CERT_MAX 16384u
#define ZTLS12_HOST_MAX 255u
#define ZTLS12_CH_MAX 512u
#define ZTLS12_FLIGHT_MAX 128u /* minimum cap for ztls12_handshake_record */
#define ZTLS12_MAX_PLAIN 16384u

enum ztls12_state {
    ZTLS12_INIT = 0,
    ZTLS12_WAIT_SH,
    ZTLS12_WAIT_CERT,
    ZTLS12_WAIT_SKE,
    ZTLS12_WAIT_SHD,
    ZTLS12_WAIT_CCS,
    ZTLS12_WAIT_FIN,
    ZTLS12_CONNECTED,
    ZTLS12_FAILED
};

struct ztls12_conn {
    int state;
    char host[ZTLS12_HOST_MAX + 1];
    const uint8_t *ca_pool;
    uint32_t ca_len;
    uint32_t now;

    uint8_t cr[32], sr[32];
    uint8_t x_priv[32], x_pub[32], srv_x[32];
    uint16_t suite;
    struct zsha256 transcript;
    uint8_t th_cfin[32];  /* transcript through client Finished */
    uint8_t master[48];

    struct zaes_key c_key, s_key;
    uint8_t c_iv[4], s_iv[4];
    uint64_t c_seq, s_seq;

    uint8_t hsbuf[ZTLS12_HS_MAX];
    uint32_t hs_len;

    uint8_t certbuf[ZTLS12_CERT_MAX];
    uint32_t cert_len;
    struct zx509_cert chain[ZX509_MAX_CHAIN];
    uint32_t chain_n;
};

int ztls12_client_init(struct ztls12_conn *c, const char *host, const uint8_t *ca_pool,
                       uint32_t ca_len, uint32_t now_unix, const uint8_t entropy[64]);
int ztls12_client_hello(struct ztls12_conn *c, uint8_t *out, uint32_t cap);
int ztls12_handshake_record(struct ztls12_conn *c, const uint8_t *rec, uint32_t len,
                            uint8_t *out, uint32_t cap);
int ztls12_write(struct ztls12_conn *c, const uint8_t *pt, uint32_t len, uint8_t *out, uint32_t cap);
int ztls12_read(struct ztls12_conn *c, const uint8_t *rec, uint32_t len, uint8_t *pt,
                uint32_t cap, uint8_t *type);
int ztls12_state(const struct ztls12_conn *c);

#endif
