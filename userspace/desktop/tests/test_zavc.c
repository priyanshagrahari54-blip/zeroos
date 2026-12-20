/* test_zavc.c: zavc H.264 baseline decoder (zdemux decodes now). */
#include "zeroos/desktop/zavc.h"
#include "test_harness.h"

static void bits_put(uint8_t *buf, uint32_t *pos, uint32_t val, int n) {
    int i;
    for (i = n - 1; i >= 0; --i) {
        uint32_t p = (*pos)++;
        if (p / 8 >= 4096)
            return;
        if ((val >> i) & 1)
            buf[p / 8] |= (uint8_t)(0x80u >> (p & 7));
    }
}
static void bits_ue(uint8_t *buf, uint32_t *pos, uint32_t v) {
    uint32_t code = v + 1, lz = 0, t = code;
    while (t > 1) {
        t >>= 1;
        ++lz;
    }
    bits_put(buf, pos, 0, (int)lz);
    bits_put(buf, pos, code, (int)lz + 1);
}
static void bits_se(uint8_t *buf, uint32_t *pos, int v) {
    bits_ue(buf, pos, v <= 0 ? (uint32_t)(-2 * v) : (uint32_t)(2 * v - 1));
}
static void bits_rbsp_end(uint8_t *buf, uint32_t *pos) {
    bits_put(buf, pos, 1, 1);
    while (*pos & 7)
        bits_put(buf, pos, 0, 1);
}

static uint32_t make_sps(uint8_t *buf) {
    uint32_t p = 0;
    bits_put(buf, &p, 66, 8);   /* baseline */
    bits_put(buf, &p, 0xC0, 8); /* constraints */
    bits_put(buf, &p, 30, 8);   /* level 3.0 */
    bits_ue(buf, &p, 0);        /* sps id */
    bits_ue(buf, &p, 0);        /* log2_max_frame_num_minus4 */
    bits_ue(buf, &p, 0);        /* pic_order_cnt_type */
    bits_ue(buf, &p, 0);        /* log2_max_poc_lsb_minus4 */
    bits_ue(buf, &p, 1);        /* max_num_ref_frames */
    bits_put(buf, &p, 0, 1);    /* gaps */
    bits_ue(buf, &p, 0);        /* width_mbs_minus1 = 0 -> 1 MB */
    bits_ue(buf, &p, 0);        /* height */
    bits_put(buf, &p, 1, 1);    /* frame_mbs_only */
    bits_put(buf, &p, 0, 1);    /* direct_8x8 */
    bits_put(buf, &p, 0, 1);    /* crop */
    bits_put(buf, &p, 0, 1);    /* vui */
    bits_rbsp_end(buf, &p);
    return (p + 7) / 8;
}

static uint32_t make_pps_deblock(uint8_t *buf) {
    uint32_t p = 0;
    bits_ue(buf, &p, 0); bits_ue(buf, &p, 0);
    bits_put(buf, &p, 0, 1); bits_put(buf, &p, 0, 1);
    bits_ue(buf, &p, 0); bits_ue(buf, &p, 0); bits_ue(buf, &p, 0);
    bits_put(buf, &p, 0, 1); bits_put(buf, &p, 0, 2);
    bits_se(buf, &p, 0); bits_se(buf, &p, 0); bits_se(buf, &p, 0);
    bits_put(buf, &p, 1, 1);    /* deblocking_filter_control_present */
    bits_put(buf, &p, 0, 1); bits_put(buf, &p, 0, 1);
    bits_rbsp_end(buf, &p);
    return (p + 7) / 8;
}

static uint32_t make_pps(uint8_t *buf) {
    uint32_t p = 0;
    bits_ue(buf, &p, 0);        /* pps id */
    bits_ue(buf, &p, 0);        /* sps id */
    bits_put(buf, &p, 0, 1);    /* CAVLC */
    bits_put(buf, &p, 0, 1);    /* bottom field poc */
    bits_ue(buf, &p, 0);        /* slice groups */
    bits_ue(buf, &p, 0);        /* ref idx l0 */
    bits_ue(buf, &p, 0);        /* ref idx l1 */
    bits_put(buf, &p, 0, 1);    /* weighted pred */
    bits_put(buf, &p, 0, 2);    /* weighted bipred */
    bits_se(buf, &p, 0);        /* pic_init_qp */
    bits_se(buf, &p, 0);        /* pic_init_qs */
    bits_se(buf, &p, 0);        /* chroma qp */
    bits_put(buf, &p, 0, 1);    /* deblock ctrl */
    bits_put(buf, &p, 0, 1);    /* constrained intra */
    bits_put(buf, &p, 0, 1);    /* redundant */
    bits_rbsp_end(buf, &p);
    return (p + 7) / 8;
}

/* IDR slice, I_16x16 DC mode, no residual (DC token = 0 coeffs) */
static uint32_t make_idr_i16(uint8_t *buf) {
    uint32_t p = 0;
    bits_ue(buf, &p, 0);        /* first_mb */
    bits_ue(buf, &p, 2);        /* I slice */
    bits_ue(buf, &p, 0);        /* pps id */
    bits_put(buf, &p, 0, 4);    /* frame_num */
    bits_ue(buf, &p, 0);        /* idr_pic_id */
    bits_put(buf, &p, 0, 4);    /* poc lsb */
    bits_put(buf, &p, 0, 1);    /* no_output */
    bits_put(buf, &p, 0, 1);    /* long_term */
    bits_se(buf, &p, 0);        /* slice_qp_delta */
    /* MB: I16 pred=2 (DC), cbpC=0 cbpL=0 -> t=2 -> mb_type=3 */
    bits_ue(buf, &p, 3);
    bits_ue(buf, &p, 0);        /* intra_chroma_pred_mode */
    bits_se(buf, &p, 0);        /* mb_qp_delta (always for I16) */
    bits_put(buf, &p, 1, 1);    /* luma DC coeff_token: 0 coeffs */
    bits_rbsp_end(buf, &p);
    return (p + 7) / 8;
}

/* IDR slice with I_PCM macroblock */
static uint32_t make_idr_ipcm(uint8_t *buf) {
    uint32_t p = 0;
    int i;
    bits_ue(buf, &p, 0);
    bits_ue(buf, &p, 2);
    bits_ue(buf, &p, 0);
    bits_put(buf, &p, 0, 4);
    bits_ue(buf, &p, 0);
    bits_put(buf, &p, 0, 4);
    bits_put(buf, &p, 0, 1);
    bits_put(buf, &p, 0, 1);
    bits_se(buf, &p, 0);
    bits_ue(buf, &p, 1);        /* disable_deblocking_filter_idc = 1 */
    bits_ue(buf, &p, 25);       /* I_PCM */
    while (p & 7)
        bits_put(buf, &p, 0, 1); /* pcm_alignment */
    for (i = 0; i < 256; ++i)
        bits_put(buf, &p, (uint32_t)(16 + (i % 200)), 8);
    for (i = 0; i < 64; ++i)
        bits_put(buf, &p, (uint32_t)(64 + (i % 100)), 8);
    for (i = 0; i < 64; ++i)
        bits_put(buf, &p, (uint32_t)(128 + (i % 50)), 8);
    bits_rbsp_end(buf, &p);
    return (p + 7) / 8;
}

/* P slice, all MBs skipped */
static uint32_t make_p_skip(uint8_t *buf, uint32_t fn, uint32_t poc) {
    uint32_t p = 0;
    bits_ue(buf, &p, 0);        /* first_mb */
    bits_ue(buf, &p, 0);        /* P slice */
    bits_ue(buf, &p, 0);
    bits_put(buf, &p, fn, 4);
    bits_put(buf, &p, poc, 4);
    bits_put(buf, &p, 0, 1);    /* adaptive marking */
    bits_se(buf, &p, 0);
    bits_ue(buf, &p, 1);        /* mb_skip_run = 1 */
    bits_rbsp_end(buf, &p);
    return (p + 7) / 8;
}

static uint8_t nal[8192];

static void suite(void) {
    struct zavc_ctx *c = (struct zavc_ctx *)(void *)nal; /* big enough? */
    static uint8_t cbuf[sizeof(struct zavc_ctx) + 64];
    static uint8_t payload[8192];
    uint32_t n;

    c = (struct zavc_ctx *)cbuf;

    /* SPS/PPS parse */
    n = make_sps(payload);
    payload[n] = 0x67; /* sps NAL header prepended? build proper NAL */
    {
        static uint8_t sps_nal[256];
        uint32_t m = make_sps(sps_nal + 1);
        sps_nal[0] = 0x67;
        ZD_CHECK(zavc_init(c) == 0);
        ZD_CHECK(zavc_decode_nal(c, sps_nal, m + 1) == 0);
        ZD_CHECK(c->sps_valid == 1);
        ZD_CHECK(c->width_mbs == 1 && c->height_mbs == 1);
    }
    {
        static uint8_t pps_nal[256];
        uint32_t m = make_pps(pps_nal + 1);
        pps_nal[0] = 0x68;
        ZD_CHECK(zavc_decode_nal(c, pps_nal, m + 1) == 0);
        ZD_CHECK(c->pps_valid == 1);
    }

    /* IDR I16 -> all 128 (dc_128, no neighbors) */
    {
        static uint8_t idr_nal[512];
        uint32_t m = make_idr_i16(idr_nal + 1);
        struct zavc_frame f = { 0 };
        idr_nal[0] = 0x65;
        ZD_CHECK(zavc_decode_nal(c, idr_nal, m + 1) == 0);
        ZD_CHECK(zavc_frame(c, &f) == 0);
        ZD_CHECK(f.w == 16 && f.h == 16);
        ZD_CHECK(f.y[0] == 128 && f.y[15] == 128);
    }

    /* P-skip -> copies ref */
    {
        static uint8_t p_nal[512];
        uint32_t m = make_p_skip(p_nal + 1, 1, 2);
        struct zavc_frame f = { 0 };
        p_nal[0] = 0x41;
        ZD_CHECK(zavc_decode_nal(c, p_nal, m + 1) == 0);
        ZD_CHECK(zavc_frame(c, &f) == 0);
        ZD_CHECK(f.y[0] == 128);
    }

    /* I_PCM raw */
    {
        zavc_init(c);
        {
            uint8_t sps_nal[256], pps_nal[256], idr_nal[2048];
            uint32_t m = make_sps(sps_nal + 1);
            sps_nal[0] = 0x67;
            ZD_CHECK(zavc_decode_nal(c, sps_nal, m + 1) == 0);
            m = make_pps_deblock(pps_nal + 1);
            pps_nal[0] = 0x68;
            ZD_CHECK(zavc_decode_nal(c, pps_nal, m + 1) == 0);
            m = make_idr_ipcm(idr_nal + 1);
            idr_nal[0] = 0x65;
            ZD_CHECK(zavc_decode_nal(c, idr_nal, m + 1) == 0);
            {
                struct zavc_frame f = { 0 };
                ZD_CHECK(zavc_frame(c, &f) == 0);
                ZD_CHECK(f.y[0] == 16 && f.y[1] == 17);
                ZD_CHECK(f.u[0] == 64);
            }
        }
    }

    /* error paths */
    {
        uint8_t bad[8] = { 0x80, 0, 0, 0, 0, 0, 0, 0 };
        ZD_CHECK(zavc_decode_nal(c, bad, 4) == -ZD_EINVAL);
        ZD_CHECK(zavc_decode_nal(NULL, bad, 4) == -ZD_EINVAL);
    }
    {
        zavc_init(c);
        static uint8_t idr_nal[512];
        uint32_t m = make_idr_i16(idr_nal + 1);
        idr_nal[0] = 0x65;
        ZD_CHECK(zavc_decode_nal(c, idr_nal, m + 1) ==
                 -ZD_ESTATE);
    }
}

void zd_test_zavc_suite(void) {
    zd_test_current = "zavc";
    suite();
}
