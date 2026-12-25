#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "zdrv_d5_core.h"

int main(void)
{
    struct zd5_audit_stats st;
    struct zd5_blob_check bc;
    const char *fb = NULL;
    uint8_t blank[128];
    uint8_t erased[128];
    uint8_t valid[128];
    uint32_t i;

    zd5_init();

    /* Every Stage D5 capability must fail closed with spoof_allowed==0 + fallback. */
    for (i = 0U; i < (uint32_t)ZD5_CAP_COUNT; ++i) {
        const struct zd5_cap_entry *e = zd5_get_entry((enum zd5_cap_id)i);
        assert(e != NULL);
        assert(e->spoof_allowed == 0U);
        assert(e->has_fallback == 1U);
        fb = NULL;
        assert(zd5_request_cap((enum zd5_cap_id)i, &fb) == -1);
        assert(fb != NULL && fb[0] != '\0');
    }
    assert(zd5_get_entry((enum zd5_cap_id)99) == NULL);

    zd5_get_audit(&st);
    assert(st.total_caps == ZD5_CAP_COUNT);
    assert(st.fallbacks_ready == ZD5_CAP_COUNT);
    assert(st.blocked_requests == ZD5_CAP_COUNT);
    assert(st.license_required == 3U);
    assert(st.missing_blob == 1U);
    assert(st.safety_locked == 1U);
    assert(st.out_of_scope == 1U);
    assert(st.hw_absent == 1U);

    /* User-supplied brcmsmac blob validator rejects blank/erased/tiny, hashes valid. */
    memset(blank, 0x00, sizeof(blank));
    memset(erased, 0xFF, sizeof(erased));
    for (i = 0U; i < sizeof(valid); ++i) {
        valid[i] = (uint8_t)(i * 37U + 11U);
    }
    assert(zd5_validate_user_blob(blank, sizeof(blank), &bc) == -1 && bc.accepted == 0U);
    assert(zd5_validate_user_blob(erased, sizeof(erased), &bc) == -1 && bc.accepted == 0U);
    assert(zd5_validate_user_blob(valid, 16U, &bc) == -1);
    assert(zd5_validate_user_blob(valid, sizeof(valid), &bc) == 0);
    assert(bc.accepted == 1U && bc.status == ZD5_ST_PENDING_VERIFY && bc.fnv1a_64 != 0ULL);

    printf("zdrv-d5-core-test: PASS (caps=%u blocked=%u fallbacks=%u no-spoof=1)\n",
           st.total_caps, st.blocked_requests, st.fallbacks_ready);
    return 0;
}
