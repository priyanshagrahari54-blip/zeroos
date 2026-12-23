#include <assert.h>
#include <stdio.h>
#include "zcachex.h"

int main(void) {
    struct zcachex_table tab;
    uint32_t bytes = 0U;

    zcachex_init(&tab, 1000U);
    assert(zcachex_insert(&tab, 1ULL, 400U, 1, 10U) == 0); /* pinned */
    assert(zcachex_insert(&tab, 2ULL, 300U, 0, 20U) == 0); /* oldest discardable */
    assert(zcachex_insert(&tab, 3ULL, 300U, 0, 30U) == 0); /* newer discardable */
    assert(tab.used_bytes == 1000U && tab.active_count == 3U);

    /* Touch key 2 -> now key 3 is oldest discardable! */
    assert(zcachex_touch(&tab, 2ULL, 40U, &bytes) == 0 && bytes == 300U);

    /* Inserting 250 B forces LRU eviction of key 3 (not pinned key 1, not touched key 2). */
    assert(zcachex_insert(&tab, 4ULL, 250U, 0, 50U) == 0);
    assert(tab.evictions == 1U);
    assert(zcachex_touch(&tab, 3ULL, 60U, &bytes) == -1);
    assert(zcachex_touch(&tab, 1ULL, 60U, &bytes) == 0);
    assert(zcachex_touch(&tab, 2ULL, 60U, &bytes) == 0);

    /* Pressure shrink evicts all discardable entries while keeping pinned key 1 intact. */
    uint32_t dropped = zcachex_shrink_to(&tab, 0U);
    assert(dropped == 2U);
    assert(tab.used_bytes == 400U && tab.active_count == 1U);
    assert(zcachex_touch(&tab, 1ULL, 70U, &bytes) == 0);

    puts("zcachex-test: PASS");
    return 0;
}
