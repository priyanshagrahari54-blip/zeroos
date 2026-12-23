#ifndef ZEROOS_DESKTOP_ZX509_H
#define ZEROOS_DESKTOP_ZX509_H

/* X.509 (RFC 5280) certificate parsing and path validation for the ZeroOS
 * TLS client.  Scope of this module:
 *   - strict DER reader (definite lengths, minimal length encoding, every
 *     TLV bounded by its parent)
 *   - SubjectPublicKeyInfo: RSA (rsaEncryption) or EC (ecPublicKey with
 *     prime256v1 or secp384r1); signatures sha256/sha384WithRSAEncryption,
 *     RSASSA-PSS (SHA-256/SHA-384), ecdsa-with-SHA256 and ecdsa-with-SHA384,
 *     and a child's signature type must match its issuer's key type
 *   - validity window against a caller-supplied now_unix (no clock calls)
 *   - BasicConstraints (CA flag, pathLen), ExtendedKeyUsage (serverAuth),
 *     SubjectAltName dNSName, CN fallback when no SAN (legacy)
 *   - hostname matching per RFC 6125: exact, or a single leftmost "*" label
 *   - chain of at most ZX509_MAX_CHAIN certificates ending at a trust anchor
 *     from ca_pool (matched byte-exactly or by issuer name + signature)
 * Not implemented here (explicit gaps): Ed25519 and other curves, RSA keys
 * over 4096 bits, name constraints, policy processing, CRL/OCSP (see
 * zocsp/zcrlite), IP-address SAN matching.
 *
 * RAM: struct zx509_cert ~ 1 KB (embeds the RSA public key). */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zrsa.h>

#define ZX509_MAX_CHAIN 4        /* leaf + up to 3 intermediates (RFC policy) */
#define ZX509_MAX_SAN 16         /* dNSName entries kept per certificate */
#define ZX509_MAX_POOL_CERTS 256 /* trust anchors scanned from ca_pool */

/* signature algorithms supported in certificates and chains */
enum zx509_sig_alg {
    ZX509_SIG_NONE = 0,
    ZX509_SIG_RSA_PKCS1_SHA256,
    ZX509_SIG_RSA_PKCS1_SHA384,
    ZX509_SIG_RSA_PSS_SHA256,
    ZX509_SIG_RSA_PSS_SHA384,
    ZX509_SIG_ECDSA_SHA256,
    ZX509_SIG_ECDSA_SHA384
};

struct zx509_cert {
    const uint8_t *der; /* whole certificate TLV */
    uint32_t der_len;
    const uint8_t *tbs; /* TBSCertificate TLV (signed bytes) */
    uint32_t tbs_len;
    const uint8_t *issuer; /* issuer Name TLV */
    uint32_t issuer_len;
    const uint8_t *subject; /* subject Name TLV */
    uint32_t subject_len;
    const uint8_t *sig; /* signature value, unused-bits byte removed */
    uint32_t sig_len;
    int64_t not_before; /* seconds since 1970-01-01T00:00:00Z */
    int64_t not_after;
    struct zrsa_pub pub; /* subject public key when key_is_ec == 0 */
    int key_is_ec;       /* EC subject key: coordinates in ec_x / ec_y */
    uint16_t ec_bits;    /* 256 (prime256v1) or 384 (secp384r1) */
    uint8_t ec_x[48];    /* big-endian; P-256 uses the first 32 bytes */
    uint8_t ec_y[48];
    uint8_t sig_alg;     /* enum zx509_sig_alg */
    uint16_t pss_salt_len; /* RSASSA-PSS salt length (from parameters) */
    int is_ca;           /* BasicConstraints cA = TRUE */
    int has_bc;          /* BasicConstraints present */
    int32_t path_len;    /* pathLenConstraint, -1 when absent */
    int has_eku;         /* ExtendedKeyUsage present */
    int eku_server;      /* serverAuth (or anyEKU) allowed */
    int san_present;
    const uint8_t *san[ZX509_MAX_SAN];
    uint32_t san_len[ZX509_MAX_SAN];
    uint32_t san_count;
    const uint8_t *cn; /* subject commonName (legacy fallback) */
    uint32_t cn_len;
};

/* Parses exactly one certificate occupying all of der[0..len).  Trailing
 * bytes, unknown critical extensions, negative serials, non-RSA keys and
 * non-sha256WithRSA signatures are rejected with -ZD_EINVAL.  out points into
 * der, so der must outlive out. */
int zx509_parse(struct zx509_cert *out, const uint8_t *der, uint32_t len);

/* Verifies chain[0] (leaf) -> ... -> trust anchor for the given hostname
 * (NULL skips the name check).  chain[1..n-1] are the presented intermediates.
 * ca_pool is a concatenation of DER certificates (each a full TLV) used as the
 * trust store.  now_unix is the validation time.
 * Returns 0, -ZD_EINVAL for malformed arguments, -ZD_EPERM when the chain does
 * not verify, or -ZD_ENOENT when no trust anchor is found. */
int zx509_verify_chain(const struct zx509_cert *chain, uint32_t n,
                       const uint8_t *ca_pool, uint32_t ca_len,
                       uint32_t now_unix, const char *hostname);

/* RFC 6125 hostname match against a presented identifier (case-insensitive;
 * only the leftmost label may be "*", and it must match exactly one label).
 * Returns 1 on match, 0 otherwise. */
int zx509_hostname_match(const uint8_t *pattern, uint32_t pattern_len,
                         const char *host);

#endif
