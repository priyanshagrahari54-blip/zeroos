#ifndef ZEROOS_DESKTOP_ZCRLITE_H
#define ZEROOS_DESKTOP_ZCRLITE_H

/* CRLite-style revocation lookup (cascade of Bloom filters, see
 * tools/zcrlite_build.py for the blob format and the builder).
 *
 *   zcrlite_check_blob(blob, len)                       structure only
 *   zcrlite_lookup(blob, len, issuer_key_hash, serial, serial_len, &result)
 *
 * The cascade answers exactly for certificates in the universe it was built
 * from (every valid and every revoked certificate of the covered CAs).  For a
 * certificate outside that universe the answer is arbitrary: the caller must
 * only consult the filter for certificates whose issuer is covered and whose
 * SCTs are present, and fall back to OCSP otherwise.  Serials are normalised
 * (leading zero bytes stripped) before hashing.  No heap; the blob is read-only. */

#include <zeroos/desktop/common.h>

#define ZCRL_MAX_LEVELS 32
#define ZCRL_MAX_SERIAL 20
#define ZCRL_MAX_K 16

enum zcrlite_result {
    ZCRL_VALID = 0,
    ZCRL_REVOKED = 1
};

/* 0 when the blob is a well-formed cascade, -ZD_EINVAL otherwise. */
int zcrlite_check_blob(const uint8_t *blob, uint32_t len);

/* 0 with *result set; -ZD_EINVAL for a malformed blob or serial. */
int zcrlite_lookup(const uint8_t *blob, uint32_t len, const uint8_t issuer_key_hash[32],
                   const uint8_t *serial, uint32_t serial_len, uint8_t *result);

#endif
