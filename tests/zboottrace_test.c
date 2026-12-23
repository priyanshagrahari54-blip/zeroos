#include <assert.h>
#include <stdio.h>
#include "zboottrace.h"

static struct zboottrace_plan plan;

int main(void) {
    zboottrace_init(&plan, 42U);
    assert(zboottrace_valid_for_generation(&plan, 42U) == 0);

    /* Record out-of-order boot reads including adjacent/overlapping extents. */
    assert(zboottrace_record(&plan, 500ULL, 16U) == 0);
    assert(zboottrace_record(&plan, 100ULL, 8U) == 0);
    assert(zboottrace_record(&plan, 108ULL, 8U) == 0); /* merges with 100..108 */
    assert(zboottrace_record(&plan, 104ULL, 16U) == 0); /* extends to 100..120 */
    assert(zboottrace_record(&plan, 300ULL, 32U) == 0);

    assert(plan.count == 3U);
    assert(plan.total_sectors == 16U + 20U + 32U);

    assert(zboottrace_finalize_sorted(&plan) == 0);
    assert(zboottrace_valid_for_generation(&plan, 42U) == 1);
    assert(zboottrace_valid_for_generation(&plan, 43U) == 0);

    /* Strictly ascending LBA order after finalize. */
    assert(plan.extents[0].lba == 100ULL && plan.extents[0].sectors == 20U);
    assert(plan.extents[1].lba == 300ULL && plan.extents[1].sectors == 32U);
    assert(plan.extents[2].lba == 500ULL && plan.extents[2].sectors == 16U);

    /* Reject recording after finalize and reject overflow-prone LBAs. */
    assert(zboottrace_record(&plan, 600ULL, 8U) == -1);
    zboottrace_init(&plan, 1U);
    assert(zboottrace_record(&plan, 0xFFFFFFFFFFFFFFF8ULL, 16U) == -1);

    /* Total sector cap enforced cleanly. */
    for (uint32_t i = 0; i < 64U; ++i)
        assert(zboottrace_record(&plan, (uint64_t)i * 2048ULL, 1024U) == 0);
    assert(plan.total_sectors <= ZBOOTTRACE_MAX_TOTAL_SECTORS);

    puts("zboottrace-test: PASS");
    return 0;
}
