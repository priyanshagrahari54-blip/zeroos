#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "zwin_parity_core.h"

static void test_night_light(void)
{
    struct zcolor_lut_rgb lut;
    zcolor_build_gamma_lut(6500U, 100U, 0U, &lut);
    assert(lut.r[255] == 255U && lut.g[255] == 255U && lut.b[255] == 255U);

    zcolor_build_gamma_lut(3400U, 80U, 50U, &lut);
    assert(lut.r[255] > lut.g[255] && lut.g[255] > lut.b[255]);
    assert(lut.b[255] < 120U);
}

static void test_audio_session_duck(void)
{
    struct zaud_mgr m;
    int s_music, s_call;
    zaud_mgr_init(&m);
    s_music = zaud_mgr_open(&m, 101U, ZAUD_ROLE_MEDIA, 256U);
    s_call  = zaud_mgr_open(&m, 202U, ZAUD_ROLE_COMM_CALL, 256U);
    assert(s_music >= 0 && s_call >= 0);
    assert(zaud_mgr_effective_vol_q8(&m, s_music) == 256U);

    zaud_mgr_set_comm_active(&m, 1);
    /* Music auto-ducks by 80% -> ~51/256; call stays at full 256. */
    assert(zaud_mgr_effective_vol_q8(&m, s_music) <= 52U);
    assert(zaud_mgr_effective_vol_q8(&m, s_call) == 256U);

    zaud_mgr_update_peak(&m, s_music, -12345);
    assert(m.sess[s_music].peak_abs == 12345U);

    m.master_mute = 1U;
    assert(zaud_mgr_effective_vol_q8(&m, s_call) == 0U);
}

static void test_usb_pnp_uvc(void)
{
    assert(zusb_classify_pnp_iface(0x0EU, 0x01U, 0U) == ZUSB_PNP_UVC_CONTROL);
    assert(zusb_classify_pnp_iface(0x0EU, 0x02U, 0U) == ZUSB_PNP_UVC_STREAM);
    assert(zusb_classify_pnp_iface(0x01U, 0x01U, 0U) == ZUSB_PNP_UAC_CONTROL);
    assert(zusb_classify_pnp_iface(0x07U, 0x01U, 2U) == ZUSB_PNP_PRINTER);

    uint8_t pkt[12] = { 12U, 0x07U, 0x78U, 0x56U, 0x34U, 0x12U };
    struct zuvc_hdr h;
    assert(zuvc_parse_payload_hdr(pkt, sizeof(pkt), &h) == 0);
    assert(h.fid == 1U && h.eof == 1U && h.has_pts == 1U && h.pts == 0x12345678U);
}

static void test_power_snap_watchdog(void)
{
    struct zpower_status ps;
    zpower_eval(600U, 4000U, 1200U, 0, 0, ZLID_SLEEP_S3, 80U, &ps);
    assert(ps.soc_pct == 15U && ps.saver_on == 1U && ps.eta_minutes == 30U);
    assert(ps.action == ZPWR_ACT_BATTERY_SAVER && ps.charge_cap_pct == 80U);
    zpower_eval(120U, 4000U, 1200U, 0, 0, ZLID_SLEEP_S3, 60U, &ps);
    assert(ps.action == ZPWR_ACT_CRITICAL_S3);
    zpower_eval(3000U, 4000U, 0U, 1, 1, ZLID_SLEEP_S3, 60U, &ps);
    assert(ps.action == ZPWR_ACT_CRITICAL_S3);

    struct zrect_i32 r;
    assert(zwin_compute_snap_rect(1366, 768, 40, 4, ZSNAP_LEFT_HALF, &r) == 0);
    assert(r.x == 4 && r.w == 677 && r.h == 720);
    assert(zwin_scale_dpi(100, 125U) == 125);
    assert(zwin_scale_dpi(100, 150U) == 150);

    struct zdrv_watchdog wd;
    zdrv_wd_init(&wd);
    assert(zdrv_wd_record_fault(&wd, 1U, 0x10U, 0U, 1000ULL) == 250);
    assert(zdrv_wd_record_fault(&wd, 1U, 0x10U, 1U, 2000ULL) == 500);
    assert(zdrv_wd_record_fault(&wd, 1U, 0x10U, 2U, 3000ULL) == 1000);
    assert(zdrv_wd_record_fault(&wd, 1U, 0x10U, 3U, 4000ULL) == 2000);
    assert(zdrv_wd_record_fault(&wd, 1U, 0x10U, 4U, 5000ULL) == 4000);
    assert(zdrv_wd_record_fault(&wd, 1U, 0x10U, 5U, 6000ULL) == -1 && wd.disabled == 1U);
    assert(wd.count == 6U);
}

int main(void)
{
    test_night_light();
    test_audio_session_duck();
    test_usb_pnp_uvc();
    test_power_snap_watchdog();
    printf("zwin-parity-core-test: PASS (nightlight+ducking+uvc/uac+power+snap/dpi+wdog)\n");
    return 0;
}
