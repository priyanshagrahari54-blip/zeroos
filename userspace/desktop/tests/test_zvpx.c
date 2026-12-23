/* test_zvpx.c: zvpx VP8 decoder (zdemux decodes now).
 *
 * Vectors in zvpx_vectors.h were produced with ffmpeg/libvpx
 * (tools/zvpx_gen_vectors.py from the clips the golden harness makes):
 * tiny real VP8 frames + the byte-exact reference decode, so the in-tree
 * test pins end-to-end decode without any external codec.
 */
#include "zeroos/desktop/zvpx.h"
#include "test_harness.h"
#include "zvpx_vectors.h"

/* Internal layout access for dequant/loopfilter table checks. */
#include "../src/zvpx_int.h"

/* ------------------------------------------------------------------ */
/* A minimal VP8 bool encoder (test-only) - the exact inverse of the   */
/* bool decoder, used for round-trip unit tests.                       */
/* ------------------------------------------------------------------ */
typedef struct {
  uint32_t lowvalue, range;
  int count;
  uint32_t pos, cap;
  uint8_t buf[4096];
} test_boolenc;

static uint32_t test_rand_state;
static int test_rand(void) {
  test_rand_state = test_rand_state * 1664525u + 1013904223u;
  return (int)(test_rand_state >> 16);
}

static void be_init(test_boolenc *e) {
  zd_memset(e, 0, sizeof(*e));
  e->range = 255;
  e->count = -24;
  e->cap = (uint32_t)sizeof(e->buf);
}

static void be_enc(test_boolenc *e, int bit, int prob) {
  unsigned int split = 1 + (((e->range - 1) * (unsigned int)prob) >> 8);
  unsigned int range, lowvalue, shift;
  int count = e->count;

  range = split;
  lowvalue = e->lowvalue;
  if (bit) {
    lowvalue += split;
    range = e->range - split;
  }
  {
    unsigned int r = range;
    shift = 0;
    while (r < 128) {
      r <<= 1;
      shift++;
    }
  }
  range <<= shift;
  count += (int)shift;
  if (count >= 0) {
    int offset = (int)shift - count;
    if ((lowvalue << (offset - 1)) & 0x80000000u) {
      int x = (int)e->pos - 1;
      while (x >= 0 && e->buf[x] == 0xff) {
        e->buf[x] = 0;
        x--;
      }
      if (x >= 0) e->buf[x]++;
    }
    if (e->pos < e->cap) e->buf[e->pos++] = (uint8_t)(lowvalue >> (24 - offset));
    lowvalue <<= offset;
    shift = (unsigned int)count;
    lowvalue &= 0xffffff;
    count -= 8;
  }
  lowvalue <<= shift;
  e->lowvalue = lowvalue;
  e->range = range;
  e->count = count;
}

static void be_stop(test_boolenc *e) {
  int i;
  for (i = 0; i < 32; ++i) be_enc(e, 0, 128); /* vp8_stop_encode */
}

static void be_literal(test_boolenc *e, int data, int bits) {
  int bit;
  for (bit = bits - 1; bit >= 0; --bit) be_enc(e, (data >> bit) & 1, 128);
}

/* ------------------------------------------------------------------ */
static int frame_to_i420(const struct zvpx_frame *fr, uint8_t *out, uint32_t w,
                         uint32_t h) {
  uint32_t row, i;
  for (row = 0; row < h; ++row) {
    const uint8_t *src = fr->y + row * fr->y_stride;
    for (i = 0; i < w; ++i) *out++ = src[i];
  }
  for (row = 0; row < h / 2; ++row) {
    const uint8_t *src = fr->u + row * fr->uv_stride;
    for (i = 0; i < w / 2; ++i) *out++ = src[i];
  }
  for (row = 0; row < h / 2; ++row) {
    const uint8_t *src = fr->v + row * fr->uv_stride;
    for (i = 0; i < w / 2; ++i) *out++ = src[i];
  }
  return 0;
}

static void check_i420(const struct zvpx_frame *fr, const uint8_t *exp,
                       uint32_t w, uint32_t h) {
  static uint8_t got[64 * 64 * 3 / 2];
  frame_to_i420(fr, got, w, h);
  ZD_CHECK(zd_memcmp(got, exp, w * h * 3 / 2) == 0);
}

/* ------------------------------------------------------------------ */
static void test_zvpx_bool(void) {
  test_boolenc enc;
  BOOL_DECODER dec;
  int i;

  /* literal round-trip at prob 128 */
  be_init(&enc);
  for (i = 0; i < 32; ++i) be_literal(&enc, (i * 37 + 11) & 255, 8);
  be_stop(&enc);
  ZD_CHECK(vp8dx_start_decode(&dec, enc.buf, enc.pos) == 0);
  for (i = 0; i < 32; ++i) {
    int v = vp8_decode_value(&dec, 8);
    ZD_CHECK_EQ(v, (i * 37 + 11) & 255);
  }
  ZD_CHECK(vp8dx_bool_error(&dec) == 0);

  /* biased probabilities + mixed bits */
  be_init(&enc);
  srand(0x5eed1234u);
  test_rand_state = 0x5eed1234u;
  for (i = 0; i < 2000; ++i) {
    int prob = 1 + (test_rand() % 255);
    int bit = test_rand() & 1;
    be_enc(&enc, bit, prob);
  }
  be_stop(&enc);
  ZD_CHECK(vp8dx_start_decode(&dec, enc.buf, enc.pos) == 0);
  test_rand_state = 0x5eed1234u;
  for (i = 0; i < 2000; ++i) {
    int prob = 1 + (test_rand() % 255);
    int bit = test_rand() & 1;
    ZD_CHECK_EQ(vp8dx_decode_bool(&dec, prob), bit);
  }

  /* error semantics: empty stream and overread */
  {
    BOOL_DECODER bad;
    uint8_t one = 0x80;
    ZD_CHECK(vp8dx_start_decode(&bad, &one, 1) == 0);
    for (i = 0; i < 40; ++i) (void)vp8dx_decode_bool(&bad, 200);
    ZD_CHECK(vp8dx_bool_error(&bad) == 1);
    ZD_CHECK(vp8dx_start_decode(&bad, &one, 0) == -ZD_EINVAL);
    ZD_CHECK(vp8dx_start_decode(NULL, &one, 1) == -ZD_EINVAL);
  }
}

/* ------------------------------------------------------------------ */
static struct zvpx_ctx zvpx_test_ctx;

static void test_zvpx_dsp(void) {
  unsigned char pred[16], dst[16], out[16];
  short w[256];
  int i, j;

  /* DC-only idct add (golden values pinned against the libvpx-exact path) */
  zd_memset(pred, 10, 16);
  zd_memset(dst, 0, 16);
  vp8_dc_only_idct_add(512, pred, 4, dst, 4);
  for (i = 0; i < 16; ++i) ZD_CHECK_EQ(dst[i], 74);
  zd_memset(dst, 0, 16);
  vp8_dc_only_idct_add(-100, pred, 4, dst, 4);
  for (i = 0; i < 16; ++i) ZD_CHECK_EQ(dst[i], 0);
  zd_memset(dst, 0, 16);
  vp8_dc_only_idct_add(64, pred, 4, dst, 4);
  for (i = 0; i < 16; ++i) ZD_CHECK_EQ(dst[i], 18); /* 10 + 8 */

  /* WHT: DC-only inverse scatters to the DC slots */
  zd_memset(w, 0, sizeof(w));
  w[0] = 8;
  vp8_short_inv_walsh4x4_1(w, w);
  ZD_CHECK_EQ(w[0], 1);
  ZD_CHECK_EQ(w[16], 1);
  ZD_CHECK_EQ(w[32], 1);
  ZD_CHECK_EQ(w[240], 1);
  ZD_CHECK_EQ(w[1], 0);

  /* sub-pel interpolation: margin-safe buffers (filters read 2px around),
   * linear ramps extended over the margins so outputs are deterministic.
   * Mid-tap position = average of neighbours (ramp preserved at half pel). */
  {
    unsigned char buf[16 * 12];
    unsigned char *src = buf + 2 * 16 + 2;
    for (i = 0; i < 12; ++i)
      for (j = 0; j < 16; ++j) buf[i * 16 + j] = (unsigned char)(40 + 5 * (j - 2));
    vp8_sixtap_predict4x4(src, 16, 0, 0, out, 4);
    ZD_CHECK_EQ(out[0], 40);
    ZD_CHECK_EQ(out[3], 55);
    vp8_sixtap_predict4x4(src, 16, 4, 0, out, 4);
    ZD_CHECK_EQ(out[0], 43);
    ZD_CHECK_EQ(out[1], 48);
    ZD_CHECK_EQ(out[2], 53);
    ZD_CHECK_EQ(out[3], 58);
    vp8_sixtap_predict4x4(src, 16, 4, 4, out, 4);
    ZD_CHECK_EQ(out[0], 43);
    ZD_CHECK_EQ(out[3], 58);
    vp8_bilinear_predict4x4(src, 16, 4, 4, out, 4);
    ZD_CHECK_EQ(out[0], 43);
    ZD_CHECK_EQ(out[3], 58);
    vp8_bilinear_predict4x4(src, 16, 0, 0, out, 4);
    ZD_CHECK_EQ(out[0], 40);
    ZD_CHECK_EQ(out[3], 55);
    for (i = 0; i < 12; ++i)
      for (j = 0; j < 16; ++j) buf[i * 16 + j] = (unsigned char)(48 + 3 * (i - 2));
    vp8_sixtap_predict4x4(src, 16, 0, 0, out, 4);
    ZD_CHECK_EQ(out[0], 48);
    ZD_CHECK_EQ(out[4], 51);
    vp8_sixtap_predict4x4(src, 16, 0, 4, out, 4);
    ZD_CHECK_EQ(out[0], 50);
    ZD_CHECK_EQ(out[4], 53);
    ZD_CHECK_EQ(out[8], 56);
    ZD_CHECK_EQ(out[12], 59);
    vp8_bilinear_predict4x4(src, 16, 0, 4, out, 4);
    ZD_CHECK_EQ(out[0], 50);
    ZD_CHECK_EQ(out[12], 59);
  }

  /* intra TM: pred = clip(left + above - aboveleft) */
  {
    unsigned char above[16], left[16], o[16];
    for (i = 0; i < 4; ++i) {
      above[i] = (unsigned char)(10 + i * 10);
      left[i * 1] = 0; /* overwritten below */
    }
    above[0] = 10; above[1] = 20; above[2] = 30; above[3] = 40;
    left[0] = 10; left[1] = 20; left[2] = 30; left[3] = 40;
    vp8_intra4x4_predict(above, left, 1, B_TM_PRED, o, 4, 10);
    ZD_CHECK_EQ(o[0], 10);  /* 10+10-10 */
    ZD_CHECK_EQ(o[3], 40);  /* 40+10-10 */
    ZD_CHECK_EQ(o[12], 40); /* 10+40-10 */
    ZD_CHECK_EQ(o[15], 70); /* 40+40-10 */
  }

  /* loopfilter / dequant tables */
  {
    zvp8_ctx_impl *z;
    ZD_CHECK_OK(zvpx_init(&zvpx_test_ctx));
    z = (zvp8_ctx_impl *)(void *)zvpx_test_ctx.storage;
    vp8_loop_filter_init(z);
    ZD_CHECK_EQ(z->lf_info.hev_thr_lut[0][0], 0);   /* KEY: <15 */
    ZD_CHECK_EQ(z->lf_info.hev_thr_lut[0][14], 0);
    ZD_CHECK_EQ(z->lf_info.hev_thr_lut[0][15], 1);
    ZD_CHECK_EQ(z->lf_info.hev_thr_lut[0][40], 2);
    ZD_CHECK_EQ(z->lf_info.hev_thr_lut[1][0], 0);   /* INTER */
    ZD_CHECK_EQ(z->lf_info.hev_thr_lut[1][15], 1);
    ZD_CHECK_EQ(z->lf_info.hev_thr_lut[1][20], 2);
    ZD_CHECK_EQ(z->lf_info.hev_thr_lut[1][40], 3);
    ZD_CHECK_EQ(z->lf_info.mode_lf_lut[0], 1);      /* DC_PRED */
    ZD_CHECK_EQ(z->lf_info.mode_lf_lut[4], 0);      /* B_PRED */
    ZD_CHECK_EQ(z->lf_info.mode_lf_lut[5], 2);      /* NEARESTMV */
    ZD_CHECK_EQ(z->lf_info.mode_lf_lut[7], 1);      /* ZEROMV */
    ZD_CHECK_EQ(z->lf_info.mode_lf_lut[9], 3);      /* SPLITMV */
  }
}

/* ------------------------------------------------------------------ */
static void test_zvpx_frames(void) {
  struct zvpx_frame fr;
  int rc;

  /* API misuse */
  ZD_CHECK(zvpx_init(NULL) == -ZD_EINVAL);
  ZD_CHECK(zvpx_init(&zvpx_test_ctx) == 0);
  ZD_CHECK(zvpx_decode(NULL, v1_frame0, sizeof(v1_frame0)) == -ZD_EINVAL);
  ZD_CHECK(zvpx_decode(&zvpx_test_ctx, v1_frame0, 2) == -ZD_EINVAL);
  ZD_CHECK(zvpx_decode(&zvpx_test_ctx, NULL, 100) == -ZD_EINVAL);
  ZD_CHECK(zvpx_get_frame(&zvpx_test_ctx, &fr) == -ZD_ESTATE); /* nothing decoded yet */

  /* v1: single key frame, byte-exact vs reference decode */
  rc = zvpx_decode(&zvpx_test_ctx, v1_frame0, (uint32_t)sizeof(v1_frame0));
  ZD_CHECK(rc == 0);
  ZD_CHECK_OK(zvpx_get_frame(&zvpx_test_ctx, &fr));
  ZD_CHECK_EQ(fr.w, V1_W);
  ZD_CHECK_EQ(fr.h, V1_H);
  ZD_CHECK_EQ(fr.keyframe, 1);
  check_i420(&fr, v1_yuv, V1_W, V1_H);

  /* dequant tables after a real decode: pin the init formulas */
  {
    zvp8_ctx_impl *z = (zvp8_ctx_impl *)(void *)zvpx_test_ctx.storage;
    int q, qi;
    for (q = 0; q < 128; q += 37) {
      int dc1, dc2, duv, a2;
      qi = q + z->y1dc_delta_q;
      qi = qi > 127 ? 127 : qi < 0 ? 0 : qi;
      dc1 = dc_qlookup[qi];
      qi = q + z->y2dc_delta_q;
      qi = qi > 127 ? 127 : qi < 0 ? 0 : qi;
      dc2 = dc_qlookup[qi] * 2;
      qi = q + z->uvdc_delta_q;
      qi = qi > 127 ? 127 : qi < 0 ? 0 : qi;
      duv = dc_qlookup[qi];
      if (duv > 132) duv = 132;
      qi = q + z->y2ac_delta_q;
      qi = qi > 127 ? 127 : qi < 0 ? 0 : qi;
      a2 = (ac_qlookup[qi] * 101581) >> 16;
      if (a2 < 8) a2 = 8;
      ZD_CHECK_EQ(z->Y1dequant[q][0], dc1);
      ZD_CHECK_EQ(z->Y1dequant[q][1], ac_qlookup[q]);
      ZD_CHECK_EQ(z->Y2dequant[q][0], dc2);
      ZD_CHECK_EQ(z->Y2dequant[q][1], a2);
      ZD_CHECK_EQ(z->UVdequant[q][0], duv);
      ZD_CHECK_EQ(z->UVdequant[q][1], ac_qlookup[q]);
    }
  }

  /* to_rgba: full-range bt601 integer approximation, first pixel */
  {
    static uint8_t rgba[32 * 32 * 4];
    const uint8_t *y = v1_yuv;
    const uint8_t *u = v1_yuv + V1_W * V1_H;
    const uint8_t *v = v1_yuv + V1_W * V1_H + V1_W * V1_H / 4;
    int cy = y[0], d = u[0] - 128, e = v[0] - 128;
    int er = cy + ((359 * e) >> 8);
    int eg = cy - ((88 * d + 183 * e) >> 8);
    int eb = cy + ((454 * d) >> 8);
    er = er < 0 ? 0 : er > 255 ? 255 : er;
    eg = eg < 0 ? 0 : eg > 255 ? 255 : eg;
    eb = eb < 0 ? 0 : eb > 255 ? 255 : eb;
    ZD_CHECK_OK(zvpx_to_rgba(&zvpx_test_ctx, rgba, sizeof(rgba)));
    ZD_CHECK_EQ(rgba[0], er);
    ZD_CHECK_EQ(rgba[1], eg);
    ZD_CHECK_EQ(rgba[2], eb);
    ZD_CHECK_EQ(rgba[3], 255);
    ZD_CHECK(zvpx_to_rgba(NULL, rgba, sizeof(rgba)) == -ZD_EINVAL);
    ZD_CHECK(zvpx_to_rgba(&zvpx_test_ctx, NULL, sizeof(rgba)) == -ZD_EINVAL);
    ZD_CHECK(zvpx_to_rgba(&zvpx_test_ctx, rgba, 2) == -ZD_EINVAL);
  }

  /* fresh context: non-key first frame is rejected */
  ZD_CHECK_OK(zvpx_init(&zvpx_test_ctx));
  ZD_CHECK(zvpx_decode(&zvpx_test_ctx, v2_frame1, (uint32_t)sizeof(v2_frame1)) ==
           -ZD_ESTATE);

  /* corrupting the keyframe sync makes decode fail */
  {
    static uint8_t bad[4096];
    ZD_CHECK_OK(zvpx_init(&zvpx_test_ctx));
    zd_memcpy(bad, v1_frame0, sizeof(v1_frame0));
    bad[3] = 0x11; /* break sync 9d 01 2a */
    ZD_CHECK(zvpx_decode(&zvpx_test_ctx, bad, (uint32_t)sizeof(v1_frame0)) ==
             -ZD_EINVAL);
  }

  /* v2: key + inter pair */
  ZD_CHECK_OK(zvpx_init(&zvpx_test_ctx));
  ZD_CHECK_OK(zvpx_decode(&zvpx_test_ctx, v2_frame0, (uint32_t)sizeof(v2_frame0)));
  ZD_CHECK_OK(zvpx_get_frame(&zvpx_test_ctx, &fr));
  check_i420(&fr, v2_yuv, V2_W, V2_H); /* first frame half of v2_yuv */
  ZD_CHECK_OK(zvpx_decode(&zvpx_test_ctx, v2_frame1, (uint32_t)sizeof(v2_frame1)));
  ZD_CHECK_OK(zvpx_get_frame(&zvpx_test_ctx, &fr));
  ZD_CHECK_EQ(fr.keyframe, 0);
  check_i420(&fr, v2_yuv + V2_W * V2_H * 3 / 2, V2_W, V2_H);

  /* v3: 48x32 (3 MB cols) key + inter */
  {
    static uint8_t got[48 * 32 * 3 / 2];
    ZD_CHECK_OK(zvpx_init(&zvpx_test_ctx));
    ZD_CHECK_OK(zvpx_decode(&zvpx_test_ctx, v3_frame0, (uint32_t)sizeof(v3_frame0)));
    ZD_CHECK_OK(zvpx_decode(&zvpx_test_ctx, v3_frame1, (uint32_t)sizeof(v3_frame1)));
    ZD_CHECK_OK(zvpx_get_frame(&zvpx_test_ctx, &fr));
    ZD_CHECK_EQ(fr.w, V3_W);
    ZD_CHECK_EQ(fr.h, V3_H);
    frame_to_i420(&fr, got, V3_W, V3_H);
    ZD_CHECK(zd_memcmp(got, v3_yuv + V3_W * V3_H * 3 / 2,
                       V3_W * V3_H * 3 / 2) == 0);
  }
}

static void test_zvpx_idct_sse2(void) {
#if defined(__SSE2__)
  /* SSE2 IDCT must be BYTE-identical to the C reference.  Coefficients
   * bounded to |c| <= 1024 (VP8 post-dequant class) and preds any byte
   * values; deterministic LCG so failures reproduce exactly.  Covers
   * vp8_short_idct4x4llm and the dc-only path. */
  unsigned int seed = 0x9e3779b9u;
  int trial, i;
  for (trial = 0; trial < 512; ++trial) {
    short in16[16], dc;
    unsigned char pred[16], dst_c[16], dst_s[16];
    for (i = 0; i < 16; ++i) {
      seed = seed * 1664525u + 1013904223u;
      in16[i] = (short)((int)((seed >> 8) % 2049u) - 1024);
      pred[i] = (unsigned char)(seed >> 24);
    }
    zd_memset(dst_c, 0xcd, sizeof(dst_c));
    zd_memset(dst_s, 0xcd, sizeof(dst_s));
    vp8_short_idct4x4llm(in16, pred, 4, dst_c, 4);
    vp8_short_idct4x4llm_sse2(in16, pred, 4, dst_s, 4);
    for (i = 0; i < 16; ++i)
      ZD_CHECK(dst_c[i] == dst_s[i]);
    seed = seed * 1664525u + 1013904223u;
    dc = (short)((int)((seed >> 8) % 2049u) - 1024);
    zd_memset(dst_c, 0xcd, sizeof(dst_c));
    zd_memset(dst_s, 0xcd, sizeof(dst_s));
    vp8_dc_only_idct_add_c(dc, pred, 4, dst_c, 4);
    vp8_dc_only_idct_add_sse2(dc, pred, 4, dst_s, 4);
    for (i = 0; i < 16; ++i)
      ZD_CHECK(dst_c[i] == dst_s[i]);
    /* dispatch entry must agree too */
    zd_memset(dst_s, 0xcd, sizeof(dst_s));
    vp8_dc_only_idct_add(dc, pred, 4, dst_s, 4);
    for (i = 0; i < 16; ++i)
      ZD_CHECK(dst_c[i] == dst_s[i]);
  }
#endif
}

static void suite(void) {
  ZD_RUN(test_zvpx_bool);
  ZD_RUN(test_zvpx_dsp);
  ZD_RUN(test_zvpx_idct_sse2);
  ZD_RUN(test_zvpx_frames);
}

void zd_test_zvpx_suite(void) {
  zd_test_current = "zvpx";
  suite();
}
