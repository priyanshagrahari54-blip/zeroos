#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "zdecode_ll_core.h"

static void put_bit(uint8_t *buf, uint32_t *bit_pos, uint8_t bit) {
    uint32_t byte = *bit_pos >> 3;
    uint32_t off = 7U - (*bit_pos & 7U);
    if (bit)
        buf[byte] |= (uint8_t)(1U << off);
    (*bit_pos)++;
}

static void put_bits(uint8_t *buf, uint32_t *bit_pos, uint32_t val, uint8_t n) {
    for (int i = (int)n - 1; i >= 0; --i)
        put_bit(buf, bit_pos, (uint8_t)((val >> i) & 1U));
}

static void put_ue(uint8_t *buf, uint32_t *bit_pos, uint32_t val) {
    uint32_t code = val + 1U;
    uint8_t bits = 0U;
    uint32_t tmp = code;
    while (tmp) { bits++; tmp >>= 1; }
    for (uint8_t i = 0U; i < bits - 1U; ++i)
        put_bit(buf, bit_pos, 0U);
    put_bits(buf, bit_pos, code, bits);
}

int main(void) {
    /* 1. Annex-B start-code scanning & AVCC length-prefix parsing. */
    const uint8_t annexb[] = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x1F,
        0x00, 0x00, 0x01, 0x68, 0xCE, 0x3C, 0x80
    };
    uint32_t ns = 0U, nl = 0U;
    assert(zdec_find_annexb_nal(annexb, sizeof(annexb), 0U, &ns, &nl) == 0);
    assert(ns == 4U && nl == 4U && annexb[ns] == 0x67U);
    assert(zdec_find_annexb_nal(annexb, sizeof(annexb), ns + nl, &ns, &nl) == 0);
    assert(ns == 11U && nl == 4U && annexb[ns] == 0x68U);

    const uint8_t avcc[] = { 0x00, 0x00, 0x00, 0x03, 0x65, 0x88, 0x84 };
    uint32_t pos = 0U;
    const uint8_t *nalp = 0;
    assert(zdec_avcc_next_nal(avcc, sizeof(avcc), &pos, 4U, &nalp, &nl) == 0);
    assert(nl == 3U && nalp[0] == 0x65U && pos == sizeof(avcc));
    assert(zdec_avcc_next_nal(avcc, sizeof(avcc), &pos, 4U, &nalp, &nl) == -1);

    /* 2. EBSP -> RBSP emulation prevention removal. */
    const uint8_t ebsp[] = { 0x00, 0x00, 0x03, 0x01, 0xAA, 0x00, 0x00, 0x03, 0x00 };
    uint8_t rbsp[16];
    uint32_t rlen = 0U;
    assert(zdec_ebsp_to_rbsp(ebsp, sizeof(ebsp), rbsp, sizeof(rbsp), &rlen) == 0);
    assert(rlen == 7U && rbsp[2] == 0x01U && rbsp[3] == 0xAAU && rbsp[6] == 0x00U);

    /* 3. Bitstream & Exp-Golomb roundtrip + real H.264 1280x720 SPS parse. */
    uint8_t sps_buf[32];
    memset(sps_buf, 0, sizeof(sps_buf));
    uint32_t bp = 0U;
    put_bits(sps_buf, &bp, 66U, 8U);   /* Baseline profile_idc */
    put_bits(sps_buf, &bp, 0xE0U, 8U); /* constraint flags */
    put_bits(sps_buf, &bp, 31U, 8U);   /* level 3.1 */
    put_ue(sps_buf, &bp, 0U);          /* sps_id */
    put_ue(sps_buf, &bp, 0U);          /* log2_max_frame_num_minus4 */
    put_ue(sps_buf, &bp, 0U);          /* poc_type = 0 */
    put_ue(sps_buf, &bp, 0U);          /* log2_max_poc_lsb_minus4 */
    put_ue(sps_buf, &bp, 2U);          /* max_num_ref_frames */
    put_bit(sps_buf, &bp, 0U);         /* gaps_allowed */
    put_ue(sps_buf, &bp, 79U);         /* pic_w_mbs = 80 (1280 px) */
    put_ue(sps_buf, &bp, 44U);         /* pic_h_map_units = 45 (720 px) */
    put_bit(sps_buf, &bp, 1U);         /* frame_mbs_only = 1 */
    put_bit(sps_buf, &bp, 1U);         /* direct_8x8_inference */
    put_bit(sps_buf, &bp, 0U);         /* no cropping */
    struct zdec_sps_info sps;
    assert(zdec_parse_sps_rbsp(sps_buf, (bp + 7U) / 8U, &sps) == 0);
    assert(sps.profile_idc == 66U && sps.level_idc == 31U);
    assert(sps.width == 1280U && sps.height == 720U);

    /* 4. Exact 4x4 integer IDCT DC test: c[0] = 64 -> +1 across all 16 pixels. */
    uint8_t blk[16];
    memset(blk, 100, sizeof(blk));
    int16_t coeffs[16] = { 64 };
    zdec_h264_idct4x4_add(blk, 4U, coeffs);
    for (int i = 0; i < 16; ++i)
        assert(blk[i] == 101U);

    /* 5. Fused YUV420 -> XRGB8888 (BT.709) + scale + CAS-lite sharpen. */
    uint8_t y[16], u[4], v[4];
    memset(y, 16, sizeof(y));  /* black Y=16, U=128, V=128 -> ~0x000000 */
    memset(u, 128, sizeof(u));
    memset(v, 128, sizeof(v));
    struct zdec_yuv420_frame yf = { y, u, v, 4U, 2U, 4U, 4U };
    uint32_t fb[8 * 8];
    memset(fb, 0xFF, sizeof(fb));
    assert(zdec_yuv420_to_xrgb_scaled(&yf, fb, 8U, 0U, 0U, 8U, 8U,
                                      ZDEC_COLOR_BT709, 64U) == 0);
    assert(fb[0] == 0x00000000U && fb[7 * 8 + 7] == 0x00000000U);
    memset(y, 235, sizeof(y)); /* white Y=235 -> bright gray/white */
    assert(zdec_yuv420_to_xrgb_scaled(&yf, fb, 8U, 0U, 0U, 8U, 8U,
                                      ZDEC_COLOR_BT709, 0U) == 0);
    assert(((fb[0] >> 16) & 0xFFU) >= 250U);

    /* 6. Fast SAD & sparse static-frame skip detector. */
    uint8_t p1[64], p2[64];
    memset(p1, 100, sizeof(p1));
    memset(p2, 100, sizeof(p2));
    assert(zdec_sad_8x8(p1, 8U, p2, 8U) == 0U);
    assert(zdec_y_frame_is_static(p1, p2, 8U, 8U, 8U, 1U) == 1);
    p2[0] = 200U;
    assert(zdec_sad_8x8(p1, 8U, p2, 8U) == 100U);
    assert(zdec_y_frame_is_static(p1, p2, 8U, 8U, 8U, 0U) == 0);

    /* 7. In-loop vertical 4-pixel luma deblocking reduces block seam jump. */
    uint8_t dblk[4 * 8];
    for (int r = 0; r < 4; ++r) {
        dblk[r * 8 + 0] = 100U; dblk[r * 8 + 1] = 100U; dblk[r * 8 + 2] = 100U; dblk[r * 8 + 3] = 100U;
        dblk[r * 8 + 4] = 112U; dblk[r * 8 + 5] = 112U; dblk[r * 8 + 6] = 112U; dblk[r * 8 + 7] = 112U;
    }
    zdec_deblock_edge_v4(&dblk[4], 8U, 20U, 10U, 1U);
    assert(dblk[3] > 100U && dblk[4] < 112U); /* seam smoothed cleanly! */

    /* 8. Horizontal 4-pixel luma deblocking smooths horizontal seam. */
    uint8_t hblk[8 * 4];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            hblk[r * 4 + c] = 90U;
    for (int r = 4; r < 8; ++r)
        for (int c = 0; c < 4; ++c)
            hblk[r * 4 + c] = 104U;
    zdec_deblock_edge_h4(&hblk[4 * 4], 4U, 20U, 10U, 1U);
    assert(hblk[3 * 4] > 90U && hblk[4 * 4] < 104U);

    /* 9. Real H.264 PPS RBSP parse (CABAC=1, init_qp=26, deblock=1, t8x8=1). */
    uint8_t pps_buf[16];
    memset(pps_buf, 0, sizeof(pps_buf));
    uint32_t pbp = 0U;
    put_ue(pps_buf, &pbp, 0U);      /* pps_id = 0 */
    put_ue(pps_buf, &pbp, 0U);      /* sps_id = 0 */
    put_bit(pps_buf, &pbp, 1U);     /* cabac = 1 */
    put_bit(pps_buf, &pbp, 0U);     /* bottom_field_poc */
    put_ue(pps_buf, &pbp, 0U);      /* num_slice_groups_minus1 = 0 */
    put_ue(pps_buf, &pbp, 0U);      /* ref_l0 */
    put_ue(pps_buf, &pbp, 0U);      /* ref_l1 */
    put_bit(pps_buf, &pbp, 0U);     /* weighted_pred */
    put_bits(pps_buf, &pbp, 0U, 2U);/* weighted_bipred */
    put_ue(pps_buf, &pbp, 0U);      /* init_qp_minus26 = 0 */
    put_ue(pps_buf, &pbp, 0U);      /* init_qs_minus26 = 0 */
    put_ue(pps_buf, &pbp, 0U);      /* chroma_qp_off = 0 */
    put_bit(pps_buf, &pbp, 1U);     /* deblock_ctrl_present */
    put_bit(pps_buf, &pbp, 0U);     /* constrained_intra */
    put_bit(pps_buf, &pbp, 0U);     /* redundant_pic */
    put_bit(pps_buf, &pbp, 1U);     /* transform_8x8 */
    struct zdec_pps_info pps;
    assert(zdec_parse_pps_rbsp(pps_buf, (pbp + 7U) / 8U, &pps) == 0);
    assert(pps.pps_id == 0U && pps.cabac == 1U && pps.pic_init_qp == 26);
    assert(pps.deblock_ctrl_present == 1U && pps.transform_8x8 == 1U);

    /* 10. Intra 4x4 prediction (VERT/HORZ/DC/DDL/DDR) & 6-tap half-pel MC. */
    uint8_t top[8] = { 10, 20, 30, 40, 50, 60, 70, 80 };
    uint8_t left[4] = { 100, 110, 120, 130 };
    uint8_t pred[16];
    assert(zdec_intra4x4_pred(ZDEC_INTRA4_VERT, top, left, 50U, 1, 1, pred, 4U) == 0);
    assert(pred[0] == 10U && pred[15] == 40U);
    assert(zdec_intra4x4_pred(ZDEC_INTRA4_HORZ, top, left, 50U, 1, 1, pred, 4U) == 0);
    assert(pred[0] == 100U && pred[12] == 130U);
    assert(zdec_intra4x4_pred(ZDEC_INTRA4_DC, top, left, 50U, 1, 1, pred, 4U) == 0);
    assert(pred[0] == 70U); /* (10+20+30+40+100+110+120+130+4)/8 = 564/8 = 70 */
    assert(zdec_intra4x4_pred(ZDEC_INTRA4_DDL, top, left, 50U, 1, 1, pred, 4U) == 0);
    assert(pred[0] == 20U);
    assert(zdec_intra4x4_pred(ZDEC_INTRA4_DDR, top, left, 50U, 1, 1, pred, 4U) == 0);
    /* Remaining 4 Intra 4x4 modes (VR/HD/VL/HU) complete all 9 H.264 modes. */
    assert(zdec_intra4x4_pred(ZDEC_INTRA4_VR, top, left, 50U, 1, 1, pred, 4U) == 0);
    assert(pred[0] == 30U && pred[1] == 15U && pred[9] == 30U); /* avg2(50,10)=30, avg2(10,20)=15 */
    assert(zdec_intra4x4_pred(ZDEC_INTRA4_HD, top, left, 50U, 1, 1, pred, 4U) == 0);
    assert(pred[0] == 75U && pred[4] == 105U && pred[10] == 105U); /* avg2(50,100)=75, avg2(100,110)=105 */
    assert(zdec_intra4x4_pred(ZDEC_INTRA4_VL, top, left, 50U, 1, 1, pred, 4U) == 0);
    assert(pred[0] == 15U && pred[1] == 25U && pred[4] == 20U);
    assert(zdec_intra4x4_pred(ZDEC_INTRA4_HU, top, left, 50U, 1, 1, pred, 4U) == 0);
    assert(pred[0] == 105U && pred[15] == 130U && pred[12] == 130U);
    assert(zdec_intra4x4_pred(9U, top, left, 50U, 1, 1, pred, 4U) == -1);

    /* 11. Chroma 8x8 Intra prediction (DC/HORZ/VERT). */
    uint8_t c_top[8] = { 10, 10, 10, 10, 50, 50, 50, 50 };
    uint8_t c_left[8] = { 20, 20, 20, 20, 90, 90, 90, 90 };
    uint8_t cpred[64];
    assert(zdec_intra_chroma8x8_pred(ZDEC_CHROMA8_DC, c_top, c_left, 1, 1, cpred, 8U) == 0);
    assert(cpred[0] == 15U);             /* avg(10, 20) */
    assert(cpred[4] == 50U);             /* top-right uses t1=50 */
    assert(cpred[4 * 8 + 0] == 90U);     /* bottom-left uses l1=90 */
    assert(cpred[4 * 8 + 4] == 70U);     /* avg(50, 90) */
    assert(zdec_intra_chroma8x8_pred(ZDEC_CHROMA8_HORZ, c_top, c_left, 1, 1, cpred, 8U) == 0);
    assert(cpred[7] == 20U && cpred[7 * 8] == 90U);
    assert(zdec_intra_chroma8x8_pred(ZDEC_CHROMA8_VERT, c_top, c_left, 1, 1, cpred, 8U) == 0);
    assert(cpred[0] == 10U && cpred[7 * 8 + 7] == 50U);

    /* 12. 6-tap half-pel H/V luma interpolation & quarter-pel average. */
    const uint8_t mc_flat[6] = { 80, 80, 80, 80, 80, 80 };
    assert(zdec_mc_6tap_h(mc_flat) == 80U);
    const uint8_t mc_step[6] = { 0, 0, 0, 100, 100, 100 };
    /* (0 - 0 + 0 + 2000 - 500 + 100 + 16) >> 5 = 1616 >> 5 = 50 */
    assert(zdec_mc_6tap_h(mc_step) == 50U);
    uint8_t mc_col[6 * 4];
    memset(mc_col, 0, sizeof(mc_col));
    for (int r = 0; r < 6; ++r)
        mc_col[r * 4] = mc_step[r];
    assert(zdec_mc_6tap_v(mc_col, 4U) == 50U);
    assert(zdec_mc_qpel_avg(100U, 101U) == 101U);

    /* 13. Movie fix regressions: black never white, vivid colors (I420/YV12/NV12/full),
     * smooth bilinear stretch (no blocky steps), and pure-black letterbox bars. */
    {
        uint8_t by[16], bu[4], bv[4];
        memset(by, 8U, sizeof(by));   /* sub-black with strong chroma noise */
        memset(bu, 210U, sizeof(bu));
        memset(bv, 40U, sizeof(bv));
        struct zdec_yuv420_frame blk_f = { by, bu, bv, 4U, 2U, 4U, 4U };
        uint32_t outp[16 * 16];
        memset(outp, 0xFF, sizeof(outp)); /* dirty white background */
        struct zdec_video_opts vo = {
            ZDEC_COLOR_BT709, ZDEC_RANGE_LIMITED, ZDEC_CHROMA_I420,
            ZDEC_FMT_XRGB8888, 288U, 32U, 1U
        };
        assert(zdec_yuv420_to_xrgb_pro(&blk_f, outp, 16U, 16U, 2U, 2U, 12U, 12U, &vo) == 0);
        assert(outp[0] == 0xFF000000U);            /* letterbox bar pure black */
        assert(outp[6 * 16 + 6] == 0xFF000000U);   /* dark movie pixel pure black, NOT white/tinted */

        /* Vivid red test in I420 vs YV12 auto-swap */
        memset(by, 82U, sizeof(by));
        memset(bu, 90U, sizeof(bu));
        memset(bv, 240U, sizeof(bv));
        vo.clear_bars = 0U;
        assert(zdec_yuv420_to_xrgb_pro(&blk_f, outp, 16U, 16U, 0U, 0U, 8U, 8U, &vo) == 0);
        uint32_t r0 = (outp[0] >> 16) & 0xFFU, b0 = outp[0] & 0xFFU;
        assert(r0 > 200U && b0 < 40U); /* vivid red! */
        vo.chroma_order = ZDEC_CHROMA_YV12; /* swap U<->V -> now blue dominates */
        assert(zdec_yuv420_to_xrgb_pro(&blk_f, outp, 16U, 16U, 0U, 0U, 8U, 8U, &vo) == 0);
        assert((outp[0] & 0xFFU) > 200U);

        /* NV12 interleaved UV test -> vivid red */
        uint8_t nuv[8] = { 90U, 240U, 90U, 240U, 90U, 240U, 90U, 240U };
        struct zdec_nv12_frame nf = { by, nuv, 4U, 4U, 4U, 4U };
        vo.chroma_order = ZDEC_CHROMA_I420;
        vo.color_range = ZDEC_RANGE_FULL;
        vo.out_fmt = ZDEC_FMT_XRGB8888;
        assert(zdec_nv12_to_xrgb_pro(&nf, outp, 16U, 16U, 0U, 0U, 8U, 8U, &vo) == 0);
        assert(((outp[0] >> 16) & 0xFFU) > 200U);

        /* Bilinear stretch test (4x4 ramp -> 16x16): strictly smooth gradient, no block jumps */
        uint8_t ry[16] = {
            20, 80, 140, 220,
            20, 80, 140, 220,
            20, 80, 140, 220,
            20, 80, 140, 220
        };
        memset(bu, 128U, sizeof(bu));
        memset(bv, 128U, sizeof(bv));
        struct zdec_yuv420_frame ramp_f = { ry, bu, bv, 4U, 2U, 4U, 4U };
        vo.color_range = ZDEC_RANGE_LIMITED;
        vo.sharpen_q8 = 0U;
        assert(zdec_yuv420_to_xrgb_pro(&ramp_f, outp, 16U, 16U, 0U, 0U, 16U, 16U, &vo) == 0);
        uint32_t prev = outp[0] & 0xFFU;
        uint32_t smooth_steps = 0U;
        for (uint32_t x = 1U; x < 16U; ++x) {
            uint32_t cur = outp[x] & 0xFFU;
            assert(cur >= prev);          /* monotonic! */
            if (cur > prev) smooth_steps++;
            prev = cur;
        }
        assert(smooth_steps >= 10U);      /* nearest-neighbor would only have 3 jumps! */
    }

    puts("zdecode-ll-core-test: PASS");
    return 0;
}
