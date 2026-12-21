#ifndef ZEROOS_DESKTOP_ZQUIC_H
#define ZEROOS_DESKTOP_ZQUIC_H

/* QUIC version 1 packet primitives (RFC 9000 section 16, RFC 9001 sections
 * 5.1-5.4 and 5.2), transport-free.  This is the first slice of zquic: the
 * wire encodings and packet protection only.  Connections, frames, loss
 * recovery and congestion control are not implemented yet.
 *
 * Supported subset (everything else is rejected, never silently ignored):
 *   - version 0x00000001 long headers (Initial, 0-RTT, Handshake)
 *   - AEAD_AES_128_GCM and AES-128 header protection only (the suite the
 *     ztls13 client negotiates); no ChaCha20-Poly1305, no Retry
 *   - packet numbers of 1..4 bytes
 *
 * Keys: zquic_initial_secret() + zquic_keys_from_secret() for Initial
 * packets, zquic_keys_from_secret() for handshake and 1-RTT traffic secrets
 * exported by ztls13_hs_secrets() / ztls13_app_secrets().
 *
 * Packet protection never reads a clock or random source; all inputs are
 * explicit.  Unprotect modifies the packet buffer in place (header protection
 * is removed) and must be given a buffer the caller owns. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zaes.h>
#include <zeroos/desktop/zaes_gcm.h>
#include <zeroos/desktop/zsha.h>

#define ZQUIC_VERSION_1 0x00000001u
#define ZQUIC_VARINT_MAX ((((uint64_t)1) << 62) - 1)
#define ZQUIC_CID_MAX 20u   /* RFC 9000 section 17.2 */
#define ZQUIC_TAG_LEN 16u

struct zquic_keys {
    struct zaes_key aead; /* AEAD_AES_128_GCM key */
    struct zaes_key hp;   /* AES-128 header protection key */
    uint8_t iv[12];
};

/* Variable-length integers (RFC 9000 section 16). */

/* Encoded size of v (1, 2, 4 or 8), or -ZD_EINVAL when v > ZQUIC_VARINT_MAX. */
int zquic_varint_size(uint64_t v);

/* Writes v into out[0..size).  Returns the size, -ZD_EINVAL, or -ZD_EOVERFLOW
 * when cap is too small. */
int zquic_varint_put(uint8_t *out, size_t cap, uint64_t v);

/* Reads one varint from in[0..len).  Returns the number of bytes consumed,
 * or 0 when the buffer ends inside the integer (incomplete).  Never fails. */
int zquic_varint_get(const uint8_t *in, size_t len, uint64_t *v);

/* Initial secret for one direction: client != 0 selects client_in, else
 * server_in (RFC 9001 section 5.2).  dcid is the client's initial Destination
 * Connection ID (1..20 bytes).  Writes 32 bytes. */
int zquic_initial_secret(uint8_t out[32], const uint8_t *dcid, size_t dcid_len, int client);

/* Derives the AEAD key, IV and header-protection key from one traffic secret
 * (RFC 9001 section 5.1, AES-128-GCM suite). */
int zquic_keys_from_secret(struct zquic_keys *k, const uint8_t secret[32]);

/* Protects one packet.  hdr[0..hdr_len) is the header up to, not including,
 * the packet number (for long headers this includes the Length field, which
 * the caller computes as pn_len + pt_len + 16).  pn is the full packet number
 * (it forms the AEAD nonce); only its low pn_len bytes (1..4) are sent, and
 * pn_len is written into the first byte.  pt_len must be at
 * least 4 - pn_len so that the header-protection sample exists (pad with PADDING
 * frames otherwise).  Writes the full packet into out and returns its length,
 * or a negative ZD_E* code. */
int zquic_protect(const struct zquic_keys *k, const uint8_t *hdr, size_t hdr_len,
                  uint64_t pn, uint32_t pn_len, const uint8_t *pt, size_t pt_len,
                  uint8_t *out, size_t cap);

/* Parses the fixed fields of a version 1 long-header packet at pkt[0..len).
 * Returns 1 on success with *type (0 Initial, 1 0-RTT, 2 Handshake), *pn_off
 * (offset of the protected packet number) and *pkt_len (total packet length);
 * 0 when the buffer is shorter than the packet; -ZD_EINVAL for malformed or
 * unsupported input (bad fixed bit, other version, Retry, oversize CIDs). */
int zquic_parse_long(const uint8_t *pkt, size_t len, uint8_t *type, size_t *pn_off,
                     size_t *pkt_len);

/* Removes header protection and decrypts one packet.  pkt[0..pkt_len) is
 * modified in place.  pn_off is the offset of the protected packet number
 * (from zquic_parse_long for long headers, 1 + dcid_len for short headers).
 * expected_pn is the smallest packet number not yet received in this packet
 * number space (largest received + 1, or 0), used to reconstruct the full
 * packet number (RFC 9000 appendix A.3).  On success writes the plaintext to
 * pt (at most cap bytes), *pn and *pt_len.  Returns 0, -ZD_EINVAL for a
 * malformed packet, -ZD_EOVERFLOW when cap is too small, or -ZD_EPERM on
 * authentication failure (pt is then not written). */
int zquic_unprotect(const struct zquic_keys *k, uint8_t *pkt, size_t pkt_len, size_t pn_off,
                    uint64_t expected_pn, uint64_t *pn, uint8_t *pt, size_t cap,
                    size_t *pt_len);

#endif
