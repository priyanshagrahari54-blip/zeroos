#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "zcdm_core.h"

int main(void) {
    /* 1. Default Lenovo G560 (no certified CDM, no TEE, no HDCP cert) -> REFUSED. */
    struct zcdm_platform_caps g560 = { 0U, 0U, 0U, 0U };
    struct zcdm_host h;
    zcdm_host_init(&h, &g560);
    assert(h.security_level == ZCDM_LEVEL_NONE);
    uint32_t sid = 0U;
    assert(zcdm_create_session(&h, &sid) == -1);
    assert(h.refusals_unlicensed == 1U);
    uint16_t mw = 99U, mh = 99U;
    zcdm_max_allowed_resolution(ZCDM_LEVEL_NONE, &mw, &mh);
    assert(mw == 0U && mh == 0U);

    /* 2. Licensed SW CDM (L3) -> capped at 720p, refuses 1080p/4K. */
    struct zcdm_platform_caps l3 = { 1U, 0U, 0U, 0U };
    zcdm_host_init(&h, &l3);
    assert(h.security_level == ZCDM_LEVEL_SW_L3);
    assert(zcdm_create_session(&h, &sid) == 0);
    uint8_t dummy_lic[20];
    memset(dummy_lic, 0x5AU, sizeof(dummy_lic));
    assert(zcdm_update_license(&h, sid, dummy_lic, sizeof(dummy_lic)) == 0);
    assert(zcdm_can_play_res(&h, sid, 1280U, 720U) == 1);
    assert(zcdm_can_play_res(&h, sid, 1920U, 1080U) == 0);
    assert(zcdm_close_session(&h, sid) == 0);

    /* 3. Licensed HW L1 + TEE + HDCP 2.2 -> lawful 4K permitted. */
    struct zcdm_platform_caps l1_22 = { 1U, 1U, 22U, 1U };
    zcdm_host_init(&h, &l1_22);
    assert(h.security_level == ZCDM_LEVEL_HW_L1_22);
    assert(zcdm_create_session(&h, &sid) == 0);
    assert(zcdm_update_license(&h, sid, dummy_lic, sizeof(dummy_lic)) == 0);
    assert(zcdm_can_play_res(&h, sid, 3840U, 2160U) == 1);
    assert(zcdm_close_session(&h, sid) == 0);

    puts("zcdm-core-test: PASS");
    return 0;
}
