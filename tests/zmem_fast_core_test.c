#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "zmem_fast_core.h"

int main(void) {
    /* 1. 64-bit aligned fast copy across unaligned + tail lengths. */
    uint8_t src[131], dst[131];
    for (uint32_t i = 0; i < sizeof(src); ++i)
        src[i] = (uint8_t)(i * 7U + 3U);
    memset(dst, 0, sizeof(dst));
    zmem_fast_copy(dst + 3, src + 3, 125U);
    assert(memcmp(dst + 3, src + 3, 125U) == 0);
    assert(dst[0] == 0U && dst[128] == 0U);

    /* 2. Dual-pixel packed 64-bit XRGB8888 fill. */
    uint32_t fb[17];
    memset(fb, 0, sizeof(fb));
    zmem_fast_fill32(fb, 0x00112233U, 17U);
    for (uint32_t i = 0; i < 17U; ++i)
        assert(fb[i] == 0x00112233U);

    /* 3. Clamped dirty-rectangle blit. */
    uint32_t sfb[8 * 8], dfb[8 * 8];
    for (uint32_t i = 0; i < 64U; ++i) {
        sfb[i] = 0x00A00000U + i;
        dfb[i] = 0U;
    }
    assert(zmem_copy_dirty_rect32(dfb, 8U, 8U, 8U, sfb, 8U, 6U, 6U, 10U, 10U) == 0);
    assert(dfb[6 * 8 + 6] == sfb[6 * 8 + 6]);
    assert(dfb[7 * 8 + 7] == sfb[7 * 8 + 7]);
    assert(dfb[0] == 0U);

    /* 4. Branchless alpha blend. */
    assert(zmem_blend_alpha32(0x00000000U, 0x00FFFFFFU, 0U) == 0x00000000U);
    assert(zmem_blend_alpha32(0x00000000U, 0x00FFFFFFU, 255U) == 0x00FFFFFFU);
    uint32_t mid = zmem_blend_alpha32(0x00000000U, 0x00FFFFFFU, 128U);
    uint32_t mr = (mid >> 16) & 0xFFU;
    assert(mr >= 127U && mr <= 129U);

    /* 5. Fast FNV-1a dirty-tile hash. */
    uint32_t h1 = zmem_hash_tile32(dfb, 8U, 6U, 6U, 2U, 2U);
    uint32_t h2 = zmem_hash_tile32(dfb, 8U, 6U, 6U, 2U, 2U);
    assert(h1 != 0U && h1 == h2);
    dfb[7 * 8 + 7] ^= 1U;
    assert(zmem_hash_tile32(dfb, 8U, 6U, 6U, 2U, 2U) != h1);

    /* 6. RDTSC cycle stats helper. */
    struct zmem_cycle_stats st;
    zmem_cycles_init(&st);
    zmem_cycles_record(&st, 1000ULL);
    zmem_cycles_record(&st, 3000ULL);
    assert(st.min_cycles == 1000ULL && st.max_cycles == 3000ULL);
    assert(zmem_cycles_avg(&st) == 2000ULL);
    (void)zmem_rdtsc_read();

    puts("zmem-fast-core-test: PASS");
    return 0;
}
