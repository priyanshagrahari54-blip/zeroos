/* Bounded desktop resource budget tests (Section R). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

static void test_budget_defaults_and_limits(void) {
    struct zd_budgets budgets;

    zd_budgets_init(&budgets);
    ZD_CHECK_EQ(budgets.budget_per_tick, ZD_BUDGET_DEFAULT_PER_TICK);
    ZD_CHECK_EQ(budgets.kinds[ZD_BUDGET_THUMBNAIL].budget_bytes,
                ZD_BUDGET_DEFAULT_THUMBNAIL_BYTES);
    ZD_CHECK_EQ(budgets.kinds[ZD_BUDGET_ICON].budget_bytes,
                ZD_BUDGET_DEFAULT_ICON_BYTES);
    ZD_CHECK_EQ(budgets.kinds[ZD_BUDGET_GLYPH].budget_bytes,
                ZD_BUDGET_DEFAULT_GLYPH_BYTES);
    ZD_CHECK_EQ(zd_budget_used(&budgets, ZD_BUDGET_THUMBNAIL), 0ULL);
    /* Bad arguments are refused, never silently clamped. */
    ZD_CHECK(zd_budget_set_limits(&budgets, ZD_BUDGET_THUMBNAIL, 1024, 0) ==
             -22);
    ZD_CHECK(zd_budget_set_limits(&budgets, (enum zd_budget_kind)9, 1024,
                                  4) == -22);
    ZD_CHECK(zd_budget_set_limits(0, ZD_BUDGET_THUMBNAIL, 1024, 4) == -22);
    ZD_CHECK(zd_budget_set_limits(&budgets, ZD_BUDGET_ICON, 2048, 4) == 0);
    ZD_CHECK_EQ(budgets.kinds[ZD_BUDGET_ICON].budget_bytes, 2048ULL);
    ZD_CHECK_EQ(budgets.kinds[ZD_BUDGET_ICON].max_entries, 4U);
}

static void test_budget_lru_eviction(void) {
    struct zd_budgets budgets;
    uint64_t bytes = 0;
    uint32_t gen = 0;

    zd_budgets_init(&budgets);
    /* Thumbnail cache: 3 entries x 100 bytes within a 250 byte budget. */
    ZD_CHECK(zd_budget_set_limits(&budgets, ZD_BUDGET_THUMBNAIL, 250, 3) == 0);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_THUMBNAIL, 1,
                                          100, &gen) == 0);
    ZD_CHECK(zd_budget_commit(&budgets, ZD_BUDGET_THUMBNAIL, 1, 100, gen) == 0);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_THUMBNAIL, 2,
                                          100, &gen) == 0);
    ZD_CHECK(zd_budget_commit(&budgets, ZD_BUDGET_THUMBNAIL, 2, 100, gen) == 0);
    ZD_CHECK_EQ(zd_budget_used(&budgets, ZD_BUDGET_THUMBNAIL), 200ULL);
    /* Touch key 1 so key 2 becomes the least recently used. */
    ZD_CHECK(zd_budget_lookup(&budgets, ZD_BUDGET_THUMBNAIL, 1, &bytes) == 1);
    ZD_CHECK_EQ(bytes, 100ULL);
    ZD_CHECK(zd_budget_lookup(&budgets, ZD_BUDGET_THUMBNAIL, 99, &bytes) == 0);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_THUMBNAIL, 3,
                                          100, &gen) == 0);
    ZD_CHECK(zd_budget_commit(&budgets, ZD_BUDGET_THUMBNAIL, 3, 100, gen) == 0);
    /* Budget is 250: 200 + 100 exceeds it, so the LRU entry (key 2) is
     * evicted; key 1 survives because it was touched. */
    ZD_CHECK(zd_budget_lookup(&budgets, ZD_BUDGET_THUMBNAIL, 2, &bytes) == 0);
    ZD_CHECK(zd_budget_lookup(&budgets, ZD_BUDGET_THUMBNAIL, 1, &bytes) == 1);
    ZD_CHECK(zd_budget_lookup(&budgets, ZD_BUDGET_THUMBNAIL, 3, &bytes) == 1);
    ZD_CHECK_EQ(zd_budget_used(&budgets, ZD_BUDGET_THUMBNAIL), 200ULL);
    ZD_CHECK(budgets.stats.evictions >= 1ULL);
    /* Never over budget. */
    ZD_CHECK(zd_budget_used(&budgets, ZD_BUDGET_THUMBNAIL) <=
             budgets.kinds[ZD_BUDGET_THUMBNAIL].budget_bytes);
}

static void test_budget_entry_cap_and_oversize(void) {
    struct zd_budgets budgets;
    uint32_t gen = 0, i;

    zd_budgets_init(&budgets);
    ZD_CHECK(zd_budget_set_limits(&budgets, ZD_BUDGET_GLYPH, 10000, 2) == 0);
    for (i = 1; i <= 3; ++i) {
        ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_GLYPH, i, 10,
                                              &gen) == 0);
        ZD_CHECK(zd_budget_commit(&budgets, ZD_BUDGET_GLYPH, i, 10, gen) == 0);
    }
    /* Only 2 entries may exist even though the byte budget is large. */
    ZD_CHECK_EQ(budgets.kinds[ZD_BUDGET_GLYPH].entry_count, 2U);
    ZD_CHECK(zd_budget_lookup(&budgets, ZD_BUDGET_GLYPH, 1, 0) == 0);
    /* A resource bigger than its kind's whole budget is refused with -28
     * rather than evicting the cache for nothing. */
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_GLYPH, 9, 20000,
                                          &gen) == -28);
    ZD_CHECK_EQ(budgets.kinds[ZD_BUDGET_GLYPH].refusals, 1ULL);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_GLYPH, 0, 10,
                                          &gen) == -22);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_GLYPH, 5, 0,
                                          &gen) == -22);
}

static void test_budget_generation_budget_per_tick(void) {
    struct zd_budgets budgets;
    uint32_t gen = 0, i;

    zd_budgets_init(&budgets);
    /* At most 4 generations per tick across all kinds. */
    for (i = 0; i < budgets.budget_per_tick; ++i)
        ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_ICON,
                                              100 + i, 64, &gen) == 0);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_THUMBNAIL, 200,
                                          64, &gen) == -11);
    ZD_CHECK_EQ(budgets.stats.rate_limited, 1ULL);
    ZD_CHECK_EQ(budgets.stats.generated_this_tick,
                (uint64_t)budgets.budget_per_tick);
    /* The next tick restores the budget. */
    zd_budgets_advance_tick(&budgets);
    ZD_CHECK_EQ(budgets.stats.generated_this_tick, 0ULL);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_THUMBNAIL, 200,
                                          64, &gen) == 0);
}

static void test_budget_invalidate_and_clear(void) {
    struct zd_budgets budgets;
    uint32_t gen = 0;

    zd_budgets_init(&budgets);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_ICON, 7, 512,
                                          &gen) == 0);
    ZD_CHECK(zd_budget_commit(&budgets, ZD_BUDGET_ICON, 7, 512, gen) == 0);
    ZD_CHECK_EQ(zd_budget_used(&budgets, ZD_BUDGET_ICON), 512ULL);
    ZD_CHECK(zd_budget_invalidate(&budgets, ZD_BUDGET_ICON, 7) == 1);
    ZD_CHECK(zd_budget_invalidate(&budgets, ZD_BUDGET_ICON, 7) == 0);
    ZD_CHECK_EQ(zd_budget_used(&budgets, ZD_BUDGET_ICON), 0ULL);
    /* Clear one kind leaves other kinds alone. */
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_ICON, 8, 128,
                                          &gen) == 0);
    ZD_CHECK(zd_budget_commit(&budgets, ZD_BUDGET_ICON, 8, 128, gen) == 0);
    zd_budgets_advance_tick(&budgets);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_GLYPH, 9, 128,
                                          &gen) == 0);
    ZD_CHECK(zd_budget_commit(&budgets, ZD_BUDGET_GLYPH, 9, 128, gen) == 0);
    ZD_CHECK_EQ(zd_budget_clear_kind(&budgets, ZD_BUDGET_ICON), 1U);
    ZD_CHECK_EQ(zd_budget_used(&budgets, ZD_BUDGET_ICON), 0ULL);
    ZD_CHECK_EQ(zd_budget_used(&budgets, ZD_BUDGET_GLYPH), 128ULL);
}

static void test_budget_replace_in_place(void) {
    struct zd_budgets budgets;
    uint32_t gen = 0;
    uint64_t bytes = 0;

    zd_budgets_init(&budgets);
    ZD_CHECK(zd_budget_set_limits(&budgets, ZD_BUDGET_THUMBNAIL, 1000, 4) == 0);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_THUMBNAIL, 1,
                                          100, &gen) == 0);
    ZD_CHECK(zd_budget_commit(&budgets, ZD_BUDGET_THUMBNAIL, 1, 100, gen) == 0);
    zd_budgets_advance_tick(&budgets);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_THUMBNAIL, 1,
                                          300, &gen) == 0);
    ZD_CHECK(zd_budget_commit(&budgets, ZD_BUDGET_THUMBNAIL, 1, 300, gen) == 0);
    ZD_CHECK_EQ(budgets.kinds[ZD_BUDGET_THUMBNAIL].entry_count, 1U);
    ZD_CHECK_EQ(zd_budget_used(&budgets, ZD_BUDGET_THUMBNAIL), 300ULL);
    ZD_CHECK(zd_budget_lookup(&budgets, ZD_BUDGET_THUMBNAIL, 1, &bytes) == 1);
    ZD_CHECK_EQ(bytes, 300ULL);
}

static void test_budget_shrink_evicts(void) {
    struct zd_budgets budgets;
    uint32_t gen = 0, i;

    zd_budgets_init(&budgets);
    ZD_CHECK(zd_budget_set_limits(&budgets, ZD_BUDGET_ICON, 1000, 8) == 0);
    for (i = 1; i <= 4; ++i) {
        ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_ICON, i, 200,
                                              &gen) == 0);
        ZD_CHECK(zd_budget_commit(&budgets, ZD_BUDGET_ICON, i, 200, gen) == 0);
    }
    ZD_CHECK_EQ(zd_budget_used(&budgets, ZD_BUDGET_ICON), 800ULL);
    ZD_CHECK(zd_budget_set_limits(&budgets, ZD_BUDGET_ICON, 450, 8) == 0);
    ZD_CHECK(zd_budget_used(&budgets, ZD_BUDGET_ICON) <= 450ULL);
    ZD_CHECK(zd_budget_set_limits(&budgets, ZD_BUDGET_ICON, 0, 4) == 0);
    ZD_CHECK_EQ(zd_budget_used(&budgets, ZD_BUDGET_ICON), 0ULL);
    ZD_CHECK(zd_budget_reserve_generation(&budgets, ZD_BUDGET_ICON, 1, 1,
                                          &gen) == -28);
}

void zd_test_budgets_suite(void) {
    printf(" suite: resource-budgets\n");
    ZD_RUN(test_budget_defaults_and_limits);
    ZD_RUN(test_budget_lru_eviction);
    ZD_RUN(test_budget_entry_cap_and_oversize);
    ZD_RUN(test_budget_generation_budget_per_tick);
    ZD_RUN(test_budget_invalidate_and_clear);
    ZD_RUN(test_budget_replace_in_place);
    ZD_RUN(test_budget_shrink_evicts);
}
