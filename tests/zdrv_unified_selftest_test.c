#include <assert.h>
#include <stdio.h>

#include "zdrv_unified_selftest.h"

int main(void)
{
    struct zust_report r;
    int rc = zdrv_unified_run_all(&r);
    if (rc != 0) {
        fprintf(stderr, "zdrv-unified-selftest: FAIL pass=0x%02x fail=0x%02x (%u/%u)\n",
                r.pass_mask, r.fail_mask, r.passed, r.total);
    }
    assert(rc == 0);
    assert(r.all_ok == 1U);
    assert(r.passed == ZUST_TOTAL_SUITES && r.total == ZUST_TOTAL_SUITES);
    assert(r.pass_mask == ZUST_ALL_BITS && r.fail_mask == 0U);
    printf("zdrv-unified-selftest: PASS (%u/%u suites mask=0x%02x)\n",
           r.passed, r.total, r.pass_mask);
    return 0;
}
