#include "zamf_lz4.h"

/* Compact token format:
 *   bit 7 = 0: literal run of (token & 0x7F) + 1 bytes following directly
 *   bit 7 = 1: back-reference match: length = ((token & 0x7F) + 4),
 *              followed by 2-byte little-endian distance (1..4096)
 */
#define ZAMF_MIN_MATCH 4U
#define ZAMF_MAX_MATCH 131U /* 127 + 4 */
#define ZAMF_MAX_LIT   128U /* 127 + 1 */

static uint32_t hash4(const uint8_t *p) {
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return (v * 2654435761U) >> (32U - ZAMF_HASH_BITS);
}

int zamf_is_zero_page(const uint8_t *buf, uint32_t len) {
    if (!buf)
        return 0;
    uint32_t i = 0U;
    /* Aligned 8-byte word scan (zero UB, 8x fewer iterations than byte loop). */
    while (i < len && (((uintptr_t)(buf + i)) & 7U) != 0U) {
        if (buf[i] != 0U)
            return 0;
        i++;
    }
    const uint64_t *w = (const uint64_t *)(buf + i);
    uint32_t words = (len - i) >> 3;
    for (uint32_t k = 0U; k < words; ++k) {
        if (w[k] != 0ULL)
            return 0;
    }
    i += words << 3;
    while (i < len) {
        if (buf[i] != 0U)
            return 0;
        i++;
    }
    return 1;
}

static int flush_literals(const uint8_t *src, uint32_t lit_start, uint32_t lit_end,
                          uint8_t *dst, uint32_t dst_cap, uint32_t *out_pos) {
    uint32_t pos = lit_start;
    while (pos < lit_end) {
        uint32_t run = lit_end - pos;
        if (run > ZAMF_MAX_LIT)
            run = ZAMF_MAX_LIT;
        if (*out_pos + 1U + run > dst_cap)
            return -1;
        dst[(*out_pos)++] = (uint8_t)(run - 1U);
        for (uint32_t i = 0U; i < run; ++i)
            dst[(*out_pos)++] = src[pos + i];
        pos += run;
    }
    return 0;
}

int zamf_compress_block(const uint8_t *src, uint32_t src_len,
                        uint8_t *dst, uint32_t dst_cap,
                        uint16_t *hash_table) {
    if (!src || !dst || !hash_table || src_len == 0U ||
        src_len > 65535U || dst_cap == 0U)
        return -1;

    for (uint32_t i = 0U; i < ZAMF_HASH_SIZE; ++i)
        hash_table[i] = 0xFFFFU;

    uint32_t pos = 0U;
    uint32_t lit_start = 0U;
    uint32_t out_pos = 0U;

    while (pos + ZAMF_MIN_MATCH <= src_len) {
        uint32_t h = hash4(src + pos);
        uint32_t ref = (uint32_t)hash_table[h];
        hash_table[h] = (uint16_t)pos;

        if (ref != 0xFFFFU && pos > ref && (pos - ref) <= ZAMF_PAGE_SIZE &&
            src[ref] == src[pos] && src[ref + 1U] == src[pos + 1U] &&
            src[ref + 2U] == src[pos + 2U] && src[ref + 3U] == src[pos + 3U]) {
            uint32_t mlen = ZAMF_MIN_MATCH;
            uint32_t max_mlen = src_len - pos;
            if (max_mlen > ZAMF_MAX_MATCH)
                max_mlen = ZAMF_MAX_MATCH;
            while (mlen < max_mlen && src[ref + mlen] == src[pos + mlen])
                mlen++;

            if (flush_literals(src, lit_start, pos, dst, dst_cap, &out_pos) != 0)
                return -1;
            if (out_pos + 3U > dst_cap)
                return -1;
            uint32_t dist = pos - ref;
            dst[out_pos++] = (uint8_t)(0x80U | (mlen - ZAMF_MIN_MATCH));
            dst[out_pos++] = (uint8_t)(dist & 0xFFU);
            dst[out_pos++] = (uint8_t)((dist >> 8) & 0xFFU);
            pos += mlen;
            lit_start = pos;
        } else {
            pos++;
        }
    }

    if (flush_literals(src, lit_start, src_len, dst, dst_cap, &out_pos) != 0)
        return -1;
    if (out_pos >= src_len)
        return -1; /* incompressible: caller keeps original page */
    return (int)out_pos;
}

int zamf_decompress_block(const uint8_t *src, uint32_t src_len,
                          uint8_t *dst, uint32_t dst_cap) {
    if (!src || !dst || src_len == 0U || dst_cap == 0U)
        return -1;
    uint32_t in_pos = 0U;
    uint32_t out_pos = 0U;

    while (in_pos < src_len) {
        uint8_t tok = src[in_pos++];
        if ((tok & 0x80U) == 0U) {
            uint32_t run = (uint32_t)(tok & 0x7FU) + 1U;
            if (run > src_len - in_pos || run > dst_cap - out_pos)
                return -1;
            for (uint32_t i = 0U; i < run; ++i)
                dst[out_pos++] = src[in_pos++];
        } else {
            uint32_t mlen = (uint32_t)(tok & 0x7FU) + ZAMF_MIN_MATCH;
            if (2U > src_len - in_pos)
                return -1;
            uint32_t dist = (uint32_t)src[in_pos] |
                            ((uint32_t)src[in_pos + 1U] << 8);
            in_pos += 2U;
            if (dist == 0U || dist > out_pos || mlen > dst_cap - out_pos)
                return -1;
            for (uint32_t i = 0U; i < mlen; ++i)
                dst[out_pos + i] = dst[out_pos - dist + i];
            out_pos += mlen;
        }
    }
    return (int)out_pos;
}
