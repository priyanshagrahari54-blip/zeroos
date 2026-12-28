#include "zmem_fast_core.h"

#if defined(_MSC_VER) && !defined(__clang__) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#endif

void zmem_fast_copy(void *dst, const void *src, uint64_t bytes) {
    if (!dst || !src || !bytes || dst == src)
        return;
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (bytes && ((((uintptr_t)d | (uintptr_t)s) & 7ULL) != 0ULL)) {
        *d++ = *s++;
        bytes--;
    }
    uint64_t qwords = bytes >> 3;
    uint64_t *d64 = (uint64_t *)d;
    const uint64_t *s64 = (const uint64_t *)s;
    for (uint64_t i = 0ULL; i < qwords; ++i)
        d64[i] = s64[i];
    d = (uint8_t *)(d64 + qwords);
    s = (const uint8_t *)(s64 + qwords);
    bytes &= 7ULL;
    while (bytes--)
        *d++ = *s++;
}

void zmem_fast_fill32(uint32_t *dst, uint32_t pixel, uint64_t count) {
    if (!dst || !count)
        return;
    if (((uintptr_t)dst & 7ULL) != 0ULL) {
        *dst++ = pixel;
        count--;
    }
    uint64_t packed = ((uint64_t)pixel << 32) | (uint64_t)pixel;
    uint64_t pairs = count >> 1;
    uint64_t *d64 = (uint64_t *)dst;
    for (uint64_t i = 0ULL; i < pairs; ++i)
        d64[i] = packed;
    if (count & 1ULL)
        ((uint32_t *)(d64 + pairs))[0] = pixel;
}

int zmem_copy_dirty_rect32(uint32_t *dst_fb, uint32_t dst_stride_px,
                           uint32_t dst_w, uint32_t dst_h,
                           const uint32_t *src_fb, uint32_t src_stride_px,
                           uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (!dst_fb || !src_fb || !dst_w || !dst_h)
        return -1;
    if (x >= dst_w || y >= dst_h || !w || !h)
        return 0;
    if (w > dst_w - x) w = dst_w - x;
    if (h > dst_h - y) h = dst_h - y;
    if (dst_stride_px < x + w || src_stride_px < x + w)
        return -1;
    uint64_t row_bytes = (uint64_t)w * 4ULL;
    for (uint32_t r = 0U; r < h; ++r) {
        zmem_fast_copy(dst_fb + (uint64_t)(y + r) * dst_stride_px + x,
                       src_fb + (uint64_t)(y + r) * src_stride_px + x,
                       row_bytes);
    }
    return 0;
}

uint32_t zmem_blend_alpha32(uint32_t dst_px, uint32_t src_px, uint8_t alpha) {
    if (alpha == 0U)
        return dst_px;
    if (alpha == 255U)
        return src_px;
    uint32_t inv = 255U - (uint32_t)alpha;
    uint32_t a = (uint32_t)alpha;
    /* Pack R and B together (bits 23:16 and 7:0) -> 2 multiplies total! */
    uint32_t drb = dst_px & 0x00FF00FFU;
    uint32_t srb = src_px & 0x00FF00FFU;
    uint32_t rb = ((drb * inv + srb * a + 0x00800080U) >> 8) & 0x00FF00FFU;
    uint32_t dg = dst_px & 0x0000FF00U;
    uint32_t sg = src_px & 0x0000FF00U;
    uint32_t g = ((dg * inv + sg * a + 0x00008000U) >> 8) & 0x0000FF00U;
    return rb | g;
}

uint32_t zmem_hash_tile32(const uint32_t *fb, uint32_t stride_px,
                          uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (!fb || !w || !h || stride_px < x + w)
        return 0U;
    uint32_t hash = 2166136261U; /* FNV-1a offset basis */
    for (uint32_t r = 0U; r < h; ++r) {
        const uint32_t *row = fb + (uint64_t)(y + r) * stride_px + x;
        for (uint32_t c = 0U; c < w; ++c) {
            hash ^= row[c];
            hash *= 16777619U;
        }
    }
    return hash;
}

uint64_t zmem_rdtsc_read(void) {
#if defined(_MSC_VER) && !defined(__clang__) && (defined(_M_X64) || defined(_M_IX86))
    return (uint64_t)__rdtsc();
#elif defined(__x86_64__) || defined(_M_X64)
    uint32_t lo = 0U, hi = 0U;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
#else
    return 0ULL;
#endif
}

void zmem_cycles_init(struct zmem_cycle_stats *st) {
    if (!st)
        return;
    st->samples = 0ULL;
    st->total_cycles = 0ULL;
    st->min_cycles = 0ULL;
    st->max_cycles = 0ULL;
}

void zmem_cycles_record(struct zmem_cycle_stats *st, uint64_t cycles) {
    if (!st)
        return;
    if (st->samples == 0ULL || cycles < st->min_cycles)
        st->min_cycles = cycles;
    if (cycles > st->max_cycles)
        st->max_cycles = cycles;
    st->total_cycles += cycles;
    st->samples++;
}

uint64_t zmem_cycles_avg(const struct zmem_cycle_stats *st) {
    if (!st || st->samples == 0ULL)
        return 0ULL;
    return st->total_cycles / st->samples;
}
