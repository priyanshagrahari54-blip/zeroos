#ifndef ZEROOS_DESKTOP_ZQUIC_CRYPTO_H
#define ZEROOS_DESKTOP_ZQUIC_CRYPTO_H

/* CRYPTO stream transport between QUIC packets and the TLS engine (RFC 9000
 * section 19.6 and 2.2, RFC 9001 section 4.1.3).
 *
 * One zquic_crypto_rx exists per packet number space (Initial, Handshake).
 * It reassembles CRYPTO frame data, which may arrive out of order, into the
 * in-order byte stream that ztls13 reads.  Bytes beyond the fixed window are
 * refused (-ZD_ENOSPC), so a peer cannot grow memory.  A retransmitted byte
 * that differs from the byte already held is a protocol violation
 * (-ZD_EINVAL) and leaves the buffer unchanged.
 *
 * zquic_crypto_pump() hands the contiguous bytes to a QUIC-mode ztls13
 * connection and returns the plaintext client Finished when it is ready.
 * No clock, no heap, no packet protection here: the caller decrypts packets
 * and passes the frame data in. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zquic_frame.h>
#include <zeroos/desktop/ztls13.h>

#define ZQC_WINDOW 4096u /* reassembly window per packet number space */

struct zquic_crypto_rx {
    uint8_t buf[ZQC_WINDOW];
    uint8_t have[ZQC_WINDOW / 8]; /* bit i set: buf[i] holds received data */
    uint64_t delivered;           /* stream offset of buf[0] */
};

struct zquic_crypto_tx {
    uint64_t next_offset; /* stream offset of the next CRYPTO byte to send */
};

void zquic_crypto_rx_init(struct zquic_crypto_rx *rx);

/* Stores data at stream offset `offset`.  Bytes below the delivered offset are
 * duplicates and are ignored.  Returns 0, -ZD_EINVAL (conflicting bytes),
 * -ZD_ENOSPC (beyond the window) or -ZD_EOVERFLOW. */
int zquic_crypto_rx_insert(struct zquic_crypto_rx *rx, uint64_t offset,
                           const uint8_t *data, size_t len);

/* Number of contiguous bytes ready to read from the delivered offset. */
size_t zquic_crypto_rx_ready(const struct zquic_crypto_rx *rx);

/* Copies up to cap ready bytes to out and sets *n.  Consumed bytes free window
 * space. */
int zquic_crypto_rx_read(struct zquic_crypto_rx *rx, uint8_t *out, size_t cap, size_t *n);

void zquic_crypto_tx_init(struct zquic_crypto_tx *tx);

/* Describes data as the next CRYPTO frame of this level in f (the frame
 * points at data; the caller writes it before data changes).  Returns 0,
 * -ZD_EINVAL (empty or null data) or -ZD_EOVERFLOW. */
int zquic_crypto_tx_frame(struct zquic_crypto_tx *tx, const uint8_t *data, size_t len,
                          struct zquic_frame *f);

/* Reads all ready bytes from rx and feeds them to the QUIC-mode connection c.
 * scratch must hold ZQC_WINDOW bytes; fin must hold ZTLS13_FIN_MAX bytes.
 * *fin_len is set to the client Finished length (36) or 0.  Returns 0 or a
 * negative ZD_E* code; a TLS error has already moved c to ZTLS13_FAILED. */
int zquic_crypto_pump(struct zquic_crypto_rx *rx, struct ztls13_conn *c, uint8_t *scratch,
                      size_t scratch_cap, uint8_t *fin, size_t fin_cap, size_t *fin_len);

#endif
