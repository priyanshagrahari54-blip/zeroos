#ifndef ZEROOS_ZAMF_LZ4_H
#define ZEROOS_ZAMF_LZ4_H

#include "types.h"

/*
 * ZAMF-LZ4 — Zero-Heap, Integer-Only Cold-Page Compression Core.
 *
 * Tuned for 2 GB Lenovo G560 cold-page RAM compression (4 KiB pages):
 *  - Detects all-zero pages instantly (0-byte compressed payload).
 *  - Bounded compact LZ-style block format with strict src/dst bounds checks
 *    (never reads or writes out of bounds; rejects incompressible pages cleanly).
 *  - Caller-supplied hash table (zero heap malloc, zero FP/SIMD).
 */

#define ZAMF_PAGE_SIZE   4096U
#define ZAMF_HASH_BITS   10U
#define ZAMF_HASH_SIZE   (1U << ZAMF_HASH_BITS) /* 1024 entries = 2 KiB stack/static */

/* Returns 1 if every byte in buf[0..len) is zero, else 0. */
int zamf_is_zero_page(const uint8_t *buf, uint32_t len);

/*
 * Compress src[0..src_len) into dst[0..dst_cap).
 * `hash_table` must hold ZAMF_HASH_SIZE uint16_t slots (caller-owned).
 * Returns compressed byte count (>0) on success, or -1 if output would not fit
 * or input is incompressible / invalid.
 */
int zamf_compress_block(const uint8_t *src, uint32_t src_len,
                        uint8_t *dst, uint32_t dst_cap,
                        uint16_t *hash_table);

/*
 * Decompress src[0..src_len) into dst[0..dst_cap).
 * Returns decoded byte count on success, or -1 on malformed/truncated input
 * or output overflow.
 */
int zamf_decompress_block(const uint8_t *src, uint32_t src_len,
                          uint8_t *dst, uint32_t dst_cap);

#endif
