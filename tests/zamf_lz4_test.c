#include <assert.h>
#include <stdio.h>
#include "zamf_lz4.h"

int main(void) {
    uint8_t src[ZAMF_PAGE_SIZE];
    uint8_t comp[ZAMF_PAGE_SIZE];
    uint8_t out[ZAMF_PAGE_SIZE];
    uint16_t hash[ZAMF_HASH_SIZE];

    /* 1. All-zero page detected instantly. */
    for (uint32_t i = 0U; i < ZAMF_PAGE_SIZE; ++i)
        src[i] = 0U;
    assert(zamf_is_zero_page(src, ZAMF_PAGE_SIZE) == 1);
    src[4095] = 1U;
    assert(zamf_is_zero_page(src, ZAMF_PAGE_SIZE) == 0);

    /* 2. Repetitive 4 KiB page compresses strongly and round-trips identically. */
    for (uint32_t i = 0U; i < ZAMF_PAGE_SIZE; ++i)
        src[i] = (uint8_t)("ZEROOS-G560-ZAMF"[i & 15U]);
    int clen = zamf_compress_block(src, ZAMF_PAGE_SIZE, comp, sizeof(comp), hash);
    assert(clen > 0 && clen < (int)(ZAMF_PAGE_SIZE / 4U));

    int dlen = zamf_decompress_block(comp, (uint32_t)clen, out, sizeof(out));
    assert(dlen == (int)ZAMF_PAGE_SIZE);
    for (uint32_t i = 0U; i < ZAMF_PAGE_SIZE; ++i)
        assert(out[i] == src[i]);

    /* 3. Pseudo-random incompressible page rejected cleanly (returns -1). */
    uint32_t rng = 0x12345678U;
    for (uint32_t i = 0U; i < ZAMF_PAGE_SIZE; ++i) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        src[i] = (uint8_t)(rng & 0xFFU);
    }
    assert(zamf_compress_block(src, ZAMF_PAGE_SIZE, comp, sizeof(comp), hash) == -1);

    /* 4. Truncated / bad-distance stream rejected safely. */
    uint8_t bad[4] = { 0x80U, 0x05U, 0x00U, 0x00U }; /* dist=5 at out_pos=0 */
    assert(zamf_decompress_block(bad, 3U, out, sizeof(out)) == -1);
    uint8_t trunc_lit[2] = { 0x05U, 0xAAU }; /* claims 6 literals, only 1 left */
    assert(zamf_decompress_block(trunc_lit, 2U, out, sizeof(out)) == -1);

    puts("zamf-lz4-test: PASS");
    return 0;
}
