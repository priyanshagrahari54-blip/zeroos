#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "zdrv_d2_core.h"

static void test_wpa2(void)
{
    uint8_t frame[95];
    struct zwpa_eapol_key rx;
    struct zwpa_hs_ctx ctx;
    uint8_t snonce[32];
    uint8_t tx = 0U;
    uint8_t m1[16] = {1}, m2[16] = {1};

    memset(frame, 0, sizeof(frame));
    memset(snonce, 0xA5, sizeof(snonce));
    assert(zwpa_mic_equal_ct(m1, m2) == 1);
    m2[15] = 2;
    assert(zwpa_mic_equal_ct(m1, m2) == 0);

    /* Message 1: RSN=2, key_info = Pairwise | ACK (0x0088), replay=10 */
    frame[0] = 2U;
    frame[1] = 0x00U; frame[2] = 0x88U;
    frame[12] = 10U;
    memset(frame + 13, 0x5A, 32);
    assert(zwpa_parse_eapol_key(frame, sizeof(frame), &rx) == 0);
    assert(rx.replay_counter == 10ULL);

    zwpa_hs_init(&ctx, snonce);
    assert(zwpa_hs_on_rx(&ctx, &rx, 0, &tx) == 0 && tx == 2U);
    assert(ctx.state == ZWPA_ST_WAIT_M3 && ctx.anonce[0] == 0x5AU);

    /* Replay rejection: same replay_counter=10 must fail closed. */
    assert(zwpa_hs_on_rx(&ctx, &rx, 1, &tx) == -1);

    /* Message 3: Pairwise|Install|ACK|MIC|Secure (0x03C8), replay=11 */
    frame[1] = 0x03U; frame[2] = 0xC8U;
    frame[12] = 11U;
    assert(zwpa_parse_eapol_key(frame, sizeof(frame), &rx) == 0);
    assert(zwpa_hs_on_rx(&ctx, &rx, 1, &tx) == 0 && tx == 4U);
    assert(ctx.state == ZWPA_ST_INSTALLED && ctx.ptk_installed == 1U);
}

static void test_usb_classes(void)
{
    uint8_t pkt[44 + 64];
    uint32_t off = 0U, len = 0U;
    assert(zusb_classify_net_iface(0x02U, 0x06U, 0x00U) == ZUSB_NET_CDC_ECM);
    assert(zusb_classify_net_iface(0x02U, 0x0DU, 0x00U) == ZUSB_NET_CDC_NCM);
    assert(zusb_classify_net_iface(0xE0U, 0x01U, 0x03U) == ZUSB_NET_RNDIS);
    assert(zusb_classify_net_iface(0x03U, 0x01U, 0x01U) == ZUSB_NET_NONE);

    memset(pkt, 0xCC, sizeof(pkt));
    assert(zusb_rndis_encode_hdr(64U, pkt) == 44);
    assert(zusb_rndis_decode_hdr(pkt, sizeof(pkt), &off, &len) == 0);
    assert(off == 44U && len == 64U);
    assert(zusb_rndis_decode_hdr(pkt, 50U, &off, &len) == -1); /* truncated */

    assert(zusb_is_xinput_iface(0xFFU, 0x5DU, 0x01U) == 1);
    uint8_t rep[20] = {0};
    struct zgamepad_state gp;
    rep[0] = 0x00U; rep[1] = 0x14U;
    rep[2] = 0x10U; /* Start button */
    rep[4] = 200U;  /* LT */
    rep[6] = 0x00U; rep[7] = 0x40U; /* lx = +16384 */
    rep[8] = 0x20U; rep[9] = 0x00U; /* ly = +32 (inside deadzone) */
    assert(zgamepad_parse_xinput(rep, 4000, &gp) == 0);
    assert(gp.buttons == 0x10U && gp.lt == 200U && gp.lx == 16384 && gp.ly == 0);
}

static void test_power_s3(void)
{
    struct zcpu_pstate_plan ps;
    zcpu_plan_pstate_p6100(10U, 50U, 1, 0, &ps);
    assert(ps.mult == ZCPU_P6100_MIN_MULT && ps.thermal_capped == 0U);
    zcpu_plan_pstate_p6100(95U, 55U, 1, 0, &ps);
    assert(ps.mult == ZCPU_P6100_MAX_MULT && ps.msr_perf_ctl == (15ULL << 8));
    zcpu_plan_pstate_p6100(95U, 86U, 1, 1, &ps);
    assert(ps.mult == ZCPU_P6100_MIN_MULT && ps.thermal_capped == 1U);

    assert(zcpu_pick_cstate(5000U, 1) == ZCPU_C0_ACTIVE);
    assert(zcpu_pick_cstate(50U, 0) == ZCPU_C1_HALT);
    assert(zcpu_pick_cstate(500U, 0) == ZCPU_C3_SLEEP);
    assert(zcpu_pick_cstate(5000U, 0) == ZCPU_C6_DEEP);

    struct zs3_suspend_ctx s3;
    zs3_init(&s3);
    assert(zs3_next_suspend_stage(&s3) == ZS3_INPUT);
    while (zs3_next_suspend_stage(&s3) >= 0) {
        assert(zs3_mark_suspended(&s3, (enum zs3_stage)zs3_next_suspend_stage(&s3), 1) == 0);
    }
    assert(s3.phase == 2U);
    assert(zs3_next_resume_stage(&s3) == ZS3_EC);
    while (zs3_next_resume_stage(&s3) >= 0) {
        assert(zs3_mark_resumed(&s3, (enum zs3_stage)zs3_next_resume_stage(&s3), 1) == 0);
    }
    assert(s3.phase == 0U && s3.cycles_ok == 1U);
}

int main(void)
{
    test_wpa2();
    test_usb_classes();
    test_power_s3();
    printf("zdrv-d2-core-test: PASS (wpa2+rndis+xinput+pstate/cstate+s3)\n");
    return 0;
}
