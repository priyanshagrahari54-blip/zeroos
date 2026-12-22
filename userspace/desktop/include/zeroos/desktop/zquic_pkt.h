#ifndef ZEROOS_DESKTOP_ZQUIC_PKT_H
#define ZEROOS_DESKTOP_ZQUIC_PKT_H

/* Packet-number spaces and their keys (RFC 9000 sections 12.3, 17.3; RFC 9001
 * sections 4.1, 4.9 and 5).  One zquic_kspace per level: Initial, Handshake,
 * and 1-RTT.  A space holds one tx key set and one rx key set, its packet
 * numbers, and a 64-packet replay window.
 *
 * Key lifecycle (RFC 9001 section 4.9): a space's keys are installed once and
 * can be discarded once.  Installing again, or using a space after discard, is
 * -ZD_ESTATE.  Keys come from zquic_initial_secret() (Initial) or from the
 * ztls13 exported secrets (Handshake, 1-RTT), so packet protection is tied to
 * the TLS handshake.
 *
 * Short headers (RFC 9000 17.3): form bit 0, fixed bit 1, key phase bit must
 * be 0 (key update is not supported), reserved bits must be 0.  Long headers
 * use the same space logic; the caller builds the header with the Length field
 * from zquic_kspace_next_pn().
 *
 * Not in this slice: 0-RTT, key update, Retry, stateless reset, and any
 * clock.  No heap. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zquic.h>
#include <zeroos/desktop/ztls13.h>

enum zquic_level {
    ZQL_INITIAL = 0,
    ZQL_HANDSHAKE = 1,
    ZQL_APP = 2
};

#define ZQP_REPLAY_BITS 64u

struct zquic_kspace {
    struct zquic_keys tx;
    struct zquic_keys rx;
    int have_keys;
    int discarded;
    uint64_t next_tx;       /* packet number of the next packet to send */
    int have_acked;
    uint64_t largest_acked; /* largest packet number the peer acknowledged */
    int have_rx;
    uint64_t largest_rx;    /* largest packet number accepted */
    uint64_t rx_win;        /* bit i set: packet largest_rx - i was accepted */
};

void zquic_kspace_init(struct zquic_kspace *s);

/* Installs one key set per direction from a traffic secret pair.  tx_secret
 * protects what we send, rx_secret opens what we receive.  -ZD_ESTATE when
 * the space already has keys or was discarded. */
int zquic_kspace_install(struct zquic_kspace *s, const uint8_t tx_secret[32],
                        const uint8_t rx_secret[32]);

/* Initial keys for a client (client != 0) or server, from the Destination
 * Connection ID chosen by the client (RFC 9001 section 5.2). */
int zquic_kspace_install_initial(struct zquic_kspace *s, const uint8_t *dcid, size_t dcid_len,
                                int client);

/* Handshake (ztls13_hs_secrets) or 1-RTT (ztls13_app_secrets) keys for the
 * client or server side of connection c.  Each installs both directions. */
int zquic_kspace_install_hs(struct zquic_kspace *s, const struct ztls13_conn *c, int client);
int zquic_kspace_install_app(struct zquic_kspace *s, const struct ztls13_conn *c, int client);

/* Drops the keys and wipes them (RFC 9001 section 4.9).  The space stays
 * discarded. */
int zquic_kspace_discard(struct zquic_kspace *s);

/* Packet number the next sent packet takes, and the number of bytes to encode
 * it with so the peer can recover it (RFC 9000 appendix A.2).  -ZD_ESTATE
 * without keys, -ZD_EOVERFLOW if the gap to largest_acked is too large. */
int zquic_kspace_next_pn(const struct zquic_kspace *s, uint64_t *pn, uint32_t *pn_len);

/* Seals one packet.  hdr is the header up to the packet number; its Length
 * field must account for pn_len and the 16-byte tag.  pn must be next_tx and
 * pn_len must match zquic_kspace_next_pn().  On success the packet is written
 * to out, next_tx advances, and the length is returned.  Errors:
 * -ZD_ESTATE (no keys), -ZD_EINVAL (wrong pn or pn_len, bad header),
 * -ZD_EOVERFLOW (cap too small). */
int zquic_kspace_seal(struct zquic_kspace *s, const uint8_t *hdr, size_t hdr_len, uint64_t pn,
                     uint32_t pn_len, const uint8_t *pt, size_t pt_len, uint8_t *out,
                     size_t cap);

/* Opens one received packet in place (see zquic_unprotect; pkt is modified).
 * pn_off is the protected packet number offset.  Returns:
 *   0            accepted; plaintext in pt, *pn_out and *pt_len set, state updated
 *   1            duplicate, or older than the replay window: drop, no state change
 *   negative     -ZD_ESTATE (no rx keys), -ZD_EINVAL (malformed or reserved bits
 *                or key phase set), -ZD_EPERM (authentication failed),
 *                -ZD_EOVERFLOW (cap too small)
 * Authentication happens before any state changes. */
int zquic_kspace_open(struct zquic_kspace *s, uint8_t *pkt, size_t pkt_len, size_t pn_off,
                     uint64_t *pn_out, uint8_t *pt, size_t cap, size_t *pt_len);

/* Records that the peer acknowledged packet pn (must be one we sent).
 * -ZD_EINVAL when pn >= next_tx. */
int zquic_kspace_on_acked(struct zquic_kspace *s, uint64_t pn);

/* Short header (1-RTT): writes the first byte 0x40 and the destination CID to
 * out.  Returns the header length, or -ZD_EINVAL / -ZD_EOVERFLOW. */
int zquic_short_hdr_put(uint8_t *out, size_t cap, const uint8_t *dcid, size_t dcid_len);

/* Checks a short-header packet's fixed fields and returns the packet number
 * offset in *pn_off (1 + dcid_len).  Returns 0, -ZD_EINVAL (not a short
 * header, fixed bit clear, or too short for the header-protection sample). */
int zquic_short_parse(const uint8_t *pkt, size_t len, size_t dcid_len, size_t *pn_off);

#endif
