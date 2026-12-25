#include "zdrv_unified_selftest.h"

#include "i915_ironlake_core.h"
#include "audio_core.h"
#include "touchpad_g560_core.h"
#include "zbt_core.h"
#include "zdrv_d2_core.h"
#include "zdrv_d3_core.h"
#include "zdrv_d5_core.h"
#include "zwin_parity_core.h"
#include "zd5_open_stack_core.h"
#include "znextgen_core.h"
#include "zopen_d5_scratch.h"
#include "zdrv_turbo_core.h"
#include "zdrv_mature_core.h"

static void put_le16_u(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32_u(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void put_be32_u(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xFFU);
    p[1] = (uint8_t)((v >> 16) & 0xFFU);
    p[2] = (uint8_t)((v >> 8) & 0xFFU);
    p[3] = (uint8_t)(v & 0xFFU);
}

static void zero_mem(void *p, uint32_t n)
{
    uint8_t *b = (uint8_t *)p;
    for (uint32_t i = 0U; i < n; ++i) b[i] = 0U;
}

static int suite_d1(void)
{
    uint8_t edid[128];
    struct ilk_edid_mode mode;
    struct ilk_dual_pipe_plan dp;
    struct ilk_tdr_ctx tdr;
    uint8_t sum = 0U;
    int16_t s0[64], s1[64], mix[64], res[128];
    struct zaudio_stream_in ins[2];
    struct touchpad_inertia_state tin;
    struct zbt_profile_fsm bt;

    zero_mem(edid, sizeof(edid));
    edid[1] = 0xFFU; edid[2] = 0xFFU; edid[3] = 0xFFU;
    edid[4] = 0xFFU; edid[5] = 0xFFU; edid[6] = 0xFFU;
    edid[18] = 1U; edid[19] = 3U;
    edid[54] = 0x3EU; edid[55] = 0x1CU;
    edid[56] = 0x56U; edid[57] = 0xA0U; edid[58] = 0x50U;
    edid[59] = 0x00U; edid[60] = 0x16U; edid[61] = 0x30U;
    for (uint32_t i = 0U; i < 127U; ++i) sum = (uint8_t)(sum + edid[i]);
    edid[127] = (uint8_t)(0U - sum);
    if (ilk_parse_edid_preferred(edid, &mode) != 0 || mode.width != 1366U) return -1;
    if (ilk_plan_dual_pipe(1366U, 768U, 1920U, 1080U, ILK_MULTI_EXTEND_RIGHT, &dp) != 0) return -1;
    ilk_tdr_init(&tdr, 2000U, 3U);
    if (ilk_tdr_tick(&tdr, 10U, 100U, 0U) != ILK_TDR_NONE) return -1;

    for (uint32_t i = 0U; i < 64U; ++i) { s0[i] = 1000; s1[i] = 500; }
    ins[0].pcm_lr = s0; ins[0].vol_q8 = 256U; ins[0].muted = 0U; ins[0].reserved = 0U;
    ins[1].pcm_lr = s1; ins[1].vol_q8 = 128U; ins[1].muted = 0U; ins[1].reserved = 0U;
    if (zaudio_mix_streams(ins, 2U, mix, 32U) != 0) return -1;
    if (zaudio_resample_stereo_q16(mix, 32U, 44100U, res, 64U, 48000U) <= 0) return -1;

    touchpad_inertia_init(&tin, 220U);
    (void)touchpad_inertia_step(&tin, 1, -20);
    (void)touchpad_inertia_step(&tin, 0, 0);
    if (!tin.active) return -1;

    zbt_audio_profile_init(&bt);
    if (zbt_audio_profile_step(&bt, 1, 0) != ZBT_PROF_A2DP_MUSIC) return -1;
    if (zbt_audio_profile_step(&bt, 1, 1) != ZBT_PROF_HFP_CALL) return -1;
    return 0;
}

static int suite_d2(void)
{
    uint8_t frame[95], snonce[32], tx = 0U;
    struct zwpa_eapol_key rx;
    struct zwpa_hs_ctx hs;
    uint8_t rndis[44 + 32];
    uint32_t off = 0U, rlen = 0U;
    uint8_t xrep[20];
    struct zgamepad_state gp;
    struct zcpu_pstate_plan ps;
    struct zs3_suspend_ctx s3;

    zero_mem(frame, sizeof(frame));
    zero_mem(snonce, sizeof(snonce));
    frame[0] = 2U; frame[1] = 0x00U; frame[2] = 0x88U; frame[12] = 1U;
    if (zwpa_parse_eapol_key(frame, sizeof(frame), &rx) != 0) return -1;
    zwpa_hs_init(&hs, snonce);
    if (zwpa_hs_on_rx(&hs, &rx, 0, &tx) != 0 || tx != 2U) return -1;
    if (zwpa_hs_on_rx(&hs, &rx, 1, &tx) != -1) return -1; /* Replay blocked */
    frame[1] = 0x03U; frame[2] = 0xC8U; frame[12] = 2U;
    if (zwpa_parse_eapol_key(frame, sizeof(frame), &rx) != 0) return -1;
    if (zwpa_hs_on_rx(&hs, &rx, 1, &tx) != 0 || hs.state != ZWPA_ST_INSTALLED) return -1;

    zero_mem(rndis, sizeof(rndis));
    if (zusb_rndis_encode_hdr(32U, rndis) != 44) return -1;
    if (zusb_rndis_decode_hdr(rndis, sizeof(rndis), &off, &rlen) != 0 || rlen != 32U) return -1;

    zero_mem(xrep, sizeof(xrep));
    xrep[0] = 0x00U; xrep[1] = 0x14U; xrep[2] = 0x01U;
    if (zgamepad_parse_xinput(xrep, 4000, &gp) != 0 || gp.buttons != 1U) return -1;

    zcpu_plan_pstate_p6100(90U, 55U, 1, 0, &ps);
    if (ps.mult != ZCPU_P6100_MAX_MULT) return -1;
    zs3_init(&s3);
    while (zs3_next_suspend_stage(&s3) >= 0) {
        if (zs3_mark_suspended(&s3, (enum zs3_stage)zs3_next_suspend_stage(&s3), 1) != 0) return -1;
    }
    while (zs3_next_resume_stage(&s3) >= 0) {
        if (zs3_mark_resumed(&s3, (enum zs3_stage)zs3_next_resume_stage(&s3), 1) != 0) return -1;
    }
    return (s3.cycles_ok == 1U) ? 0 : -1;
}

static int suite_d3(void)
{
    uint8_t sec[512];
    struct zfs_volume vol;
    uint64_t lba = 0ULL;
    const uint8_t sps720[] = { 0x67, 0x42, 0xE0, 0x1F, 0xDA, 0x01, 0x40, 0x16, 0xEC, 0x04, 0x40 };
    struct zh264_sps sps;
    struct zh264_dpb dpb;
    static struct zram_pf_slot slots[2];
    static uint8_t arena[4096];
    static uint8_t pg[ZAMF_PAGE_SIZE], out[ZAMF_PAGE_SIZE];
    struct zram_pf_pool pool;

    zero_mem(sec, sizeof(sec));
    put_le16_u(sec + 11, 512U); sec[13] = 8U; put_le16_u(sec + 14, 32U);
    sec[16] = 2U; put_le32_u(sec + 32, 1000000U);
    put_le32_u(sec + 36, 1024U); put_le32_u(sec + 44, 2U);
    sec[510] = 0x55U; sec[511] = 0xAAU;
    if (zfs_probe_boot_sector(sec, &vol) != 0) return -1;
    if (zfs_cluster_to_lba(&vol, 2U, &lba) != 0 || lba != 2080ULL) return -1;

    if (zh264_parse_sps(sps720, sizeof(sps720), &sps) != 0 || sps.width_px != 1280U) return -1;
    zh264_dpb_init(&dpb, 4U);
    if (zh264_dpb_push(&dpb, 0U, 0U, 1) != 0) return -1;

    for (uint32_t i = 0U; i < ZAMF_PAGE_SIZE; ++i) pg[i] = 0x5AU;
    zram_pf_init(&pool, slots, 2U, arena, sizeof(arena));
    if (zram_pf_store_page(&pool, 0x8000ULL, pg) < 0) return -1;
    if (zram_pf_fault_in(&pool, 0x8000ULL, out) != 0 || out[4095] != 0x5AU) return -1;
    return 0;
}

static int suite_d5_gate(void)
{
    struct zd5_audit_stats st;
    const char *fb = (const char *)0;
    zd5_init();
    for (uint32_t i = 0U; i < (uint32_t)ZD5_CAP_COUNT; ++i) {
        if (zd5_request_cap((enum zd5_cap_id)i, &fb) != -1 || !fb) return -1;
    }
    zd5_get_audit(&st);
    return (st.blocked_requests == ZD5_CAP_COUNT && st.fallbacks_ready == ZD5_CAP_COUNT) ? 0 : -1;
}

static int suite_win_parity_57(void)
{
    struct zcolor_lut_rgb lut;
    struct zaud_mgr am;
    int s_m;
    struct zpower_status ps;
    struct zrect_i32 rc;
    struct zdrv_watchdog wd;

    zcolor_build_gamma_lut(3400U, 90U, 40U, &lut);
    if (lut.r[255] <= lut.b[255]) return -1;
    zaud_mgr_init(&am);
    s_m = zaud_mgr_open(&am, 1U, ZAUD_ROLE_MEDIA, 256U);
    zaud_mgr_set_comm_active(&am, 1);
    if (zaud_mgr_effective_vol_q8(&am, s_m) > 52U) return -1;
    zpower_eval(600U, 4000U, 1200U, 0, 0, ZLID_SLEEP_S3, 80U, &ps);
    if (!ps.saver_on) return -1;
    if (zwin_compute_snap_rect(1366, 768, 40, 4, ZSNAP_LEFT_HALF, &rc) != 0) return -1;
    zdrv_wd_init(&wd);
    return (zdrv_wd_record_fault(&wd, 1U, 1U, 0U, 100ULL) == 250) ? 0 : -1;
}

static int suite_open_stack_58(void)
{
    int16_t pcm[4] = { 8000, 0, 8000, 0 };
    struct zbinaural_cfg bc = { 30, 64U, 256U };
    uint8_t key[ZEROOS_POLY1305_KEY_LEN];
    const uint8_t payload[16] = "ZPKG-SELFTEST-01";
    struct zpkg_manifest m;
    uint8_t exe[256];
    struct zpe_info pi;
    uint8_t fw[8 + 8];
    struct zbrcm_fw_summary fws;

    zbinaural_pan_crossfeed(pcm, 2U, &bc);
    if (pcm[1] <= 0) return -1;
    for (uint32_t i = 0U; i < sizeof(key); ++i) key[i] = 0x22U;
    zero_mem(&m, sizeof(m));
    m.magic = ZPKG_MAGIC; m.payload_len = sizeof(payload);
    zeroos_poly1305(key, payload, sizeof(payload), m.tag);
    if (zpkg_verify_manifest(&m, payload, sizeof(payload), key) != 0) return -1;

    zero_mem(exe, sizeof(exe));
    exe[0] = 'M'; exe[1] = 'Z'; put_le32_u(exe + 0x3C, 0x80U);
    exe[0x80] = 'P'; exe[0x81] = 'E';
    put_le16_u(exe + 0x84, ZPE_MACHINE_AMD64);
    put_le16_u(exe + 0x94, 112U); put_le16_u(exe + 0x98, 0x020BU);
    if (zpe_inspect_header(exe, sizeof(exe), &pi) != ZPE_ERR_UNSUPPORTED_RUNTIME) return -1;

    zero_mem(fw, sizeof(fw));
    fw[0] = ZBRCM_FW_TYPE_UCODE; put_be32_u(fw + 4, 8U);
    return (zbrcm_parse_fw_container(fw, sizeof(fw), &fws) == 0 && fws.valid) ? 0 : -1;
}

static int suite_nextgen_60(void)
{
    struct zring_sqe sq[8], sqo;
    struct zring_cqe cq[8], cqo;
    struct zring_ctx rc;
    const uint8_t s123[9] = { '1','2','3','4','5','6','7','8','9' };
    const struct zbpf_insn prog[2] = {
        { ZBPF_MOV_IMM, 0U, 0U, 0U, 42U },
        { ZBPF_RET_R0,  0U, 0U, 0U, 0U }
    };
    struct zapp_result ar;
    uint32_t px[8];

    if (zring_init(&rc, sq, cq, 8U) != 0) return -1;
    zero_mem(&sqo, sizeof(sqo)); sqo.op = ZRING_OP_READ; sqo.user_data = 77ULL;
    if (zring_submit(&rc, &sqo) != 0) return -1;
    if (zring_pop_sqe(&rc, &sqo) != 0 || sqo.user_data != 77ULL) return -1;
    if (zring_push_cqe(&rc, 77ULL, 4096) != 0) return -1;
    if (zring_poll_cqe(&rc, &cqo) != 0 || cqo.res != 4096) return -1;
    if (zbpf_verify(prog, 2U) != 0) return -1;
    if (zapp_run_sandboxed(prog, 2U, ZAPP_CAP_DISPLAY, ZAPP_CAP_DISPLAY, 16U, &ar) != 0 || ar.exit_code != 42) return -1;
    if (zcrc32c_fast(s123, 9U, 0U) != 0xE3069283U) return -1;
    zfb_fill_xrgb_fast64(px, 8U, 0x00112233U);
    return (px[7] == 0x00112233U) ? 0 : -1;
}

static int suite_open_d5_61(void)
{
    const uint8_t abc[3] = { 'a', 'b', 'c' };
    const uint8_t expect[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    uint8_t dig[32];
    struct zima_state enc, dec;
    const struct zsvm_insn prog[4] = {
        { ZSVM_PUSH, {0}, 6 }, { ZSVM_PUSH, {0}, 7 }, { ZSVM_MUL, {0}, 0 }, { ZSVM_RET, {0}, 0 }
    };
    int32_t out = 0;

    zsha256_hash(abc, 3U, dig);
    if (zsha256_equal_ct(dig, expect) != 1) return -1;
    zima_init(&enc); zima_init(&dec);
    (void)zima_decode_sample(&dec, zima_encode_sample(&enc, 1000));
    return (zsvm_exec(prog, 4U, 10U, &out) == 0 && out == 42) ? 0 : -1;
}

static int suite_turbo_62(void)
{
    struct zampdu_reorder amp;
    struct zbql_napi bql;
    struct zgpu_sched gs;
    struct zreadahead ra;
    uint8_t prio = 0U;
    uint32_t seq = 0U;
    uint64_t pref = 0ULL;

    zampdu_init(&amp, 10U);
    if (zampdu_accept(&amp, 11U) != 0U || zampdu_accept(&amp, 10U) != 2U) return -1;
    zbql_init(&bql, 4096U, 65536U);
    if (zbql_can_queue(&bql, 1500U) != 1) return -1;
    zbql_on_complete(&bql, 1500U);
    zgpu_sched_init(&gs);
    if (zgpu_sched_submit(&gs, ZGPU_PRIO_UI_COMP, &seq) != 0) return -1;
    if (zgpu_sched_pick(&gs, &prio, &seq) != 1 || prio != ZGPU_PRIO_UI_COMP) return -1;
    zra_init(&ra);
    (void)zra_predict(&ra, 100ULL, 8U, &pref);
    return (zra_predict(&ra, 108ULL, 8U, &pref) == 8U) ? 0 : -1;
}

static int suite_mature_63(void)
{
    struct zgov_state gov;
    const uint64_t pages[3] = { 0x10000ULL, 0x11000ULL, 0x12000ULL };
    struct zsg_entry segs[4];
    struct zspsc_q q;
    uint64_t ev = 0ULL;
    struct zqos_bucket tb;
    struct zpace_ctx pc;
    uint32_t d[2] = { 0x00FF0000U, 0x0000FF00U };
    uint32_t s[2] = { 0x000000FFU, 0x00FF0000U };
    struct zwdt_drv wd;

    zgov_init(&gov);
    if (zgov_step(&gov, 90U, 99U, 1) != ZGOV_THROTTLE) return -1;
    if (zsg_coalesce(pages, 3U, 4096U, 65536U, segs, 4U) != 1U) return -1;
    zspsc_init(&q);
    if (zspsc_push(&q, 123ULL) != 0 || zspsc_pop(&q, &ev) != 1 || ev != 123ULL) return -1;
    zqos_init(&tb, 100U, 10U, 0ULL);
    if (zqos_allow(&tb, 50U, 0ULL) != 1) return -1;
    zpace_init(&pc, 16666U);
    if (zpace_step(&pc, 16000U) != 0) return -1;
    zblend_xrgb50_fast64(d, s, 2U);
    if (d[0] != 0x007F007FU) return -1;
    zwdt_init(&wd);
    return (zwdt_record_fault(&wd, 0ULL) == ZWDT_RESTART) ? 0 : -1;
}

int zdrv_unified_run_all(struct zust_report *out)
{
    uint32_t pass = 0U, fail = 0U;
    uint8_t cnt = 0U;

    if (suite_d1() == 0)            { pass |= ZUST_BIT_D1_DISPLAY_AUDIO_TP; cnt++; } else fail |= ZUST_BIT_D1_DISPLAY_AUDIO_TP;
    if (suite_d2() == 0)            { pass |= ZUST_BIT_D2_WPA_USB_POWER;    cnt++; } else fail |= ZUST_BIT_D2_WPA_USB_POWER;
    if (suite_d3() == 0)            { pass |= ZUST_BIT_D3_FS_H264_ZRAM;     cnt++; } else fail |= ZUST_BIT_D3_FS_H264_ZRAM;
    if (suite_d5_gate() == 0)       { pass |= ZUST_BIT_D5_NO_SPOOF_GATE;    cnt++; } else fail |= ZUST_BIT_D5_NO_SPOOF_GATE;
    if (suite_win_parity_57() == 0) { pass |= ZUST_BIT_WIN_PARITY_57;       cnt++; } else fail |= ZUST_BIT_WIN_PARITY_57;
    if (suite_open_stack_58() == 0) { pass |= ZUST_BIT_D5_OPEN_STACK_58;    cnt++; } else fail |= ZUST_BIT_D5_OPEN_STACK_58;
    if (suite_nextgen_60() == 0)    { pass |= ZUST_BIT_NEXTGEN_60;          cnt++; } else fail |= ZUST_BIT_NEXTGEN_60;
    if (suite_open_d5_61() == 0)    { pass |= ZUST_BIT_OPEN_D5_SCRATCH_61;  cnt++; } else fail |= ZUST_BIT_OPEN_D5_SCRATCH_61;
    if (suite_turbo_62() == 0)      { pass |= ZUST_BIT_TURBO_62;            cnt++; } else fail |= ZUST_BIT_TURBO_62;
    if (suite_mature_63() == 0)     { pass |= ZUST_BIT_MATURE_63;           cnt++; } else fail |= ZUST_BIT_MATURE_63;

    if (out) {
        out->pass_mask = pass;
        out->fail_mask = fail;
        out->passed = cnt;
        out->total = ZUST_TOTAL_SUITES;
        out->all_ok = (pass == ZUST_ALL_BITS && fail == 0U) ? 1U : 0U;
        out->reserved = 0U;
    }
    return (pass == ZUST_ALL_BITS && fail == 0U) ? 0 : -1;
}
