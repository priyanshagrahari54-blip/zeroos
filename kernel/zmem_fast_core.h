#ifndef ZEROOS_ZMEM_FAST_CORE_H
#define ZEROOS_ZMEM_FAST_CORE_H

#include "types.h"

/*
 * ZeroOS Low-Level CPU / Cache / Memory Fast-Path Core (zmem_fast).
 *
 * Freestanding, -mgeneral-regs-only, pure integer, zero heap, zero FP/SIMD:
 *  - 8-byte aligned bulk copy (beats byte-loops cleanly on Pentium P6100).
 *  - Dual-pixel 64-bit packed XRGB8888 fill (2x throughput framebuffer clears).
 *  - Clamped dirty-rect framebuffer blit (writes only changed pixels over UMA).
 *  - Branchless fixed-point (>> 8) XRGB8888 alpha blend.
 *  - Fast FNV-1a tile signature hash (skip unchanged compositor tiles).
 *  - x86_64 RDTSC cycle profiler (min / max / avg cycles per frame/blit).
 */

struct zmem_cycle_stats {
    uint64_t samples;
    uint64_t total_cycles;
    uint64_t min_cycles;
    uint64_t max_cycles;
};

/* 64-bit chunked memory copy with safe head/tail byte handling. */
void zmem_fast_copy(void *dst, const void *src, uint64_t bytes);

/* Dual-pixel 64-bit packed 32-bit fill (ideal for XRGB8888 clears). */
void zmem_fast_fill32(uint32_t *dst, uint32_t pixel, uint64_t count);

/* Clamped dirty-rectangle XRGB8888 blit using 64-bit dual-pixel rows. */
int zmem_copy_dirty_rect32(uint32_t *dst_fb, uint32_t dst_stride_px,
                           uint32_t dst_w, uint32_t dst_h,
                           const uint32_t *src_fb, uint32_t src_stride_px,
                           uint32_t x, uint32_t y, uint32_t w, uint32_t h);

/* Branchless integer alpha blend (alpha 0..255) over XRGB8888. */
uint32_t zmem_blend_alpha32(uint32_t dst_px, uint32_t src_px, uint8_t alpha);

/* Fast FNV-1a tile hash for dirty-tile change detection (0 VRAM write on hit). */
uint32_t zmem_hash_tile32(const uint32_t *fb, uint32_t stride_px,
                          uint32_t x, uint32_t y, uint32_t w, uint32_t h);

/* Hardware RDTSC cycle counter & rolling stats helper. */
uint64_t zmem_rdtsc_read(void);
void zmem_cycles_init(struct zmem_cycle_stats *st);
void zmem_cycles_record(struct zmem_cycle_stats *st, uint64_t cycles);
uint64_t zmem_cycles_avg(const struct zmem_cycle_stats *st);

#endif
