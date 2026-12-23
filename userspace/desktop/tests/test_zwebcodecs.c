#include "zeroos/desktop/zwebcodecs.h"
#include "zeroos/desktop/zavc.h"
#include "zeroos/desktop/zvpx.h"
#include "zeroos/desktop/zopus.h"
#include "test_harness.h"
#include "zvpx_vectors.h"
#include "zopus_vectors.h"

/* zwebcodecs: WebCodecs-style facade + decoder pool budget (G560: 3-4
 * concurrent decoders for 10-15 tabs). Integration goldens reuse the
 * zvpx/zopus vectors; AVC covers the Annex-B splitter + frame plumbing. */

/* ---- H.264 bit builders (same generators as test_zavc.c) ---- */
static void b_put(uint8_t *buf, uint32_t *pos, uint32_t val, int n) {
    int i;
    for (i = n - 1; i >= 0; --i) {
        uint32_t p = (*pos)++;
        if ((val >> i) & 1) buf[p / 8] |= (uint8_t)(0x80u >> (p & 7));
    }
}
static void b_ue(uint8_t *buf, uint32_t *pos, uint32_t v) {
    uint32_t code = v + 1, lz = 0, t = code;
    while (t > 1) { t >>= 1; ++lz; }
    b_put(buf, pos, 0, (int)lz);
    b_put(buf, pos, code, (int)lz + 1);
}
static void b_se(uint8_t *buf, uint32_t *pos, int v) {
    b_ue(buf, pos, v <= 0 ? (uint32_t)(-2 * v) : (uint32_t)(2 * v - 1));
}
static void b_end(uint8_t *buf, uint32_t *pos) {
    b_put(buf, pos, 1, 1);
    while (*pos & 7) b_put(buf, pos, 0, 1);
}
static uint32_t mk_sps(uint8_t *buf) {
    uint32_t p = 0;
    zd_memset(buf, 0, 200);
    b_put(buf, &p, 66, 8); b_put(buf, &p, 0xC0, 8); b_put(buf, &p, 30, 8);
    b_ue(buf, &p, 0); b_ue(buf, &p, 0); b_ue(buf, &p, 0); b_ue(buf, &p, 0);
    b_ue(buf, &p, 1); b_put(buf, &p, 0, 1); b_ue(buf, &p, 0); b_ue(buf, &p, 0);
    b_put(buf, &p, 1, 1); b_put(buf, &p, 0, 1); b_put(buf, &p, 0, 1);
    b_put(buf, &p, 0, 1); b_end(buf, &p);
    return (p + 7) / 8;
}
static uint32_t mk_pps(uint8_t *buf) {
    uint32_t p = 0;
    zd_memset(buf, 0, 200);
    b_ue(buf, &p, 0); b_ue(buf, &p, 0);
    b_put(buf, &p, 0, 1); b_put(buf, &p, 0, 1);
    b_ue(buf, &p, 0); b_ue(buf, &p, 0); b_ue(buf, &p, 0);
    b_put(buf, &p, 0, 1); b_put(buf, &p, 0, 2);
    b_se(buf, &p, 0); b_se(buf, &p, 0); b_se(buf, &p, 0);
    b_put(buf, &p, 0, 1); b_put(buf, &p, 0, 1); b_put(buf, &p, 0, 1);
    b_end(buf, &p);
    return (p + 7) / 8;
}
static uint32_t mk_idr(uint8_t *buf) {
    uint32_t p = 0;
    zd_memset(buf, 0, 200);
    b_ue(buf, &p, 0); b_ue(buf, &p, 2); b_ue(buf, &p, 0);
    b_put(buf, &p, 0, 4); b_ue(buf, &p, 0); b_put(buf, &p, 0, 4);
    b_put(buf, &p, 0, 1); b_put(buf, &p, 0, 1); b_se(buf, &p, 0);
    b_ue(buf, &p, 3); b_ue(buf, &p, 0); b_se(buf, &p, 0);
    b_put(buf, &p, 1, 1);
    b_end(buf, &p);
    return (p + 7) / 8;
}

/* ---- decoder blobs ---- */
static struct zvpx_ctx zwc_vpx;
static struct zopus_ctx zwc_opus[4];
static struct zopus_ctx zwc_opus_big;
static struct zavc_ctx zwc_avc;
static struct zavc_frames zwc_avc_frames;
static struct zwebcodecs_pool zwc_pool;

static int frame_to_i420(const uint8_t *y, const uint8_t *u, const uint8_t *v,
                         int ys, int us, uint16_t w, uint16_t h,
                         uint8_t *out) {
    uint32_t row, i;
    for (row = 0; row < h; ++row) {
        const uint8_t *src = y + row * ys;
        for (i = 0; i < w; ++i) *out++ = src[i];
    }
    for (row = 0; row < h / 2; ++row) {
        const uint8_t *src = u + row * us;
        for (i = 0; i < w / 2; ++i) *out++ = src[i];
    }
    for (row = 0; row < h / 2; ++row) {
        const uint8_t *src = v + row * us;
        for (i = 0; i < w / 2; ++i) *out++ = src[i];
    }
    return 0;
}

static void test_zwc_pool(void) {
    struct zwebcodecs_config cfg;
    int h[5], i;

    zwebcodecs_pool_init(&zwc_pool);
    zd_memset(&cfg, 0, sizeof(cfg));
    cfg.codec = ZWC_CODEC_OPUS;
    cfg.rate = 48000; cfg.channels = 1;
    for (i = 0; i < 4; i++) {
        cfg.ctx = &zwc_opus[i];
        cfg.ctx_size = sizeof(zwc_opus[i]);
        h[i] = zwebcodecs_create(&zwc_pool, &cfg);
        ZD_CHECK_EQ(h[i], i);
    }
    /* the 5th decoder is refused: G560 memory budget (pool <= 4) */
    cfg.ctx = &zwc_opus_big;
    ZD_CHECK_ERR(zwebcodecs_create(&zwc_pool, &cfg), ZWC_EPOOL);
    /* release one -> slot reopens */
    ZD_CHECK_OK(zwebcodecs_release(&zwc_pool, 2));
    ZD_CHECK_EQ(zwebcodecs_create(&zwc_pool, &cfg), 2);
    ZD_CHECK_ERR(zwebcodecs_release(&zwc_pool, 9), ZWC_EINVAL);
    ZD_CHECK_ERR(zwebcodecs_release(&zwc_pool, 3 + 1), ZWC_EINVAL);
    (void)h;
}

static void test_zwc_config_errors(void) {
    struct zwebcodecs_config cfg;
    uint8_t tiny[8];

    zwebcodecs_pool_init(&zwc_pool);
    zd_memset(&cfg, 0, sizeof(cfg));
    ZD_CHECK_ERR(zwebcodecs_create(NULL, &cfg), ZWC_EINVAL);
    ZD_CHECK_ERR(zwebcodecs_create(&zwc_pool, NULL), ZWC_EINVAL);

    cfg.codec = ZWC_CODEC_VP8; cfg.ctx = tiny; cfg.ctx_size = sizeof(tiny);
    ZD_CHECK_ERR(zwebcodecs_create(&zwc_pool, &cfg), ZWC_EINVAL);
    cfg.codec = ZWC_CODEC_AVC;
    ZD_CHECK_ERR(zwebcodecs_create(&zwc_pool, &cfg), ZWC_EINVAL);
    cfg.ctx = &zwc_avc; cfg.ctx_size = sizeof(zwc_avc);
    ZD_CHECK_ERR(zwebcodecs_create(&zwc_pool, &cfg), ZWC_EINVAL); /* no frames */
    cfg.codec = ZWC_CODEC_OPUS;
    ZD_CHECK_ERR(zwebcodecs_create(&zwc_pool, &cfg), ZWC_EINVAL); /* rate 0 */
    cfg.rate = 44100; cfg.channels = 2;
    ZD_CHECK_ERR(zwebcodecs_create(&zwc_pool, &cfg), ZWC_EINVAL); /* bad rate */
    cfg.rate = 48000; cfg.channels = 3;
    ZD_CHECK_ERR(zwebcodecs_create(&zwc_pool, &cfg), ZWC_EINVAL); /* bad ch */
    cfg.codec = (enum zwc_codec)99;
    ZD_CHECK_ERR(zwebcodecs_create(&zwc_pool, &cfg), ZWC_ENODEV);

    /* decode/get_output on empty handles */
    ZD_CHECK_ERR(zwebcodecs_decode(&zwc_pool, 0, tiny, 4, 0, 0), ZWC_EINVAL);
    ZD_CHECK_ERR(zwebcodecs_get_output(&zwc_pool, 0, 0), ZWC_EINVAL);
}

static void test_zwc_opus(void) {
    struct zwebcodecs_config cfg;
    struct zwebcodecs_output out;
    int h, rc;

    zwebcodecs_pool_init(&zwc_pool);
    zd_memset(&cfg, 0, sizeof(cfg));
    cfg.codec = ZWC_CODEC_OPUS;
    cfg.ctx = &zwc_opus_big;
    cfg.ctx_size = sizeof(zwc_opus_big);
    cfg.rate = 48000; cfg.channels = 1;
    h = zwebcodecs_create(&zwc_pool, &cfg);
    ZD_CHECK_EQ(h, 0);

    rc = zwebcodecs_decode(&zwc_pool, h, v_tone48_mono_20ms_packets,
                           v_tone48_mono_20ms_sizes[0], 0, 1234);
    ZD_CHECK_EQ(rc, 1);
    ZD_CHECK_OK(zwebcodecs_get_output(&zwc_pool, h, &out));
    ZD_CHECK_EQ(out.kind, 1);
    ZD_CHECK_EQ(out.rate, 48000u);
    ZD_CHECK_EQ(out.channels, 1);
    ZD_CHECK_EQ(out.samples, 960u); /* 20 ms @ 48 kHz */
    ZD_CHECK(out.pcm != 0);
    ZD_CHECK(zd_memcmp(out.pcm, v_tone48_mono_20ms_pcm,
                       out.samples * 2) == 0);
    /* consumed */
    ZD_CHECK_ERR(zwebcodecs_get_output(&zwc_pool, h, &out), ZWC_ENOENT);

    /* flush clears state */
    ZD_CHECK_OK(zwebcodecs_flush(&zwc_pool, h));
    ZD_CHECK_ERR(zwebcodecs_get_output(&zwc_pool, h, &out), ZWC_ENOENT);
    ZD_CHECK_OK(zwebcodecs_release(&zwc_pool, h));
    ZD_CHECK_ERR(zwebcodecs_decode(&zwc_pool, h, v_tone48_mono_20ms_packets,
                                   4, 0, 0), ZWC_EINVAL);
}

static void test_zwc_vp8(void) {
    struct zwebcodecs_config cfg;
    struct zwebcodecs_output out;
    static uint8_t got[32 * 32 * 3 / 2];
    int h;

    zwebcodecs_pool_init(&zwc_pool);
    zd_memset(&cfg, 0, sizeof(cfg));
    cfg.codec = ZWC_CODEC_VP8;
    cfg.ctx = &zwc_vpx;
    cfg.ctx_size = sizeof(zwc_vpx);
    h = zwebcodecs_create(&zwc_pool, &cfg);
    ZD_CHECK_EQ(h, 0);

    ZD_CHECK_EQ(zwebcodecs_decode(&zwc_pool, h, v1_frame0,
                                  (uint32_t)sizeof(v1_frame0), 1, 0), 1);
    ZD_CHECK_OK(zwebcodecs_get_output(&zwc_pool, h, &out));
    ZD_CHECK_EQ(out.kind, 0);
    ZD_CHECK_EQ(out.w, V1_W);
    ZD_CHECK_EQ(out.h, V1_H);
    ZD_CHECK_EQ(out.keyframe, 1);
    frame_to_i420(out.y, out.u, out.v, out.y_stride, out.uv_stride,
                  out.w, out.h, got);
    ZD_CHECK(zd_memcmp(got, v1_yuv, sizeof(v1_yuv)) == 0);
    ZD_CHECK_ERR(zwebcodecs_get_output(&zwc_pool, h, &out), ZWC_ENOENT);
    ZD_CHECK_OK(zwebcodecs_release(&zwc_pool, h));
}

static void test_zwc_avc(void) {
    struct zwebcodecs_config cfg;
    struct zwebcodecs_output out;
    static uint8_t au[1024];
    uint32_t n = 0, m;
    uint8_t nal[256];
    int h;

    zwebcodecs_pool_init(&zwc_pool);
    zd_memset(&cfg, 0, sizeof(cfg));
    cfg.codec = ZWC_CODEC_AVC;
    cfg.ctx = &zwc_avc;
    cfg.ctx_size = sizeof(zwc_avc);
    cfg.aux = &zwc_avc_frames;
    cfg.aux_size = sizeof(zwc_avc_frames);
    h = zwebcodecs_create(&zwc_pool, &cfg);
    ZD_CHECK_EQ(h, 0);

    /* Annex-B access unit: SPS + PPS + IDR */
    au[n++] = 0; au[n++] = 0; au[n++] = 0; au[n++] = 1;
    nal[0] = 0x67; m = mk_sps(nal + 1);
    zd_memcpy(au + n, nal, m + 1); n += m + 1;
    au[n++] = 0; au[n++] = 0; au[n++] = 0; au[n++] = 1;
    nal[0] = 0x68; m = mk_pps(nal + 1);
    zd_memcpy(au + n, nal, m + 1); n += m + 1;
    au[n++] = 0; au[n++] = 0; au[n++] = 0; au[n++] = 1;
    nal[0] = 0x65; m = mk_idr(nal + 1);
    zd_memcpy(au + n, nal, m + 1); n += m + 1;

    ZD_CHECK_EQ(zwebcodecs_decode(&zwc_pool, h, au, n, 1, 0), 1);
    ZD_CHECK_OK(zwebcodecs_get_output(&zwc_pool, h, &out));
    ZD_CHECK_EQ(out.kind, 0);
    ZD_CHECK_EQ(out.w, 16);
    ZD_CHECK_EQ(out.h, 16);
    ZD_CHECK_EQ(out.keyframe, 1);
    ZD_CHECK_ERR(zwebcodecs_get_output(&zwc_pool, h, &out), ZWC_ENOENT);

    /* NAL without a start code also decodes */
    nal[0] = 0x65; m = mk_idr(nal + 1);
    ZD_CHECK_EQ(zwebcodecs_decode(&zwc_pool, h, nal, m + 1, 1, 0), 1);
    ZD_CHECK_OK(zwebcodecs_get_output(&zwc_pool, h, &out));
    ZD_CHECK_EQ(out.w, 16);
    ZD_CHECK_OK(zwebcodecs_release(&zwc_pool, h));
}

static void suite(void) {
  ZD_RUN(test_zwc_pool);
  ZD_RUN(test_zwc_config_errors);
  ZD_RUN(test_zwc_opus);
  ZD_RUN(test_zwc_vp8);
  ZD_RUN(test_zwc_avc);
}

void zd_test_zwebcodecs_suite(void) {
  zd_test_current = "zwebcodecs";
  suite();
}
