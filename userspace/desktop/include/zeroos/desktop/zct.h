#ifndef ZEROOS_DESKTOP_ZCT_H
#define ZEROOS_DESKTOP_ZCT_H

/* Certificate Transparency SCT handling (RFC 6962 sections 3.2, 3.3).
 *
 *   n = zct_find_sct_list(cert_der, len, &list, &list_len);   embedded SCTs
 *   k = zct_parse_list(list, list_len, out, ZCT_MAX_SCT);       TLS list
 *   zct_verify_x509(&out[i], log_id, x, y, cert, len, now_ms);  X.509 entry
 *   zct_verify_precert(&out[i], log_id, x, y, issuer_hash, tbs, tbs_len, now_ms);
 *
 * Scope: ECDSA P-256 logs with SHA-256 signatures (the log population that
 * is in practice all current logs use this).  The caller pins the log list:
 * log_id = SHA-256 of the log's SPKI and (x, y) its public key.  The
 * precertificate TBS (the leaf TBS without the SCT extension) and the issuer
 * key hash are supplied by the caller.  Variable-time; public inputs only. */

#include <zeroos/desktop/common.h>

#define ZCT_MAX_SCT 8
#define ZCT_LOG_ID_LEN 32
#define ZCT_ENTRY_X509 0
#define ZCT_ENTRY_PRECERT 1

struct zct_sct {
    uint8_t version;
    uint8_t log_id[ZCT_LOG_ID_LEN];
    uint64_t timestamp_ms;
    const uint8_t *ext; /* CtExtensions bytes, may be empty */
    uint32_t ext_len;
    uint8_t hash_alg;   /* 4 = SHA-256 */
    uint8_t sig_alg;    /* 3 = ECDSA */
    const uint8_t *sig; /* DER ECDSA signature */
    uint32_t sig_len;
};

/* Finds the embedded SCT list (OID 1.3.6.1.4.1.11129.2.4.2) in a DER
 * certificate.  Returns 0 and the list bytes, -ZD_ENOENT when absent,
 * -ZD_EINVAL when the extension is malformed. */
int zct_find_sct_list(const uint8_t *cert, uint32_t len, const uint8_t **list, uint32_t *list_len);

/* Parses a TLS-encoded SignedCertificateTimestampList into out[].  Returns
 * the SCT count, -ZD_EINVAL on malformed input, -ZD_EOVERFLOW if more than
 * max entries are present. */
int zct_parse_list(const uint8_t *list, uint32_t len, struct zct_sct *out, uint32_t max);

/* Verifies one SCT over an X.509 entry (the full leaf DER).  Returns 0,
 * -ZD_EPERM (signature, log, or timestamp check failed), -ZD_EINVAL
 * (unsupported algorithm or malformed signature). */
int zct_verify_x509(const struct zct_sct *s, const uint8_t log_id[ZCT_LOG_ID_LEN],
                    const uint8_t x[32], const uint8_t y[32], const uint8_t *cert, uint32_t cert_len,
                    uint64_t now_ms);

/* Verifies one SCT over a precertificate entry: issuer_hash is SHA-256 of
 * the issuer SPKI, tbs is the precertificate TBS (without the SCT extension). */
int zct_verify_precert(const struct zct_sct *s, const uint8_t log_id[ZCT_LOG_ID_LEN],
                       const uint8_t x[32], const uint8_t y[32], const uint8_t issuer_hash[32],
                       const uint8_t *tbs, uint32_t tbs_len, uint64_t now_ms);

#endif
