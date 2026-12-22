#ifndef ZEROOS_DESKTOP_ZOCSP_H
#define ZEROOS_DESKTOP_ZOCSP_H

/* OCSP basic responses (RFC 6960), SHA-256 CertIDs only.
 *
 *   zocsp_parse(&r, der, len);                    structure only
 *   zocsp_verify_rsa(&r, &issuer_pub)             or zocsp_verify_ecdsa(&r, x, y)
 *   zocsp_status(&r, name_hash, key_hash, serial, serial_len, now, &st)
 *
 * The signer must be the certificate issuer itself.  A delegated responder
 * is supported by the caller: verify the responder certificate with zx509
 * first, then pass its key here.  Status lookup refuses unverified responses
 * (-ZD_EPERM), so a parsed-but-unsigned response cannot be used by accident.
 * nextUpdate is required: a response without it is not usable. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zrsa.h>

#define ZOCSP_MAX_SINGLE 8
#define ZOCSP_MAX_SERIAL 20
#define ZOCSP_SKEW_S 300 /* thisUpdate may lead the local clock by this much */

enum zocsp_status_code {
    ZOCSP_GOOD = 0,
    ZOCSP_REVOKED = 1,
    ZOCSP_UNKNOWN = 2
};

struct zocsp_single {
    uint8_t issuer_name_hash[32];
    uint8_t issuer_key_hash[32];
    uint8_t serial[ZOCSP_MAX_SERIAL];
    uint8_t serial_len;
    uint8_t status;      /* enum zocsp_status_code */
    uint64_t this_update;
    uint64_t next_update;
};

struct zocsp_resp {
    uint8_t response_status; /* 0 successful, 1 malformed, 2 internal, 3 try later, 5 sigreq, 6 unauthorized */
    uint8_t sig_alg;         /* 1 sha256WithRSA, 2 ecdsa-with-SHA256 */
    uint8_t n_single;
    int verified;
    const uint8_t *tbs; /* tbsResponseData TLV: the signed bytes */
    uint32_t tbs_len;
    const uint8_t *sig;
    uint32_t sig_len;
    struct zocsp_single single[ZOCSP_MAX_SINGLE];
};

int zocsp_parse(struct zocsp_resp *out, const uint8_t *der, uint32_t len);
int zocsp_verify_rsa(struct zocsp_resp *r, const struct zrsa_pub *issuer);
int zocsp_verify_ecdsa(struct zocsp_resp *r, const uint8_t x[32], const uint8_t y[32]);

/* Returns 0 with *status set; -ZD_ENOENT when no SingleResponse matches the
 * CertID, -ZD_EPERM when unverified or outside the validity window,
 * -ZD_EINVAL when the response status is not successful. */
int zocsp_status(const struct zocsp_resp *r, const uint8_t name_hash[32], const uint8_t key_hash[32],
                 const uint8_t *serial, uint32_t serial_len, uint64_t now_unix, uint8_t *status);

#endif
