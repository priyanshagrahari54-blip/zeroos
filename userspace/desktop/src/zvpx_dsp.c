/* zvpx_dsp.c - VP8 pixel pipeline: intra prediction, inverse transforms,
 * loop filter, sub-pel motion compensation, frame extension.
 * Ported verbatim from libvpx (vpx_dsp/intrapred.c, vp8/common/idctllm.c,
 * idct_blk.c, dequantize.c, filter.c, loopfilter_filters.c, vp8_loopfilter.c,
 * reconintra.c, reconintra4x4.c, reconinter.c, extend.c, mbpitch.c).
 * BSD-3-Clause, (c) The WebM Project authors. */
#include "zvpx_int.h"

static inline uint8_t clip_pixel(int v) {
  return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}
static inline int zabs(int v) { return v < 0 ? -v : v; }
#define abs zabs

/* ---------------- copies (reconinter.c) ---------------- */

void vp8_copy_mem16x16(unsigned char *src, int src_stride, unsigned char *dst,
                       int dst_stride) {
  int r;
  for (r = 0; r < 16; ++r) {
    zd_memcpy(dst, src, 16);
    src += src_stride;
    dst += dst_stride;
  }
}

void vp8_copy_mem8x8(unsigned char *src, int src_stride, unsigned char *dst,
                     int dst_stride) {
  int r;
  for (r = 0; r < 8; ++r) {
    zd_memcpy(dst, src, 8);
    src += src_stride;
    dst += dst_stride;
  }
}

void vp8_copy_mem8x4(unsigned char *src, int src_stride, unsigned char *dst,
                     int dst_stride) {
  int r;
  for (r = 0; r < 4; ++r) {
    zd_memcpy(dst, src, 8);
    src += src_stride;
    dst += dst_stride;
  }
}

/* ---------------- dequant + idct (dequantize.c, idctllm.c, idct_blk.c) ---------------- */

static const int cospi8sqrt2minus1 = 20091;
static const int sinpi8sqrt2 = 35468;

void vp8_short_idct4x4llm(short *input, unsigned char *pred_ptr,
                          int pred_stride, unsigned char *dst_ptr,
                          int dst_stride) {
  int i;
  int r, c;
  int a1, b1, c1, d1;
  short output[16];
  short *ip = input;
  short *op = output;
  int temp1, temp2;
  int shortpitch = 4;

  for (i = 0; i < 4; ++i) {
    a1 = ip[0] + ip[8];
    b1 = ip[0] - ip[8];

    temp1 = (ip[4] * sinpi8sqrt2) >> 16;
    temp2 = ip[12] + ((ip[12] * cospi8sqrt2minus1) >> 16);
    c1 = temp1 - temp2;

    temp1 = ip[4] + ((ip[4] * cospi8sqrt2minus1) >> 16);
    temp2 = (ip[12] * sinpi8sqrt2) >> 16;
    d1 = temp1 + temp2;

    op[shortpitch * 0] = (short)(a1 + d1);
    op[shortpitch * 3] = (short)(a1 - d1);

    op[shortpitch * 1] = (short)(b1 + c1);
    op[shortpitch * 2] = (short)(b1 - c1);

    ip++;
    op++;
  }

  ip = output;
  op = output;

  for (i = 0; i < 4; ++i) {
    a1 = ip[0] + ip[2];
    b1 = ip[0] - ip[2];

    temp1 = (ip[1] * sinpi8sqrt2) >> 16;
    temp2 = ip[3] + ((ip[3] * cospi8sqrt2minus1) >> 16);
    c1 = temp1 - temp2;

    temp1 = ip[1] + ((ip[1] * cospi8sqrt2minus1) >> 16);
    temp2 = (ip[3] * sinpi8sqrt2) >> 16;
    d1 = temp1 + temp2;

    op[0] = (short)((a1 + d1 + 4) >> 3);
    op[3] = (short)((a1 - d1 + 4) >> 3);

    op[1] = (short)((b1 + c1 + 4) >> 3);
    op[2] = (short)((b1 - c1 + 4) >> 3);

    ip += shortpitch;
    op += shortpitch;
  }

  ip = output;
  for (r = 0; r < 4; ++r) {
    for (c = 0; c < 4; ++c) {
      int a = ip[c] + pred_ptr[c];

      if (a < 0) a = 0;

      if (a > 255) a = 255;

      dst_ptr[c] = (unsigned char)a;
    }
    ip += 4;
    dst_ptr += dst_stride;
    pred_ptr += pred_stride;
  }
}

void vp8_dc_only_idct_add_c(short input_dc, unsigned char *pred_ptr,
                            int pred_stride, unsigned char *dst_ptr,
                            int dst_stride) {
  int a1 = ((input_dc + 4) >> 3);
  int r, c;

  for (r = 0; r < 4; ++r) {
    for (c = 0; c < 4; ++c) {
      int a = a1 + pred_ptr[c];

      if (a < 0) a = 0;

      if (a > 255) a = 255;

      dst_ptr[c] = (unsigned char)a;
    }

    dst_ptr += dst_stride;
    pred_ptr += pred_stride;
  }
}


void vp8_dc_only_idct_add(short input_dc, unsigned char *pred_ptr,
                          int pred_stride, unsigned char *dst_ptr,
                          int dst_stride) {
#if defined(__SSE2__)
  vp8_dc_only_idct_add_sse2(input_dc, pred_ptr, pred_stride, dst_ptr,
                            dst_stride);
#else
  vp8_dc_only_idct_add_c(input_dc, pred_ptr, pred_stride, dst_ptr,
                         dst_stride);
#endif
}

void vp8_short_inv_walsh4x4(short *input, short *mb_dqcoeff) {
  short output[16];
  int i;
  int a1, b1, c1, d1;
  int a2, b2, c2, d2;
  short *ip = input;
  short *op = output;

  for (i = 0; i < 4; ++i) {
    a1 = ip[0] + ip[12];
    b1 = ip[4] + ip[8];
    c1 = ip[4] - ip[8];
    d1 = ip[0] - ip[12];

    op[0] = (short)(a1 + b1);
    op[4] = (short)(c1 + d1);
    op[8] = (short)(a1 - b1);
    op[12] = (short)(d1 - c1);
    ip++;
    op++;
  }

  ip = output;
  op = output;

  for (i = 0; i < 4; ++i) {
    a1 = ip[0] + ip[3];
    b1 = ip[1] + ip[2];
    c1 = ip[1] - ip[2];
    d1 = ip[0] - ip[3];

    a2 = a1 + b1;
    b2 = c1 + d1;
    c2 = a1 - b1;
    d2 = d1 - c1;

    op[0] = (short)((a2 + 3) >> 3);
    op[1] = (short)((b2 + 3) >> 3);
    op[2] = (short)((c2 + 3) >> 3);
    op[3] = (short)((d2 + 3) >> 3);

    ip += 4;
    op += 4;
  }

  for (i = 0; i < 16; ++i) {
    mb_dqcoeff[i * 16] = output[i];
  }
}

void vp8_short_inv_walsh4x4_1(short *input, short *mb_dqcoeff) {
  int i;
  int a1;

  a1 = ((input[0] + 3) >> 3);
  for (i = 0; i < 16; ++i) {
    mb_dqcoeff[i * 16] = (short)a1;
  }
}

void vp8_dequantize_b(BLOCKD *d, short *DQC) {
  int i;
  short *DQ = d->dqcoeff;
  short *Q = d->qcoeff;

  for (i = 0; i < 16; ++i) {
    DQ[i] = (short)(Q[i] * DQC[i]);
  }
}

/* ---------------- SSE2 idct (bit-exact vs the C reference) ----------------
 * Same butterflies as vp8_short_idct4x4llm; rows live in registers so
 * every mix is register-register (two 4x4 transposes isolate the passes).
 * (x * c) >> 16 is exact via _mm_mulhi_epi16 (arithmetic): c <= 32767
 * directly; c = 35468 uses c_s = c - 65536 with  (x*c)>>16 = mulhi(x,c_s)+x
 * (the +x*65536 part shifts exactly).  16-bit wrap matches the C (short)
 * casts; the +4>>3 pass is exact for post-dequant ranges (golden-tested
 * with |coef| <= 1024, the VP8 reconstruction bound class). */
#if defined(__SSE2__)
#include <emmintrin.h>

#define ZVPX_SIN 35468
#define ZVPX_COS 20091

static inline __m128i zvpx_mulhi_fix(__m128i x, int c) {
    if (c <= 32767)
        return _mm_mulhi_epi16(x, _mm_set1_epi16((short)c));
    return _mm_add_epi16(
        _mm_mulhi_epi16(x, _mm_set1_epi16((short)(c - 65536))), x);
}

static void zvpx_transpose4x4_epi16(__m128i *r0, __m128i *r1, __m128i *r2,
                                    __m128i *r3) {
    /* rows live in lanes 0-3; unpacklo_epi16 interleaves the low FOUR
     * lanes of each operand across all 8 result lanes, so the classic
     * unpackhi-based 4x4 transpose does NOT apply here.  Pair via
     * epi32 halves, then swap the (col,row) pairs per dword. */
    __m128i t0 = _mm_unpacklo_epi16(*r0, *r2); /* a0 c0 a1 c1 a2 c2 a3 c3 */
    __m128i t1 = _mm_unpacklo_epi16(*r1, *r3); /* b0 d0 b1 d1 b2 d2 b3 d3 */
    __m128i u0 = _mm_unpacklo_epi32(t0, t1);   /* a0 c0 b0 d0 a1 c1 b1 d1 */
    __m128i u1 = _mm_unpackhi_epi32(t0, t1);   /* a2 c2 b2 d2 a3 c3 b3 d3 */
    __m128i o0 = _mm_shufflelo_epi16(u0, 0xD8);  /* a0 b0 c0 d0 ... */
    __m128i o1 = _mm_shufflelo_epi16(u1, 0xD8);
    o0 = _mm_shufflehi_epi16(o0, 0xD8);          /* ... a1 b1 c1 d1 */
    o1 = _mm_shufflehi_epi16(o1, 0xD8);
    *r0 = o0;
    *r1 = _mm_srli_si128(o0, 8);
    *r2 = o1;
    *r3 = _mm_srli_si128(o1, 8);
}

void vp8_short_idct4x4llm_sse2(short *input, unsigned char *pred_ptr,
                               int pred_stride, unsigned char *dst_ptr,
                               int dst_stride) {
    __m128i r0, r1, r2, r3, a1, b1, c1, d1, t1, t2;
    int i;
    /* rows of input (upper 4 lanes unused by the butterflies) */
    r0 = _mm_loadl_epi64((const __m128i *)(input + 0));
    r1 = _mm_loadl_epi64((const __m128i *)(input + 4));
    r2 = _mm_loadl_epi64((const __m128i *)(input + 8));
    r3 = _mm_loadl_epi64((const __m128i *)(input + 12));
    /* pass 1: column butterflies across row registers */
    a1 = _mm_add_epi16(r0, r2);
    b1 = _mm_sub_epi16(r0, r2);
    t1 = zvpx_mulhi_fix(r1, ZVPX_SIN);
    t2 = _mm_add_epi16(r3, zvpx_mulhi_fix(r3, ZVPX_COS));
    c1 = _mm_sub_epi16(t1, t2);
    t1 = _mm_add_epi16(r1, zvpx_mulhi_fix(r1, ZVPX_COS));
    t2 = zvpx_mulhi_fix(r3, ZVPX_SIN);
    d1 = _mm_add_epi16(t1, t2);
    r0 = _mm_add_epi16(a1, d1);
    r3 = _mm_sub_epi16(a1, d1);
    r1 = _mm_add_epi16(b1, c1);
    r2 = _mm_sub_epi16(b1, c1);
    /* transpose: columns of the pass-1 output become registers */
    zvpx_transpose4x4_epi16(&r0, &r1, &r2, &r3);
    /* pass 2: row butterflies across the transposed registers, +4 >> 3 */
    a1 = _mm_add_epi16(r0, r2);
    b1 = _mm_sub_epi16(r0, r2);
    t1 = zvpx_mulhi_fix(r1, ZVPX_SIN);
    t2 = _mm_add_epi16(r3, zvpx_mulhi_fix(r3, ZVPX_COS));
    c1 = _mm_sub_epi16(t1, t2);
    t1 = _mm_add_epi16(r1, zvpx_mulhi_fix(r1, ZVPX_COS));
    t2 = zvpx_mulhi_fix(r3, ZVPX_SIN);
    d1 = _mm_add_epi16(t1, t2);
    {
        __m128i four = _mm_set1_epi16(4);
        r0 = _mm_srai_epi16(_mm_add_epi16(_mm_add_epi16(a1, d1), four), 3);
        r3 = _mm_srai_epi16(_mm_add_epi16(_mm_sub_epi16(a1, d1), four), 3);
        r1 = _mm_srai_epi16(_mm_add_epi16(_mm_add_epi16(b1, c1), four), 3);
        r2 = _mm_srai_epi16(_mm_add_epi16(_mm_sub_epi16(b1, c1), four), 3);
    }
    /* back to rows: r* now holds columns of the final block */
    zvpx_transpose4x4_epi16(&r0, &r1, &r2, &r3);
    /* clamp (row + pred) to 0..255 and store 4 bytes per row */
    {
        __m128i rows[4];
        rows[0] = r0;
        rows[1] = r1;
        rows[2] = r2;
        rows[3] = r3;
        for (i = 0; i < 4; ++i) {
            __m128i p = _mm_setzero_si128();
            __m128i s, lo;
            unsigned int px;
            p = _mm_cvtsi32_si128(
                (int)(*(const unsigned int *)(pred_ptr + i * pred_stride)));
            p = _mm_unpacklo_epi8(p, _mm_setzero_si128());
            s = _mm_add_epi16(rows[i], p);
            s = _mm_max_epi16(s, _mm_setzero_si128());
            s = _mm_min_epi16(s, _mm_set1_epi16(255));
            lo = _mm_packus_epi16(s, s);
            px = (unsigned int)_mm_cvtsi128_si32(lo);
            *(unsigned int *)(dst_ptr + i * dst_stride) = px;
        }
    }
}

void vp8_dc_only_idct_add_sse2(short input_dc, unsigned char *pred_ptr,
                               int pred_stride, unsigned char *dst_ptr,
                               int dst_stride) {
    __m128i dc = _mm_set1_epi16((short)((input_dc + 4) >> 3));
    __m128i zero = _mm_setzero_si128();
    __m128i maxv = _mm_set1_epi16(255);
    int i;
    for (i = 0; i < 4; ++i) {
        __m128i p = _mm_cvtsi32_si128(
            (int)(*(const unsigned int *)(pred_ptr + i * pred_stride)));
        __m128i s;
        p = _mm_unpacklo_epi8(p, zero);
        s = _mm_add_epi16(dc, p);
        s = _mm_max_epi16(s, zero);
        s = _mm_min_epi16(s, maxv);
        *(unsigned int *)(dst_ptr + i * dst_stride) =
            (unsigned int)_mm_cvtsi128_si32(_mm_packus_epi16(s, s));
    }
}
#endif /* __SSE2__ */

void vp8_dequant_idct_add(short *input, short *dq, unsigned char *dest,
                          int stride) {
  int i;

  for (i = 0; i < 16; ++i) {
    input[i] = (short)(dq[i] * input[i]);
  }

#if defined(__SSE2__)
  vp8_short_idct4x4llm_sse2(input, dest, stride, dest, stride);
#else
  vp8_short_idct4x4llm(input, dest, stride, dest, stride);
#endif

  zd_memset(input, 0, 32);
}

void vp8_dequant_idct_add_y_block(short *q, short *dq, unsigned char *dst,
                                  int stride, char *eobs) {
  int i, j;

  for (i = 0; i < 4; ++i) {
    for (j = 0; j < 4; ++j) {
      if (*eobs++ > 1) {
        vp8_dequant_idct_add(q, dq, dst, stride);
      } else {
        vp8_dc_only_idct_add((short)(q[0] * dq[0]), dst, stride, dst, stride);
        zd_memset(q, 0, 2 * sizeof(q[0]));
      }

      q += 16;
      dst += 4;
    }

    dst += 4 * stride - 16;
  }
}

void vp8_dequant_idct_add_uv_block(short *q, short *dq, unsigned char *dst_u,
                                   unsigned char *dst_v, int stride,
                                   char *eobs) {
  int i, j;

  for (i = 0; i < 2; ++i) {
    for (j = 0; j < 2; ++j) {
      if (*eobs++ > 1) {
        vp8_dequant_idct_add(q, dq, dst_u, stride);
      } else {
        vp8_dc_only_idct_add((short)(q[0] * dq[0]), dst_u, stride, dst_u,
                             stride);
        zd_memset(q, 0, 2 * sizeof(q[0]));
      }

      q += 16;
      dst_u += 4;
    }

    dst_u += 4 * stride - 8;
  }

  for (i = 0; i < 2; ++i) {
    for (j = 0; j < 2; ++j) {
      if (*eobs++ > 1) {
        vp8_dequant_idct_add(q, dq, dst_v, stride);
      } else {
        vp8_dc_only_idct_add((short)(q[0] * dq[0]), dst_v, stride, dst_v,
                             stride);
        zd_memset(q, 0, 2 * sizeof(q[0]));
      }

      q += 16;
      dst_v += 4;
    }

    dst_v += 4 * stride - 8;
  }
}

/* ---------------- intra prediction (vpx_dsp/intrapred.c, reconintra*.c) ---------------- */

#define DST(x, y) dst[(x) + (y) * stride]
#define AVG3(a, b, c) (((a) + 2 * (b) + (c) + 2) >> 2)
#define AVG2(a, b) (((a) + (b) + 1) >> 1)

static void v_predictor(uint8_t *dst, ptrdiff_t stride, int bs,
                        const uint8_t *above, const uint8_t *left) {
  int r;
  (void)left;

  for (r = 0; r < bs; r++) {
    zd_memcpy(dst, above, (size_t)bs);
    dst += stride;
  }
}

static void h_predictor(uint8_t *dst, ptrdiff_t stride, int bs,
                        const uint8_t *above, const uint8_t *left) {
  int r;
  (void)above;

  for (r = 0; r < bs; r++) {
    zd_memset(dst, left[r], (size_t)bs);
    dst += stride;
  }
}

static void tm_predictor(uint8_t *dst, ptrdiff_t stride, int bs,
                         const uint8_t *above, const uint8_t *left) {
  int r, c;
  int ytop_left = above[-1];

  for (r = 0; r < bs; r++) {
    for (c = 0; c < bs; c++)
      dst[c] = clip_pixel(left[r] + above[c] - ytop_left);
    dst += stride;
  }
}

static void dc_128_predictor(uint8_t *dst, ptrdiff_t stride, int bs,
                             const uint8_t *above, const uint8_t *left) {
  int r;
  (void)above;
  (void)left;

  for (r = 0; r < bs; r++) {
    zd_memset(dst, 128, (size_t)bs);
    dst += stride;
  }
}

static void dc_left_predictor(uint8_t *dst, ptrdiff_t stride, int bs,
                              const uint8_t *above, const uint8_t *left) {
  int i, r, expected_dc, sum = 0;
  (void)above;

  for (i = 0; i < bs; i++) sum += left[i];
  expected_dc = (sum + (bs >> 1)) / bs;

  for (r = 0; r < bs; r++) {
    zd_memset(dst, expected_dc, (size_t)bs);
    dst += stride;
  }
}

static void dc_top_predictor(uint8_t *dst, ptrdiff_t stride, int bs,
                             const uint8_t *above, const uint8_t *left) {
  int i, r, expected_dc, sum = 0;
  (void)left;

  for (i = 0; i < bs; i++) sum += above[i];
  expected_dc = (sum + (bs >> 1)) / bs;

  for (r = 0; r < bs; r++) {
    zd_memset(dst, expected_dc, (size_t)bs);
    dst += stride;
  }
}

static void dc_predictor(uint8_t *dst, ptrdiff_t stride, int bs,
                         const uint8_t *above, const uint8_t *left) {
  int i, r, expected_dc, sum = 0;
  const int count = 2 * bs;

  for (i = 0; i < bs; i++) {
    sum += above[i];
    sum += left[i];
  }

  expected_dc = (sum + (count >> 1)) / count;

  for (r = 0; r < bs; r++) {
    zd_memset(dst, expected_dc, (size_t)bs);
    dst += stride;
  }
}

/* 4x4 block predictors (VP8 variants: d45e/d63e differ from VP9's d45/d63) */

static void b_he_predictor_4x4(uint8_t *dst, ptrdiff_t stride,
                               const uint8_t *above, const uint8_t *left) {
  const int H = above[-1];
  const int I = left[0];
  const int J = left[1];
  const int K = left[2];
  const int L = left[3];

  zd_memset(dst + stride * 0, AVG3(H, I, J), 4);
  zd_memset(dst + stride * 1, AVG3(I, J, K), 4);
  zd_memset(dst + stride * 2, AVG3(J, K, L), 4);
  zd_memset(dst + stride * 3, AVG3(K, L, L), 4);
}

static void b_ve_predictor_4x4(uint8_t *dst, ptrdiff_t stride,
                               const uint8_t *above, const uint8_t *left) {
  const int H = above[-1];
  const int I = above[0];
  const int J = above[1];
  const int K = above[2];
  const int L = above[3];
  const int M = above[4];
  (void)left;

  dst[0] = AVG3(H, I, J);
  dst[1] = AVG3(I, J, K);
  dst[2] = AVG3(J, K, L);
  dst[3] = AVG3(K, L, M);
  zd_memcpy(dst + stride * 1, dst, 4);
  zd_memcpy(dst + stride * 2, dst, 4);
  zd_memcpy(dst + stride * 3, dst, 4);
}

static void b_d207_predictor_4x4(uint8_t *dst, ptrdiff_t stride,
                                 const uint8_t *above, const uint8_t *left) {
  const int I = left[0];
  const int J = left[1];
  const int K = left[2];
  const int L = left[3];
  (void)above;
  DST(0, 0) = AVG2(I, J);
  DST(2, 0) = DST(0, 1) = AVG2(J, K);
  DST(2, 1) = DST(0, 2) = AVG2(K, L);
  DST(1, 0) = AVG3(I, J, K);
  DST(3, 0) = DST(1, 1) = AVG3(J, K, L);
  DST(3, 1) = DST(1, 2) = AVG3(K, L, L);
  DST(3, 2) = DST(2, 2) = DST(0, 3) = DST(1, 3) = DST(2, 3) = DST(3, 3) = L;
}

static void b_d63e_predictor_4x4(uint8_t *dst, ptrdiff_t stride,
                                 const uint8_t *above, const uint8_t *left) {
  const int A = above[0];
  const int B = above[1];
  const int C = above[2];
  const int D = above[3];
  const int E = above[4];
  const int F = above[5];
  const int G = above[6];
  const int H = above[7];
  (void)left;
  DST(0, 0) = AVG2(A, B);
  DST(1, 0) = DST(0, 2) = AVG2(B, C);
  DST(2, 0) = DST(1, 2) = AVG2(C, D);
  DST(3, 0) = DST(2, 2) = AVG2(D, E);
  DST(3, 2) = AVG3(E, F, G);

  DST(0, 1) = AVG3(A, B, C);
  DST(1, 1) = DST(0, 3) = AVG3(B, C, D);
  DST(2, 1) = DST(1, 3) = AVG3(C, D, E);
  DST(3, 1) = DST(2, 3) = AVG3(D, E, F);
  DST(3, 3) = AVG3(F, G, H);
}

static void b_d45e_predictor_4x4(uint8_t *dst, ptrdiff_t stride,
                                 const uint8_t *above, const uint8_t *left) {
  const int A = above[0];
  const int B = above[1];
  const int C = above[2];
  const int D = above[3];
  const int E = above[4];
  const int F = above[5];
  const int G = above[6];
  const int H = above[7];
  (void)stride;
  (void)left;
  DST(0, 0) = AVG3(A, B, C);
  DST(1, 0) = DST(0, 1) = AVG3(B, C, D);
  DST(2, 0) = DST(1, 1) = DST(0, 2) = AVG3(C, D, E);
  DST(3, 0) = DST(2, 1) = DST(1, 2) = DST(0, 3) = AVG3(D, E, F);
  DST(3, 1) = DST(2, 2) = DST(1, 3) = AVG3(E, F, G);
  DST(3, 2) = DST(2, 3) = AVG3(F, G, H);
  DST(3, 3) = AVG3(G, H, H);
}

static void b_d117_predictor_4x4(uint8_t *dst, ptrdiff_t stride,
                                 const uint8_t *above, const uint8_t *left) {
  const int I = left[0];
  const int J = left[1];
  const int K = left[2];
  const int X = above[-1];
  const int A = above[0];
  const int B = above[1];
  const int C = above[2];
  const int D = above[3];
  (void)stride;
  DST(0, 0) = DST(1, 2) = AVG2(X, A);
  DST(1, 0) = DST(2, 2) = AVG2(A, B);
  DST(2, 0) = DST(3, 2) = AVG2(B, C);
  DST(3, 0) = AVG2(C, D);

  DST(0, 3) = AVG3(K, J, I);
  DST(0, 2) = AVG3(J, I, X);
  DST(0, 1) = DST(1, 3) = AVG3(I, X, A);
  DST(1, 1) = DST(2, 3) = AVG3(X, A, B);
  DST(2, 1) = DST(3, 3) = AVG3(A, B, C);
  DST(3, 1) = AVG3(B, C, D);
}

static void b_d135_predictor_4x4(uint8_t *dst, ptrdiff_t stride,
                                 const uint8_t *above, const uint8_t *left) {
  const int I = left[0];
  const int J = left[1];
  const int K = left[2];
  const int L = left[3];
  const int X = above[-1];
  const int A = above[0];
  const int B = above[1];
  const int C = above[2];
  const int D = above[3];
  (void)stride;
  DST(0, 3) = AVG3(J, K, L);
  DST(1, 3) = DST(0, 2) = AVG3(I, J, K);
  DST(2, 3) = DST(1, 2) = DST(0, 1) = AVG3(X, I, J);
  DST(3, 3) = DST(2, 2) = DST(1, 1) = DST(0, 0) = AVG3(A, X, I);
  DST(3, 2) = DST(2, 1) = DST(1, 0) = AVG3(B, A, X);
  DST(3, 1) = DST(2, 0) = AVG3(C, B, A);
  DST(3, 0) = AVG3(D, C, B);
}

static void b_d153_predictor_4x4(uint8_t *dst, ptrdiff_t stride,
                                 const uint8_t *above, const uint8_t *left) {
  const int I = left[0];
  const int J = left[1];
  const int K = left[2];
  const int L = left[3];
  const int X = above[-1];
  const int A = above[0];
  const int B = above[1];
  const int C = above[2];
  (void)stride;
  DST(0, 0) = DST(2, 1) = AVG2(I, X);
  DST(0, 1) = DST(2, 2) = AVG2(J, I);
  DST(0, 2) = DST(2, 3) = AVG2(K, J);
  DST(0, 3) = AVG2(L, K);

  DST(3, 0) = AVG3(A, B, C);
  DST(2, 0) = AVG3(X, A, B);
  DST(1, 0) = DST(3, 1) = AVG3(I, X, A);
  DST(1, 1) = DST(3, 2) = AVG3(J, I, X);
  DST(1, 2) = DST(3, 3) = AVG3(K, J, I);
  DST(1, 3) = AVG3(L, K, J);
}

static void b_dc_predictor_4x4(uint8_t *dst, ptrdiff_t stride,
                               const uint8_t *above, const uint8_t *left) {
  dc_predictor(dst, stride, 4, above, left);
}
static void b_tm_predictor_4x4(uint8_t *dst, ptrdiff_t stride,
                               const uint8_t *above, const uint8_t *left) {
  tm_predictor(dst, stride, 4, above, left);
}

static void (*const pred4x4[10])(uint8_t *, ptrdiff_t, const uint8_t *,
                                 const uint8_t *) = {
  b_dc_predictor_4x4,    /* B_DC_PRED */
  b_tm_predictor_4x4,    /* B_TM_PRED */
  b_ve_predictor_4x4,    /* B_VE_PRED */
  b_he_predictor_4x4,    /* B_HE_PRED */
  b_d45e_predictor_4x4,  /* B_LD_PRED */
  b_d135_predictor_4x4,  /* B_RD_PRED */
  b_d117_predictor_4x4,  /* B_VR_PRED */
  b_d63e_predictor_4x4,  /* B_VL_PRED */
  b_d153_predictor_4x4,  /* B_HD_PRED */
  b_d207_predictor_4x4,  /* B_HU_PRED */
};

void vp8_intra4x4_predict(unsigned char *above, unsigned char *yleft,
                          int left_stride, B_PREDICTION_MODE b_mode,
                          unsigned char *dst, int dst_stride,
                          unsigned char top_left) {
  unsigned char Aboveb[12];
  unsigned char *Above = Aboveb + 4;
  unsigned char Left[4];

  Left[0] = yleft[0];
  Left[1] = yleft[left_stride];
  Left[2] = yleft[2 * left_stride];
  Left[3] = yleft[3 * left_stride];
  zd_memcpy(Above, above, 8);
  Above[-1] = top_left;

  pred4x4[b_mode](dst, dst_stride, Above, Left);
}

void intra_prediction_down_copy(MACROBLOCKD *xd, unsigned char *above_right_src) {
  int dst_stride = xd->dst.y_stride;
  unsigned char *above_right_dst = xd->dst.y_buffer - dst_stride + 16;

  unsigned int *src_ptr = (unsigned int *)above_right_src;
  unsigned int *dst_ptr0 = (unsigned int *)(above_right_dst + 4 * dst_stride);
  unsigned int *dst_ptr1 = (unsigned int *)(above_right_dst + 8 * dst_stride);
  unsigned int *dst_ptr2 = (unsigned int *)(above_right_dst + 12 * dst_stride);

  *dst_ptr0 = *src_ptr;
  *dst_ptr1 = *src_ptr;
  *dst_ptr2 = *src_ptr;
}

void vp8_build_intra_predictors_mby_s(MACROBLOCKD *x, unsigned char *yabove_row,
                                      unsigned char *yleft, int left_stride,
                                      unsigned char *ypred_ptr, int y_stride) {
  MB_PREDICTION_MODE mode = (MB_PREDICTION_MODE)x->mode_info_context->mbmi.mode;
  unsigned char yleft_col[16];
  int i;

  for (i = 0; i < 16; ++i) {
    yleft_col[i] = yleft[i * left_stride];
  }

  switch (mode) {
    case DC_PRED:
      if (x->left_available && x->up_available)
        dc_predictor(ypred_ptr, y_stride, 16, yabove_row, yleft_col);
      else if (x->up_available)
        dc_top_predictor(ypred_ptr, y_stride, 16, yabove_row, yleft_col);
      else if (x->left_available)
        dc_left_predictor(ypred_ptr, y_stride, 16, yabove_row, yleft_col);
      else
        dc_128_predictor(ypred_ptr, y_stride, 16, yabove_row, yleft_col);
      break;
    case V_PRED: v_predictor(ypred_ptr, y_stride, 16, yabove_row, yleft_col); break;
    case H_PRED: h_predictor(ypred_ptr, y_stride, 16, yabove_row, yleft_col); break;
    case TM_PRED: tm_predictor(ypred_ptr, y_stride, 16, yabove_row, yleft_col); break;
    default: break;
  }
}

void vp8_build_intra_predictors_mbuv_s(MACROBLOCKD *x, unsigned char *uabove_row,
                                       unsigned char *vabove_row,
                                       unsigned char *uleft, unsigned char *vleft,
                                       int left_stride, unsigned char *upred_ptr,
                                       unsigned char *vpred_ptr, int pred_stride) {
  MB_PREDICTION_MODE uvmode = (MB_PREDICTION_MODE)x->mode_info_context->mbmi.uv_mode;
  unsigned char uleft_col[8];
  unsigned char vleft_col[8];
  int i;

  for (i = 0; i < 8; ++i) {
    uleft_col[i] = uleft[i * left_stride];
    vleft_col[i] = vleft[i * left_stride];
  }

  switch (uvmode) {
    case DC_PRED:
      if (x->left_available && x->up_available) {
        dc_predictor(upred_ptr, pred_stride, 8, uabove_row, uleft_col);
        dc_predictor(vpred_ptr, pred_stride, 8, vabove_row, vleft_col);
      } else if (x->up_available) {
        dc_top_predictor(upred_ptr, pred_stride, 8, uabove_row, uleft_col);
        dc_top_predictor(vpred_ptr, pred_stride, 8, vabove_row, vleft_col);
      } else if (x->left_available) {
        dc_left_predictor(upred_ptr, pred_stride, 8, uabove_row, uleft_col);
        dc_left_predictor(vpred_ptr, pred_stride, 8, vabove_row, vleft_col);
      } else {
        dc_128_predictor(upred_ptr, pred_stride, 8, uabove_row, uleft_col);
        dc_128_predictor(vpred_ptr, pred_stride, 8, vabove_row, vleft_col);
      }
      break;
    case V_PRED:
      v_predictor(upred_ptr, pred_stride, 8, uabove_row, uleft_col);
      v_predictor(vpred_ptr, pred_stride, 8, vabove_row, vleft_col);
      break;
    case H_PRED:
      h_predictor(upred_ptr, pred_stride, 8, uabove_row, uleft_col);
      h_predictor(vpred_ptr, pred_stride, 8, vabove_row, vleft_col);
      break;
    case TM_PRED:
      tm_predictor(upred_ptr, pred_stride, 8, uabove_row, uleft_col);
      tm_predictor(vpred_ptr, pred_stride, 8, vabove_row, vleft_col);
      break;
    default: break;
  }
}

/* ---------------- sub-pel filters (filter.c) ---------------- */

#define BLOCK_HEIGHT_WIDTH 4
#define VP8_FILTER_WEIGHT 128
#define VP8_FILTER_SHIFT 7

static void filter_block2d_first_pass(unsigned char *src_ptr, int *output_ptr,
                                      unsigned int src_pixels_per_line,
                                      unsigned int pixel_step,
                                      unsigned int output_height,
                                      unsigned int output_width,
                                      const short *vp8_filter) {
  unsigned int i, j;
  int Temp;

  for (i = 0; i < output_height; ++i) {
    for (j = 0; j < output_width; ++j) {
      Temp = ((int)src_ptr[-2 * (int)pixel_step] * vp8_filter[0]) +
             ((int)src_ptr[-1 * (int)pixel_step] * vp8_filter[1]) +
             ((int)src_ptr[0] * vp8_filter[2]) +
             ((int)src_ptr[pixel_step] * vp8_filter[3]) +
             ((int)src_ptr[2 * pixel_step] * vp8_filter[4]) +
             ((int)src_ptr[3 * pixel_step] * vp8_filter[5]) +
             (VP8_FILTER_WEIGHT >> 1); /* Rounding */

      /* Normalize back to 0-255 */
      Temp = Temp >> VP8_FILTER_SHIFT;

      if (Temp < 0) {
        Temp = 0;
      } else if (Temp > 255) {
        Temp = 255;
      }

      output_ptr[j] = Temp;
      src_ptr++;
    }

    /* Next row... */
    src_ptr += src_pixels_per_line - output_width;
    output_ptr += output_width;
  }
}

static void filter_block2d_second_pass(int *src_ptr, unsigned char *output_ptr,
                                       int output_pitch,
                                       unsigned int src_pixels_per_line,
                                       unsigned int pixel_step,
                                       unsigned int output_height,
                                       unsigned int output_width,
                                       const short *vp8_filter) {
  unsigned int i, j;
  int Temp;

  for (i = 0; i < output_height; ++i) {
    for (j = 0; j < output_width; ++j) {
      /* Apply filter */
      Temp = ((int)src_ptr[-2 * (int)pixel_step] * vp8_filter[0]) +
             ((int)src_ptr[-1 * (int)pixel_step] * vp8_filter[1]) +
             ((int)src_ptr[0] * vp8_filter[2]) +
             ((int)src_ptr[pixel_step] * vp8_filter[3]) +
             ((int)src_ptr[2 * pixel_step] * vp8_filter[4]) +
             ((int)src_ptr[3 * pixel_step] * vp8_filter[5]) +
             (VP8_FILTER_WEIGHT >> 1); /* Rounding */

      /* Normalize back to 0-255 */
      Temp = Temp >> VP8_FILTER_SHIFT;

      if (Temp < 0) {
        Temp = 0;
      } else if (Temp > 255) {
        Temp = 255;
      }

      output_ptr[j] = (unsigned char)Temp;
      src_ptr++;
    }

    /* Start next row */
    src_ptr += src_pixels_per_line - output_width;
    output_ptr += output_pitch;
  }
}

static void filter_block2d(unsigned char *src_ptr, unsigned char *output_ptr,
                           unsigned int src_pixels_per_line, int output_pitch,
                           const short *HFilter, const short *VFilter) {
  int FData[9 * 4]; /* Temp data buffer used in filtering */

  /* First filter 1-D horizontally... */
  filter_block2d_first_pass(src_ptr - (2 * src_pixels_per_line), FData,
                            src_pixels_per_line, 1, 9, 4, HFilter);

  /* then filter verticaly... */
  filter_block2d_second_pass(FData + 8, output_ptr, output_pitch, 4, 4, 4, 4,
                             VFilter);
}

void vp8_sixtap_predict4x4(unsigned char *src_ptr, int src_pixels_per_line,
                           int xoffset, int yoffset, unsigned char *dst_ptr,
                           int dst_pitch) {
  const short *HFilter;
  const short *VFilter;

  HFilter = vp8_sub_pel_filters[xoffset]; /* 6 tap */
  VFilter = vp8_sub_pel_filters[yoffset]; /* 6 tap */

  filter_block2d(src_ptr, dst_ptr, src_pixels_per_line, dst_pitch, HFilter,
                 VFilter);
}

void vp8_sixtap_predict8x8(unsigned char *src_ptr, int src_pixels_per_line,
                           int xoffset, int yoffset, unsigned char *dst_ptr,
                           int dst_pitch) {
  const short *HFilter;
  const short *VFilter;
  int FData[13 * 16]; /* Temp data buffer used in filtering */

  HFilter = vp8_sub_pel_filters[xoffset]; /* 6 tap */
  VFilter = vp8_sub_pel_filters[yoffset]; /* 6 tap */

  /* First filter 1-D horizontally... */
  filter_block2d_first_pass(src_ptr - (2 * src_pixels_per_line), FData,
                            src_pixels_per_line, 1, 13, 8, HFilter);

  /* then filter verticaly... */
  filter_block2d_second_pass(FData + 16, dst_ptr, dst_pitch, 8, 8, 8, 8,
                             VFilter);
}

void vp8_sixtap_predict8x4(unsigned char *src_ptr, int src_pixels_per_line,
                           int xoffset, int yoffset, unsigned char *dst_ptr,
                           int dst_pitch) {
  const short *HFilter;
  const short *VFilter;
  int FData[13 * 16]; /* Temp data buffer used in filtering */

  HFilter = vp8_sub_pel_filters[xoffset]; /* 6 tap */
  VFilter = vp8_sub_pel_filters[yoffset]; /* 6 tap */

  /* First filter 1-D horizontally... */
  filter_block2d_first_pass(src_ptr - (2 * src_pixels_per_line), FData,
                            src_pixels_per_line, 1, 9, 8, HFilter);

  /* then filter verticaly... */
  filter_block2d_second_pass(FData + 16, dst_ptr, dst_pitch, 8, 8, 4, 8,
                             VFilter);
}

void vp8_sixtap_predict16x16(unsigned char *src_ptr, int src_pixels_per_line,
                             int xoffset, int yoffset, unsigned char *dst_ptr,
                             int dst_pitch) {
  const short *HFilter;
  const short *VFilter;
  int FData[21 * 24]; /* Temp data buffer used in filtering */

  HFilter = vp8_sub_pel_filters[xoffset]; /* 6 tap */
  VFilter = vp8_sub_pel_filters[yoffset]; /* 6 tap */

  /* First filter 1-D horizontally... */
  filter_block2d_first_pass(src_ptr - (2 * src_pixels_per_line), FData,
                            src_pixels_per_line, 1, 21, 16, HFilter);

  /* then filter verticaly... */
  filter_block2d_second_pass(FData + 32, dst_ptr, dst_pitch, 16, 16, 16, 16,
                             VFilter);
}

static void filter_block2d_bil_first_pass(unsigned char *src_ptr,
                                          unsigned short *dst_ptr,
                                          unsigned int src_stride,
                                          unsigned int height,
                                          unsigned int width,
                                          const short *vp8_filter) {
  unsigned int i, j;

  for (i = 0; i < height; ++i) {
    for (j = 0; j < width; ++j) {
      /* Apply bilinear filter */
      dst_ptr[j] = (unsigned short)(
          (((int)src_ptr[0] * vp8_filter[0]) +
           ((int)src_ptr[1] * vp8_filter[1]) + (VP8_FILTER_WEIGHT / 2)) >>
          VP8_FILTER_SHIFT);
      src_ptr++;
    }

    /* Next row... */
    src_ptr += src_stride - width;
    dst_ptr += width;
  }
}

static void filter_block2d_bil_second_pass(unsigned short *src_ptr,
                                           unsigned char *dst_ptr,
                                           int dst_pitch, unsigned int height,
                                           unsigned int width,
                                           const short *vp8_filter) {
  unsigned int i, j;
  int Temp;

  for (i = 0; i < height; ++i) {
    for (j = 0; j < width; ++j) {
      /* Apply filter */
      Temp = ((int)src_ptr[0] * vp8_filter[0]) +
             ((int)src_ptr[width] * vp8_filter[1]) + (VP8_FILTER_WEIGHT / 2);
      dst_ptr[j] = (unsigned char)(Temp >> VP8_FILTER_SHIFT);
      src_ptr++;
    }

    /* Next row... */
    dst_ptr += dst_pitch;
  }
}

static void filter_block2d_bil(unsigned char *src_ptr, unsigned char *dst_ptr,
                               unsigned int src_pitch, unsigned int dst_pitch,
                               const short *HFilter, const short *VFilter,
                               int Width, int Height) {
  unsigned short FData[17 * 16]; /* Temp data buffer used in filtering */

  /* First filter 1-D horizontally... */
  filter_block2d_bil_first_pass(src_ptr, FData, src_pitch, Height + 1, Width,
                                HFilter);

  /* then 1-D vertically... */
  filter_block2d_bil_second_pass(FData, dst_ptr, dst_pitch, Height, Width,
                                 VFilter);
}

void vp8_bilinear_predict4x4(unsigned char *src_ptr, int src_pixels_per_line,
                             int xoffset, int yoffset, unsigned char *dst_ptr,
                             int dst_pitch) {
  filter_block2d_bil(src_ptr, dst_ptr, src_pixels_per_line, dst_pitch,
                     vp8_bilinear_filters[xoffset],
                     vp8_bilinear_filters[yoffset], 4, 4);
}

void vp8_bilinear_predict8x8(unsigned char *src_ptr, int src_pixels_per_line,
                             int xoffset, int yoffset, unsigned char *dst_ptr,
                             int dst_pitch) {
  filter_block2d_bil(src_ptr, dst_ptr, src_pixels_per_line, dst_pitch,
                     vp8_bilinear_filters[xoffset],
                     vp8_bilinear_filters[yoffset], 8, 8);
}

void vp8_bilinear_predict8x4(unsigned char *src_ptr, int src_pixels_per_line,
                             int xoffset, int yoffset, unsigned char *dst_ptr,
                             int dst_pitch) {
  filter_block2d_bil(src_ptr, dst_ptr, src_pixels_per_line, dst_pitch,
                     vp8_bilinear_filters[xoffset],
                     vp8_bilinear_filters[yoffset], 8, 4);
}

void vp8_bilinear_predict16x16(unsigned char *src_ptr, int src_pixels_per_line,
                               int xoffset, int yoffset, unsigned char *dst_ptr,
                               int dst_pitch) {
  filter_block2d_bil(src_ptr, dst_ptr, src_pixels_per_line, dst_pitch,
                     vp8_bilinear_filters[xoffset],
                     vp8_bilinear_filters[yoffset], 16, 16);
}

/* ---------------- inter prediction (reconinter.c) ---------------- */

static void clamp_mv_to_umv_border(MV *mv, const MACROBLOCKD *xd) {
  if (mv->col < (xd->mb_to_left_edge - (19 << 3))) {
    mv->col = (short)(xd->mb_to_left_edge - (16 << 3));
  } else if (mv->col > xd->mb_to_right_edge + (18 << 3)) {
    mv->col = (short)(xd->mb_to_right_edge + (16 << 3));
  }

  if (mv->row < (xd->mb_to_top_edge - (19 << 3))) {
    mv->row = (short)(xd->mb_to_top_edge - (16 << 3));
  } else if (mv->row > xd->mb_to_bottom_edge + (18 << 3)) {
    mv->row = (short)(xd->mb_to_bottom_edge + (16 << 3));
  }
}

static void clamp_uvmv_to_umv_border(MV *mv, const MACROBLOCKD *xd) {
  mv->col = (short)((2 * mv->col < (xd->mb_to_left_edge - (19 << 3)))
                        ? (xd->mb_to_left_edge - (16 << 3)) >> 1
                        : mv->col);
  mv->col = (short)((2 * mv->col > xd->mb_to_right_edge + (18 << 3))
                        ? (xd->mb_to_right_edge + (16 << 3)) >> 1
                        : mv->col);

  mv->row = (short)((2 * mv->row < (xd->mb_to_top_edge - (19 << 3)))
                        ? (xd->mb_to_top_edge - (16 << 3)) >> 1
                        : mv->row);
  mv->row = (short)((2 * mv->row > xd->mb_to_bottom_edge + (18 << 3))
                        ? (xd->mb_to_bottom_edge + (16 << 3)) >> 1
                        : mv->row);
}

static void build_inter_predictors4b(MACROBLOCKD *x, BLOCKD *d,
                                     unsigned char *dst, int dst_stride,
                                     unsigned char *base_pre, int pre_stride) {
  unsigned char *ptr;
  ptr = base_pre + d->offset + (d->bmi.mv.as_mv.row >> 3) * pre_stride +
        (d->bmi.mv.as_mv.col >> 3);

  if (d->bmi.mv.as_mv.row & 7 || d->bmi.mv.as_mv.col & 7) {
    x->subpixel_predict8x8(ptr, pre_stride, d->bmi.mv.as_mv.col & 7,
                           d->bmi.mv.as_mv.row & 7, dst, dst_stride);
  } else {
    vp8_copy_mem8x8(ptr, pre_stride, dst, dst_stride);
  }
}

static void build_inter_predictors2b(MACROBLOCKD *x, BLOCKD *d,
                                     unsigned char *dst, int dst_stride,
                                     unsigned char *base_pre, int pre_stride) {
  unsigned char *ptr;
  ptr = base_pre + d->offset + (d->bmi.mv.as_mv.row >> 3) * pre_stride +
        (d->bmi.mv.as_mv.col >> 3);

  if (d->bmi.mv.as_mv.row & 7 || d->bmi.mv.as_mv.col & 7) {
    x->subpixel_predict8x4(ptr, pre_stride, d->bmi.mv.as_mv.col & 7,
                           d->bmi.mv.as_mv.row & 7, dst, dst_stride);
  } else {
    vp8_copy_mem8x4(ptr, pre_stride, dst, dst_stride);
  }
}

static void build_inter_predictors_b(BLOCKD *d, unsigned char *dst,
                                     int dst_stride, unsigned char *base_pre,
                                     int pre_stride, vp8_subpix_fn_t sppf) {
  int r;
  unsigned char *ptr;
  ptr = base_pre + d->offset + (d->bmi.mv.as_mv.row >> 3) * pre_stride +
        (d->bmi.mv.as_mv.col >> 3);

  if (d->bmi.mv.as_mv.row & 7 || d->bmi.mv.as_mv.col & 7) {
    sppf(ptr, pre_stride, d->bmi.mv.as_mv.col & 7, d->bmi.mv.as_mv.row & 7, dst,
         dst_stride);
  } else {
    for (r = 0; r < 4; ++r) {
      dst[0] = ptr[0];
      dst[1] = ptr[1];
      dst[2] = ptr[2];
      dst[3] = ptr[3];
      dst += dst_stride;
      ptr += pre_stride;
    }
  }
}

static void vp8_build_inter16x16_predictors_mb(MACROBLOCKD *x,
                                               unsigned char *dst_y,
                                               unsigned char *dst_u,
                                               unsigned char *dst_v,
                                               int dst_ystride,
                                               int dst_uvstride) {
  int offset;
  unsigned char *ptr;
  unsigned char *uptr, *vptr;

  int_mv _16x16mv;

  unsigned char *ptr_base = x->pre.y_buffer;
  int pre_stride = x->pre.y_stride;

  _16x16mv.as_int = x->mode_info_context->mbmi.mv.as_int;

  if (x->mode_info_context->mbmi.need_to_clamp_mvs) {
    clamp_mv_to_umv_border(&_16x16mv.as_mv, x);
  }

  ptr = ptr_base + (_16x16mv.as_mv.row >> 3) * pre_stride +
        (_16x16mv.as_mv.col >> 3);

  if (_16x16mv.as_int & 0x00070007) {
    x->subpixel_predict16x16(ptr, pre_stride, _16x16mv.as_mv.col & 7,
                             _16x16mv.as_mv.row & 7, dst_y, dst_ystride);
  } else {
    vp8_copy_mem16x16(ptr, pre_stride, dst_y, dst_ystride);
  }

  /* calc uv motion vectors */
  _16x16mv.as_mv.row =
      (short)(_16x16mv.as_mv.row +
              (1 | (_16x16mv.as_mv.row >> (sizeof(int) * 8 - 1))));
  _16x16mv.as_mv.col =
      (short)(_16x16mv.as_mv.col +
              (1 | (_16x16mv.as_mv.col >> (sizeof(int) * 8 - 1))));
  _16x16mv.as_mv.row = (short)(_16x16mv.as_mv.row / 2);
  _16x16mv.as_mv.col = (short)(_16x16mv.as_mv.col / 2);
  _16x16mv.as_mv.row = (short)(_16x16mv.as_mv.row & x->fullpixel_mask);
  _16x16mv.as_mv.col = (short)(_16x16mv.as_mv.col & x->fullpixel_mask);

  /* Rounding to full-pel can move the chroma MV outside the border tap
   * window even though the luma MV was already clamped, so clamp again to
   * keep the reference read in bounds and ensure dst_u/dst_v are written. */
  clamp_uvmv_to_umv_border(&_16x16mv.as_mv, x);

  pre_stride >>= 1;
  offset = (_16x16mv.as_mv.row >> 3) * pre_stride + (_16x16mv.as_mv.col >> 3);
  uptr = x->pre.u_buffer + offset;
  vptr = x->pre.v_buffer + offset;

  if (_16x16mv.as_int & 0x00070007) {
    x->subpixel_predict8x8(uptr, pre_stride, _16x16mv.as_mv.col & 7,
                           _16x16mv.as_mv.row & 7, dst_u, dst_uvstride);
    x->subpixel_predict8x8(vptr, pre_stride, _16x16mv.as_mv.col & 7,
                           _16x16mv.as_mv.row & 7, dst_v, dst_uvstride);
  } else {
    vp8_copy_mem8x8(uptr, pre_stride, dst_u, dst_uvstride);
    vp8_copy_mem8x8(vptr, pre_stride, dst_v, dst_uvstride);
  }
}

static void build_4x4uvmvs(MACROBLOCKD *x) {
  int i, j;

  for (i = 0; i < 2; ++i) {
    for (j = 0; j < 2; ++j) {
      int yoffset = i * 8 + j * 2;
      int uoffset = 16 + i * 2 + j;
      int voffset = 20 + i * 2 + j;

      int temp;

      temp = x->mode_info_context->bmi[yoffset + 0].mv.as_mv.row +
             x->mode_info_context->bmi[yoffset + 1].mv.as_mv.row +
             x->mode_info_context->bmi[yoffset + 4].mv.as_mv.row +
             x->mode_info_context->bmi[yoffset + 5].mv.as_mv.row;

      temp += 4 + ((temp >> (sizeof(temp) * 8 - 1)) * 8);

      x->block[uoffset].bmi.mv.as_mv.row = (short)((temp / 8) & x->fullpixel_mask);

      temp = x->mode_info_context->bmi[yoffset + 0].mv.as_mv.col +
             x->mode_info_context->bmi[yoffset + 1].mv.as_mv.col +
             x->mode_info_context->bmi[yoffset + 4].mv.as_mv.col +
             x->mode_info_context->bmi[yoffset + 5].mv.as_mv.col;

      temp += 4 + ((temp >> (sizeof(temp) * 8 - 1)) * 8);

      x->block[uoffset].bmi.mv.as_mv.col = (short)((temp / 8) & x->fullpixel_mask);

      if (x->mode_info_context->mbmi.need_to_clamp_mvs) {
        clamp_uvmv_to_umv_border(&x->block[uoffset].bmi.mv.as_mv, x);
      }

      x->block[voffset].bmi.mv.as_int = x->block[uoffset].bmi.mv.as_int;
    }
  }
}

static void build_inter4x4_predictors_mb(MACROBLOCKD *x) {
  int i;
  unsigned char *base_dst = x->dst.y_buffer;
  unsigned char *base_pre = x->pre.y_buffer;

  if (x->mode_info_context->mbmi.partitioning < 3) {
    BLOCKD *b;
    int dst_stride = x->dst.y_stride;

    x->block[0].bmi = x->mode_info_context->bmi[0];
    x->block[2].bmi = x->mode_info_context->bmi[2];
    x->block[8].bmi = x->mode_info_context->bmi[8];
    x->block[10].bmi = x->mode_info_context->bmi[10];
    if (x->mode_info_context->mbmi.need_to_clamp_mvs) {
      clamp_mv_to_umv_border(&x->block[0].bmi.mv.as_mv, x);
      clamp_mv_to_umv_border(&x->block[2].bmi.mv.as_mv, x);
      clamp_mv_to_umv_border(&x->block[8].bmi.mv.as_mv, x);
      clamp_mv_to_umv_border(&x->block[10].bmi.mv.as_mv, x);
    }

    b = &x->block[0];
    build_inter_predictors4b(x, b, base_dst + b->offset, dst_stride, base_pre,
                             dst_stride);
    b = &x->block[2];
    build_inter_predictors4b(x, b, base_dst + b->offset, dst_stride, base_pre,
                             dst_stride);
    b = &x->block[8];
    build_inter_predictors4b(x, b, base_dst + b->offset, dst_stride, base_pre,
                             dst_stride);
    b = &x->block[10];
    build_inter_predictors4b(x, b, base_dst + b->offset, dst_stride, base_pre,
                             dst_stride);
  } else {
    for (i = 0; i < 16; i += 2) {
      BLOCKD *d0 = &x->block[i];
      BLOCKD *d1 = &x->block[i + 1];
      int dst_stride = x->dst.y_stride;

      x->block[i + 0].bmi = x->mode_info_context->bmi[i + 0];
      x->block[i + 1].bmi = x->mode_info_context->bmi[i + 1];
      if (x->mode_info_context->mbmi.need_to_clamp_mvs) {
        clamp_mv_to_umv_border(&x->block[i + 0].bmi.mv.as_mv, x);
        clamp_mv_to_umv_border(&x->block[i + 1].bmi.mv.as_mv, x);
      }

      if (d0->bmi.mv.as_int == d1->bmi.mv.as_int) {
        build_inter_predictors2b(x, d0, base_dst + d0->offset, dst_stride,
                                 base_pre, dst_stride);
      } else {
        build_inter_predictors_b(d0, base_dst + d0->offset, dst_stride,
                                 base_pre, dst_stride, x->subpixel_predict);
        build_inter_predictors_b(d1, base_dst + d1->offset, dst_stride,
                                 base_pre, dst_stride, x->subpixel_predict);
      }
    }
  }
  base_dst = x->dst.u_buffer;
  base_pre = x->pre.u_buffer;
  for (i = 16; i < 20; i += 2) {
    BLOCKD *d0 = &x->block[i];
    BLOCKD *d1 = &x->block[i + 1];
    int dst_stride = x->dst.uv_stride;

    if (d0->bmi.mv.as_int == d1->bmi.mv.as_int) {
      build_inter_predictors2b(x, d0, base_dst + d0->offset, dst_stride,
                               base_pre, dst_stride);
    } else {
      build_inter_predictors_b(d0, base_dst + d0->offset, dst_stride, base_pre,
                               dst_stride, x->subpixel_predict);
      build_inter_predictors_b(d1, base_dst + d1->offset, dst_stride, base_pre,
                               dst_stride, x->subpixel_predict);
    }
  }

  base_dst = x->dst.v_buffer;
  base_pre = x->pre.v_buffer;
  for (i = 20; i < 24; i += 2) {
    BLOCKD *d0 = &x->block[i];
    BLOCKD *d1 = &x->block[i + 1];
    int dst_stride = x->dst.uv_stride;

    if (d0->bmi.mv.as_int == d1->bmi.mv.as_int) {
      build_inter_predictors2b(x, d0, base_dst + d0->offset, dst_stride,
                               base_pre, dst_stride);
    } else {
      build_inter_predictors_b(d0, base_dst + d0->offset, dst_stride, base_pre,
                               dst_stride, x->subpixel_predict);
      build_inter_predictors_b(d1, base_dst + d1->offset, dst_stride, base_pre,
                               dst_stride, x->subpixel_predict);
    }
  }
}

void vp8_build_inter_predictors_mb(MACROBLOCKD *xd) {
  if (xd->mode_info_context->mbmi.mode != SPLITMV) {
    vp8_build_inter16x16_predictors_mb(xd, xd->dst.y_buffer, xd->dst.u_buffer,
                                       xd->dst.v_buffer, xd->dst.y_stride,
                                       xd->dst.uv_stride);
  } else {
    build_4x4uvmvs(xd);
    build_inter4x4_predictors_mb(xd);
  }
}

/* ---------------- loop filter (loopfilter_filters.c, vp8_loopfilter.c) ---------------- */

static signed char vp8_signed_char_clamp(int t) {
  t = (t < -128 ? -128 : t);
  t = (t > 127 ? 127 : t);
  return (signed char)t;
}

/* should we apply any filter at all ( 11111111 yes, 00000000 no) */
static signed char vp8_filter_mask(unsigned char limit, unsigned char blimit,
                                   unsigned char p3, unsigned char p2,
                                   unsigned char p1, unsigned char p0,
                                   unsigned char q0, unsigned char q1,
                                   unsigned char q2, unsigned char q3) {
  signed char mask = 0;
  mask |= (abs(p3 - p2) > limit);
  mask |= (abs(p2 - p1) > limit);
  mask |= (abs(p1 - p0) > limit);
  mask |= (abs(q1 - q0) > limit);
  mask |= (abs(q2 - q1) > limit);
  mask |= (abs(q3 - q2) > limit);
  mask |= (abs(p0 - q0) * 2 + abs(p1 - q1) / 2 > blimit);
  return (signed char)(mask - 1);
}

/* is there high variance internal edge ( 11111111 yes, 00000000 no) */
static signed char vp8_hevmask(unsigned char thresh, unsigned char p1,
                               unsigned char p0, unsigned char q0,
                               unsigned char q1) {
  signed char hev = 0;
  hev |= (abs(p1 - p0) > thresh) * -1;
  hev |= (abs(q1 - q0) > thresh) * -1;
  return hev;
}

static void vp8_filter(signed char mask, unsigned char hev,
                       unsigned char *op1, unsigned char *op0,
                       unsigned char *oq0, unsigned char *oq1) {
  signed char ps0, qs0;
  signed char ps1, qs1;
  signed char filter_value, Filter1, Filter2;
  signed char u;

  ps1 = (signed char)(*op1 ^ 0x80);
  ps0 = (signed char)(*op0 ^ 0x80);
  qs0 = (signed char)(*oq0 ^ 0x80);
  qs1 = (signed char)(*oq1 ^ 0x80);

  /* add outer taps if we have high edge variance */
  filter_value = vp8_signed_char_clamp(ps1 - qs1);
  filter_value &= hev;

  /* inner taps */
  filter_value = vp8_signed_char_clamp(filter_value + 3 * (qs0 - ps0));
  filter_value &= mask;

  /* save bottom 3 bits so that we round one side +4 and the other +3
   * if it equals 4 we'll set it to adjust by -1 to account for the fact
   * we'd round it by 3 the other way
   */
  Filter1 = vp8_signed_char_clamp(filter_value + 4);
  Filter2 = vp8_signed_char_clamp(filter_value + 3);
  Filter1 >>= 3;
  Filter2 >>= 3;
  u = vp8_signed_char_clamp(qs0 - Filter1);
  *oq0 = (unsigned char)(u ^ 0x80);
  u = vp8_signed_char_clamp(ps0 + Filter2);
  *op0 = (unsigned char)(u ^ 0x80);
  filter_value = Filter1;

  /* outer tap adjustments */
  filter_value += 1;
  filter_value >>= 1;
  filter_value &= ~hev;

  u = vp8_signed_char_clamp(qs1 - filter_value);
  *oq1 = (unsigned char)(u ^ 0x80);
  u = vp8_signed_char_clamp(ps1 + filter_value);
  *op1 = (unsigned char)(u ^ 0x80);
}

static void loop_filter_horizontal_edge_c(unsigned char *s, int p,
                                          const unsigned char *blimit,
                                          const unsigned char *limit,
                                          const unsigned char *thresh,
                                          int count) {
  int hev = 0;
  signed char mask = 0;
  int i = 0;

  do {
    mask = vp8_filter_mask(limit[0], blimit[0], s[-4 * p], s[-3 * p], s[-2 * p],
                           s[-1 * p], s[0 * p], s[1 * p], s[2 * p], s[3 * p]);

    hev = vp8_hevmask(thresh[0], s[-2 * p], s[-1 * p], s[0 * p], s[1 * p]);

    vp8_filter(mask, (unsigned char)hev, s - 2 * p, s - 1 * p, s, s + 1 * p);

    ++s;
  } while (++i < count * 8);
}

static void loop_filter_vertical_edge_c(unsigned char *s, int p,
                                        const unsigned char *blimit,
                                        const unsigned char *limit,
                                        const unsigned char *thresh,
                                        int count) {
  int hev = 0;
  signed char mask = 0;
  int i = 0;

  do {
    mask = vp8_filter_mask(limit[0], blimit[0], s[-4], s[-3], s[-2], s[-1],
                           s[0], s[1], s[2], s[3]);

    hev = vp8_hevmask(thresh[0], s[-2], s[-1], s[0], s[1]);

    vp8_filter(mask, (unsigned char)hev, s - 2, s - 1, s, s + 1);

    s += p;
  } while (++i < count * 8);
}

static void vp8_mbfilter(signed char mask, unsigned char hev,
                         unsigned char *op2, unsigned char *op1,
                         unsigned char *op0, unsigned char *oq0,
                         unsigned char *oq1, unsigned char *oq2) {
  signed char s, u;
  signed char filter_value, Filter1, Filter2;
  signed char ps2 = (signed char)(*op2 ^ 0x80);
  signed char ps1 = (signed char)(*op1 ^ 0x80);
  signed char ps0 = (signed char)(*op0 ^ 0x80);
  signed char qs0 = (signed char)(*oq0 ^ 0x80);
  signed char qs1 = (signed char)(*oq1 ^ 0x80);
  signed char qs2 = (signed char)(*oq2 ^ 0x80);

  /* add outer taps if we have high edge variance */
  filter_value = vp8_signed_char_clamp(ps1 - qs1);
  filter_value = vp8_signed_char_clamp(filter_value + 3 * (qs0 - ps0));
  filter_value &= mask;

  Filter2 = filter_value;
  Filter2 &= hev;

  /* save bottom 3 bits so that we round one side +4 and the other +3 */
  Filter1 = vp8_signed_char_clamp(Filter2 + 4);
  Filter2 = vp8_signed_char_clamp(Filter2 + 3);
  Filter1 >>= 3;
  Filter2 >>= 3;
  qs0 = vp8_signed_char_clamp(qs0 - Filter1);
  ps0 = vp8_signed_char_clamp(ps0 + Filter2);

  /* only apply wider filter if not high edge variance */
  filter_value &= ~hev;
  Filter2 = filter_value;

  /* roughly 3/7th difference across boundary */
  u = vp8_signed_char_clamp((63 + Filter2 * 27) >> 7);
  s = vp8_signed_char_clamp(qs0 - u);
  *oq0 = (unsigned char)(s ^ 0x80);
  s = vp8_signed_char_clamp(ps0 + u);
  *op0 = (unsigned char)(s ^ 0x80);

  /* roughly 2/7th difference across boundary */
  u = vp8_signed_char_clamp((63 + Filter2 * 18) >> 7);
  s = vp8_signed_char_clamp(qs1 - u);
  *oq1 = (unsigned char)(s ^ 0x80);
  s = vp8_signed_char_clamp(ps1 + u);
  *op1 = (unsigned char)(s ^ 0x80);

  /* roughly 1/7th difference across boundary */
  u = vp8_signed_char_clamp((63 + Filter2 * 9) >> 7);
  s = vp8_signed_char_clamp(qs2 - u);
  *oq2 = (unsigned char)(s ^ 0x80);
  s = vp8_signed_char_clamp(ps2 + u);
  *op2 = (unsigned char)(s ^ 0x80);
}

static void mbloop_filter_horizontal_edge_c(unsigned char *s, int p,
                                            const unsigned char *blimit,
                                            const unsigned char *limit,
                                            const unsigned char *thresh,
                                            int count) {
  signed char hev = 0;
  signed char mask = 0;
  int i = 0;

  do {
    mask = vp8_filter_mask(limit[0], blimit[0], s[-4 * p], s[-3 * p], s[-2 * p],
                           s[-1 * p], s[0 * p], s[1 * p], s[2 * p], s[3 * p]);

    hev = vp8_hevmask(thresh[0], s[-2 * p], s[-1 * p], s[0 * p], s[1 * p]);

    vp8_mbfilter(mask, (unsigned char)hev, s - 3 * p, s - 2 * p, s - 1 * p, s,
                 s + 1 * p, s + 2 * p);

    ++s;
  } while (++i < count * 8);
}

static void mbloop_filter_vertical_edge_c(unsigned char *s, int p,
                                          const unsigned char *blimit,
                                          const unsigned char *limit,
                                          const unsigned char *thresh,
                                          int count) {
  signed char hev = 0;
  signed char mask = 0;
  int i = 0;

  do {
    mask = vp8_filter_mask(limit[0], blimit[0], s[-4], s[-3], s[-2], s[-1],
                           s[0], s[1], s[2], s[3]);

    hev = vp8_hevmask(thresh[0], s[-2], s[-1], s[0], s[1]);

    vp8_mbfilter(mask, (unsigned char)hev, s - 3, s - 2, s - 1, s, s + 1,
                 s + 2);

    s += p;
  } while (++i < count * 8);
}

/* should we apply any filter at all ( 11111111 yes, 00000000 no) */
static signed char vp8_simple_filter_mask(unsigned char blimit,
                                          unsigned char p1, unsigned char p0,
                                          unsigned char q0, unsigned char q1) {
  signed char mask =
      (signed char)((abs(p0 - q0) * 2 + abs(p1 - q1) / 2 <= blimit) * -1);
  return mask;
}

static void vp8_simple_filter(signed char mask, unsigned char *op1,
                              unsigned char *op0, unsigned char *oq0,
                              unsigned char *oq1) {
  signed char filter_value, Filter1, Filter2;
  signed char p1 = (signed char)(*op1 ^ 0x80);
  signed char p0 = (signed char)(*op0 ^ 0x80);
  signed char q0 = (signed char)(*oq0 ^ 0x80);
  signed char q1 = (signed char)(*oq1 ^ 0x80);
  signed char u;

  filter_value = vp8_signed_char_clamp(p1 - q1);
  filter_value = vp8_signed_char_clamp(filter_value + 3 * (q0 - p0));
  filter_value &= mask;

  /* save bottom 3 bits so that we round one side +4 and the other +3 */
  Filter1 = vp8_signed_char_clamp(filter_value + 4);
  Filter1 >>= 3;
  u = vp8_signed_char_clamp(q0 - Filter1);
  *oq0 = (unsigned char)(u ^ 0x80);

  Filter2 = vp8_signed_char_clamp(filter_value + 3);
  Filter2 >>= 3;
  u = vp8_signed_char_clamp(p0 + Filter2);
  *op0 = (unsigned char)(u ^ 0x80);
}

static void loop_filter_simple_horizontal_edge_c(unsigned char *y_ptr,
                                                 int y_stride,
                                                 const unsigned char *blimit) {
  signed char mask = 0;
  int i = 0;

  do {
    mask = vp8_simple_filter_mask(blimit[0], y_ptr[-2 * y_stride],
                                  y_ptr[-1 * y_stride], y_ptr[0 * y_stride],
                                  y_ptr[1 * y_stride]);
    vp8_simple_filter(mask, y_ptr - 2 * y_stride, y_ptr - 1 * y_stride, y_ptr,
                      y_ptr + 1 * y_stride);
    ++y_ptr;
  } while (++i < 16);
}

static void loop_filter_simple_vertical_edge_c(unsigned char *y_ptr,
                                               int y_stride,
                                               const unsigned char *blimit) {
  signed char mask = 0;
  int i = 0;

  do {
    mask = vp8_simple_filter_mask(blimit[0], y_ptr[-2], y_ptr[-1], y_ptr[0],
                                  y_ptr[1]);
    vp8_simple_filter(mask, y_ptr - 2, y_ptr - 1, y_ptr, y_ptr + 1);
    y_ptr += y_stride;
  } while (++i < 16);
}

/* Horizontal MB Filtering */
static void loop_filter_mbh(unsigned char *y_ptr, unsigned char *u_ptr,
                            unsigned char *v_ptr, int y_stride, int uv_stride,
                            loop_filter_info *lfi) {
  mbloop_filter_horizontal_edge_c(y_ptr, y_stride, lfi->mblim, lfi->lim,
                                  lfi->hev_thr, 2);

  if (u_ptr) {
    mbloop_filter_horizontal_edge_c(u_ptr, uv_stride, lfi->mblim, lfi->lim,
                                    lfi->hev_thr, 1);
  }

  if (v_ptr) {
    mbloop_filter_horizontal_edge_c(v_ptr, uv_stride, lfi->mblim, lfi->lim,
                                    lfi->hev_thr, 1);
  }
}

/* Vertical MB Filtering */
static void loop_filter_mbv(unsigned char *y_ptr, unsigned char *u_ptr,
                            unsigned char *v_ptr, int y_stride, int uv_stride,
                            loop_filter_info *lfi) {
  mbloop_filter_vertical_edge_c(y_ptr, y_stride, lfi->mblim, lfi->lim,
                                lfi->hev_thr, 2);

  if (u_ptr) {
    mbloop_filter_vertical_edge_c(u_ptr, uv_stride, lfi->mblim, lfi->lim,
                                  lfi->hev_thr, 1);
  }

  if (v_ptr) {
    mbloop_filter_vertical_edge_c(v_ptr, uv_stride, lfi->mblim, lfi->lim,
                                  lfi->hev_thr, 1);
  }
}

/* Horizontal B Filtering */
static void loop_filter_bh(unsigned char *y_ptr, unsigned char *u_ptr,
                           unsigned char *v_ptr, int y_stride, int uv_stride,
                           loop_filter_info *lfi) {
  loop_filter_horizontal_edge_c(y_ptr + 4 * y_stride, y_stride, lfi->blim,
                                lfi->lim, lfi->hev_thr, 2);
  loop_filter_horizontal_edge_c(y_ptr + 8 * y_stride, y_stride, lfi->blim,
                                lfi->lim, lfi->hev_thr, 2);
  loop_filter_horizontal_edge_c(y_ptr + 12 * y_stride, y_stride, lfi->blim,
                                lfi->lim, lfi->hev_thr, 2);

  if (u_ptr) {
    loop_filter_horizontal_edge_c(u_ptr + 4 * uv_stride, uv_stride, lfi->blim,
                                  lfi->lim, lfi->hev_thr, 1);
  }

  if (v_ptr) {
    loop_filter_horizontal_edge_c(v_ptr + 4 * uv_stride, uv_stride, lfi->blim,
                                  lfi->lim, lfi->hev_thr, 1);
  }
}

static void loop_filter_bhs(unsigned char *y_ptr, int y_stride,
                            const unsigned char *blimit) {
  loop_filter_simple_horizontal_edge_c(y_ptr + 4 * y_stride, y_stride, blimit);
  loop_filter_simple_horizontal_edge_c(y_ptr + 8 * y_stride, y_stride, blimit);
  loop_filter_simple_horizontal_edge_c(y_ptr + 12 * y_stride, y_stride,
                                       blimit);
}

/* Vertical B Filtering */
static void loop_filter_bv(unsigned char *y_ptr, unsigned char *u_ptr,
                           unsigned char *v_ptr, int y_stride, int uv_stride,
                           loop_filter_info *lfi) {
  loop_filter_vertical_edge_c(y_ptr + 4, y_stride, lfi->blim, lfi->lim,
                              lfi->hev_thr, 2);
  loop_filter_vertical_edge_c(y_ptr + 8, y_stride, lfi->blim, lfi->lim,
                              lfi->hev_thr, 2);
  loop_filter_vertical_edge_c(y_ptr + 12, y_stride, lfi->blim, lfi->lim,
                              lfi->hev_thr, 2);

  if (u_ptr) {
    loop_filter_vertical_edge_c(u_ptr + 4, uv_stride, lfi->blim, lfi->lim,
                                lfi->hev_thr, 1);
  }

  if (v_ptr) {
    loop_filter_vertical_edge_c(v_ptr + 4, uv_stride, lfi->blim, lfi->lim,
                                lfi->hev_thr, 1);
  }
}

static void loop_filter_bvs(unsigned char *y_ptr, int y_stride,
                            const unsigned char *blimit) {
  loop_filter_simple_vertical_edge_c(y_ptr + 4, y_stride, blimit);
  loop_filter_simple_vertical_edge_c(y_ptr + 8, y_stride, blimit);
  loop_filter_simple_vertical_edge_c(y_ptr + 12, y_stride, blimit);
}

/* simple MB wrappers (rtcd_defs.pl aliases) */
static void loop_filter_simple_mbv(unsigned char *y_ptr, int y_stride,
                                   const unsigned char *blimit) {
  loop_filter_simple_vertical_edge_c(y_ptr, y_stride, blimit);
}
static void loop_filter_simple_mbh(unsigned char *y_ptr, int y_stride,
                                   const unsigned char *blimit) {
  loop_filter_simple_horizontal_edge_c(y_ptr, y_stride, blimit);
}

static void lf_init_lut(loop_filter_info_n *lfi) {
  int filt_lvl;

  for (filt_lvl = 0; filt_lvl <= MAX_LOOP_FILTER; ++filt_lvl) {
    if (filt_lvl >= 40) {
      lfi->hev_thr_lut[KEY_FRAME][filt_lvl] = 2;
      lfi->hev_thr_lut[INTER_FRAME][filt_lvl] = 3;
    } else if (filt_lvl >= 20) {
      lfi->hev_thr_lut[KEY_FRAME][filt_lvl] = 1;
      lfi->hev_thr_lut[INTER_FRAME][filt_lvl] = 2;
    } else if (filt_lvl >= 15) {
      lfi->hev_thr_lut[KEY_FRAME][filt_lvl] = 1;
      lfi->hev_thr_lut[INTER_FRAME][filt_lvl] = 1;
    } else {
      lfi->hev_thr_lut[KEY_FRAME][filt_lvl] = 0;
      lfi->hev_thr_lut[INTER_FRAME][filt_lvl] = 0;
    }
  }

  lfi->mode_lf_lut[DC_PRED] = 1;
  lfi->mode_lf_lut[V_PRED] = 1;
  lfi->mode_lf_lut[H_PRED] = 1;
  lfi->mode_lf_lut[TM_PRED] = 1;
  lfi->mode_lf_lut[B_PRED] = 0;

  lfi->mode_lf_lut[ZEROMV] = 1;
  lfi->mode_lf_lut[NEARESTMV] = 2;
  lfi->mode_lf_lut[NEARMV] = 2;
  lfi->mode_lf_lut[NEWMV] = 2;
  lfi->mode_lf_lut[SPLITMV] = 3;
}

static void loop_filter_update_sharpness(loop_filter_info_n *lfi,
                                         int sharpness_lvl) {
  int i;

  for (i = 0; i <= MAX_LOOP_FILTER; ++i) {
    int filt_lvl = i;
    int block_inside_limit = 0;

    block_inside_limit = filt_lvl >> (sharpness_lvl > 0);
    block_inside_limit = block_inside_limit >> (sharpness_lvl > 4);

    if (sharpness_lvl > 0) {
      if (block_inside_limit > (9 - sharpness_lvl)) {
        block_inside_limit = (9 - sharpness_lvl);
      }
    }

    if (block_inside_limit < 1) block_inside_limit = 1;

    zd_memset(lfi->lim[i], block_inside_limit, SIMD_WIDTH);
    zd_memset(lfi->blim[i], (2 * filt_lvl + block_inside_limit), SIMD_WIDTH);
    zd_memset(lfi->mblim[i], (2 * (filt_lvl + 2) + block_inside_limit),
              SIMD_WIDTH);
  }
}

void vp8_loop_filter_init(zvp8_ctx_impl *cm) {
  loop_filter_info_n *lfi = &cm->lf_info;
  int i;

  loop_filter_update_sharpness(lfi, cm->sharpness_level);
  cm->last_sharpness_level = cm->sharpness_level;

  lf_init_lut(lfi);

  for (i = 0; i < 4; ++i) {
    zd_memset(lfi->hev_thr[i], i, SIMD_WIDTH);
  }
}

void vp8_loop_filter_frame_init(zvp8_ctx_impl *cm, MACROBLOCKD *mbd,
                                int default_filt_lvl) {
  int seg, ref, mode;

  loop_filter_info_n *lfi = &cm->lf_info;

  if (cm->last_sharpness_level != cm->sharpness_level) {
    loop_filter_update_sharpness(lfi, cm->sharpness_level);
    cm->last_sharpness_level = cm->sharpness_level;
  }

  for (seg = 0; seg < MAX_MB_SEGMENTS; ++seg) {
    int lvl_seg = default_filt_lvl;
    int lvl_ref, lvl_mode;

    if (mbd->segmentation_enabled) {
      if (mbd->mb_segment_abs_delta == SEGMENT_ABSDATA) {
        lvl_seg = mbd->segment_feature_data[MB_LVL_ALT_LF][seg];
      } else {
        lvl_seg += mbd->segment_feature_data[MB_LVL_ALT_LF][seg];
      }
      lvl_seg = (lvl_seg > 0) ? ((lvl_seg > 63) ? 63 : lvl_seg) : 0;
    }

    if (!mbd->mode_ref_lf_delta_enabled) {
      zd_memset(lfi->lvl[seg][0], lvl_seg, 4 * 4);
      continue;
    }

    /* INTRA_FRAME */
    ref = INTRA_FRAME;

    lvl_ref = lvl_seg + mbd->ref_lf_deltas[ref];

    mode = 0; /* B_PRED */
    lvl_mode = lvl_ref + mbd->mode_lf_deltas[mode];
    lvl_mode = (lvl_mode > 0) ? (lvl_mode > 63 ? 63 : lvl_mode) : 0;

    lfi->lvl[seg][ref][mode] = (unsigned char)lvl_mode;

    mode = 1; /* all the rest of Intra modes */
    lvl_mode = (lvl_ref > 0) ? (lvl_ref > 63 ? 63 : lvl_ref) : 0;
    lfi->lvl[seg][ref][mode] = (unsigned char)lvl_mode;

    /* LAST, GOLDEN, ALT */
    for (ref = 1; ref < MAX_REF_FRAMES; ++ref) {
      lvl_ref = lvl_seg + mbd->ref_lf_deltas[ref];

      for (mode = 1; mode < 4; ++mode) {
        lvl_mode = lvl_ref + mbd->mode_lf_deltas[mode];
        lvl_mode = (lvl_mode > 0) ? (lvl_mode > 63 ? 63 : lvl_mode) : 0;

        lfi->lvl[seg][ref][mode] = (unsigned char)lvl_mode;
      }
    }
  }
}

void vp8_loop_filter_row_normal(zvp8_ctx_impl *cm, MODE_INFO *mode_info_context,
                                int mb_row, int post_ystride, int post_uvstride,
                                unsigned char *y_ptr, unsigned char *u_ptr,
                                unsigned char *v_ptr) {
  int mb_col;
  int filter_level;
  loop_filter_info_n *lfi_n = &cm->lf_info;
  loop_filter_info lfi;
  FRAME_TYPE frame_type = cm->frame_type;

  for (mb_col = 0; mb_col < cm->mb_cols; ++mb_col) {
    int skip_lf = (mode_info_context->mbmi.mode != B_PRED &&
                   mode_info_context->mbmi.mode != SPLITMV &&
                   mode_info_context->mbmi.mb_skip_coeff);

    const int mode_index = lfi_n->mode_lf_lut[mode_info_context->mbmi.mode];
    const int seg = mode_info_context->mbmi.segment_id;
    const int ref_frame = mode_info_context->mbmi.ref_frame;

    filter_level = lfi_n->lvl[seg][ref_frame][mode_index];

    if (filter_level) {
      const int hev_index = lfi_n->hev_thr_lut[frame_type][filter_level];
      lfi.mblim = lfi_n->mblim[filter_level];
      lfi.blim = lfi_n->blim[filter_level];
      lfi.lim = lfi_n->lim[filter_level];
      lfi.hev_thr = lfi_n->hev_thr[hev_index];

      if (mb_col > 0)
        loop_filter_mbv(y_ptr, u_ptr, v_ptr, post_ystride, post_uvstride, &lfi);

      if (!skip_lf)
        loop_filter_bv(y_ptr, u_ptr, v_ptr, post_ystride, post_uvstride, &lfi);

      /* don't apply across umv border */
      if (mb_row > 0)
        loop_filter_mbh(y_ptr, u_ptr, v_ptr, post_ystride, post_uvstride, &lfi);

      if (!skip_lf)
        loop_filter_bh(y_ptr, u_ptr, v_ptr, post_ystride, post_uvstride, &lfi);
    }

    y_ptr += 16;
    u_ptr += 8;
    v_ptr += 8;

    mode_info_context++;
  }
}

void vp8_loop_filter_row_simple(zvp8_ctx_impl *cm, MODE_INFO *mode_info_context,
                                int mb_row, int post_ystride,
                                unsigned char *y_ptr) {
  int mb_col;
  int filter_level;
  loop_filter_info_n *lfi_n = &cm->lf_info;

  for (mb_col = 0; mb_col < cm->mb_cols; ++mb_col) {
    int skip_lf = (mode_info_context->mbmi.mode != B_PRED &&
                   mode_info_context->mbmi.mode != SPLITMV &&
                   mode_info_context->mbmi.mb_skip_coeff);

    const int mode_index = lfi_n->mode_lf_lut[mode_info_context->mbmi.mode];
    const int seg = mode_info_context->mbmi.segment_id;
    const int ref_frame = mode_info_context->mbmi.ref_frame;

    filter_level = lfi_n->lvl[seg][ref_frame][mode_index];

    if (filter_level) {
      if (mb_col > 0)
        loop_filter_simple_mbv(y_ptr, post_ystride, lfi_n->mblim[filter_level]);

      if (!skip_lf)
        loop_filter_bvs(y_ptr, post_ystride, lfi_n->blim[filter_level]);

      /* don't apply across umv border */
      if (mb_row > 0)
        loop_filter_simple_mbh(y_ptr, post_ystride, lfi_n->mblim[filter_level]);

      if (!skip_lf)
        loop_filter_bhs(y_ptr, post_ystride, lfi_n->blim[filter_level]);
    }

    y_ptr += 16;

    mode_info_context++;
  }
}

/* ---------------- intra recon setup + frame extension ---------------- */

void vp8_setup_intra_recon(YV12 *ybf) {
  int i;

  zd_memset(ybf->y_buffer - 1 - ybf->y_stride, 127, (size_t)ybf->y_width + 5);
  for (i = 0; i < ybf->y_height; ++i) {
    ybf->y_buffer[ybf->y_stride * i - 1] = (unsigned char)129;
  }

  zd_memset(ybf->u_buffer - 1 - ybf->uv_stride, 127, (size_t)ybf->uv_width + 5);
  for (i = 0; i < ybf->uv_height; ++i) {
    ybf->u_buffer[ybf->uv_stride * i - 1] = (unsigned char)129;
  }

  zd_memset(ybf->v_buffer - 1 - ybf->uv_stride, 127, (size_t)ybf->uv_width + 5);
  for (i = 0; i < ybf->uv_height; ++i) {
    ybf->v_buffer[ybf->uv_stride * i - 1] = (unsigned char)129;
  }
}

void vp8_setup_intra_recon_top_line(YV12 *ybf) {
  zd_memset(ybf->y_buffer - 1 - ybf->y_stride, 127, (size_t)ybf->y_width + 5);
  zd_memset(ybf->u_buffer - 1 - ybf->uv_stride, 127, (size_t)ybf->uv_width + 5);
  zd_memset(ybf->v_buffer - 1 - ybf->uv_stride, 127, (size_t)ybf->uv_width + 5);
}

void vp8_extend_mb_row(YV12 *ybf, unsigned char *YPtr, unsigned char *UPtr,
                       unsigned char *VPtr) {
  int i;

  YPtr += ybf->y_stride * 14;
  UPtr += ybf->uv_stride * 6;
  VPtr += ybf->uv_stride * 6;

  for (i = 0; i < 4; ++i) {
    YPtr[i] = YPtr[-1];
    UPtr[i] = UPtr[-1];
    VPtr[i] = VPtr[-1];
  }

  YPtr += ybf->y_stride;
  UPtr += ybf->uv_stride;
  VPtr += ybf->uv_stride;

  for (i = 0; i < 4; ++i) {
    YPtr[i] = YPtr[-1];
    UPtr[i] = UPtr[-1];
    VPtr[i] = VPtr[-1];
  }
}

void yv12_extend_frame_left_right(YV12 *ybf, unsigned char *y_ptr,
                                  unsigned char *u_ptr, unsigned char *v_ptr) {
  /* Verbatim yv12_extend_frame_left_right_c: extends exactly 16 Y rows and
   * 8 UV rows starting at the passed row pointers (NOT the whole frame). */
  int i;
  unsigned char *src_ptr1, *src_ptr2;
  unsigned char *dest_ptr1, *dest_ptr2;
  unsigned int Border;
  int plane_stride, plane_height, plane_width;

  Border = ybf->border;
  plane_stride = ybf->y_stride;
  plane_height = 16;
  plane_width = ybf->y_width;

  src_ptr1 = y_ptr;
  src_ptr2 = src_ptr1 + plane_width - 1;
  dest_ptr1 = src_ptr1 - Border;
  dest_ptr2 = src_ptr2 + 1;
  for (i = 0; i < plane_height; ++i) {
    zd_memset(dest_ptr1, src_ptr1[0], Border);
    zd_memset(dest_ptr2, src_ptr2[0], Border);
    src_ptr1 += plane_stride;
    src_ptr2 += plane_stride;
    dest_ptr1 += plane_stride;
    dest_ptr2 += plane_stride;
  }

  plane_stride = ybf->uv_stride;
  plane_height = 8;
  plane_width = ybf->uv_width;
  Border /= 2;

  src_ptr1 = u_ptr;
  src_ptr2 = src_ptr1 + plane_width - 1;
  dest_ptr1 = src_ptr1 - Border;
  dest_ptr2 = src_ptr2 + 1;
  for (i = 0; i < plane_height; ++i) {
    zd_memset(dest_ptr1, src_ptr1[0], Border);
    zd_memset(dest_ptr2, src_ptr2[0], Border);
    src_ptr1 += plane_stride;
    src_ptr2 += plane_stride;
    dest_ptr1 += plane_stride;
    dest_ptr2 += plane_stride;
  }

  src_ptr1 = v_ptr;
  src_ptr2 = src_ptr1 + plane_width - 1;
  dest_ptr1 = src_ptr1 - Border;
  dest_ptr2 = src_ptr2 + 1;
  for (i = 0; i < plane_height; ++i) {
    zd_memset(dest_ptr1, src_ptr1[0], Border);
    zd_memset(dest_ptr2, src_ptr2[0], Border);
    src_ptr1 += plane_stride;
    src_ptr2 += plane_stride;
    dest_ptr1 += plane_stride;
    dest_ptr2 += plane_stride;
  }
}

void yv12_extend_frame_top(YV12 *ybf) {
  int i;
  unsigned char *src_ptr1, *dest_ptr1;
  unsigned int Border;
  int plane_stride;

  Border = (unsigned int)ybf->border;
  plane_stride = ybf->y_stride;
  src_ptr1 = ybf->y_buffer - (int)Border;
  dest_ptr1 = src_ptr1 - ((int)Border * plane_stride);

  for (i = 0; i < (int)Border; ++i) {
    zd_memcpy(dest_ptr1, src_ptr1, (size_t)plane_stride);
    dest_ptr1 += plane_stride;
  }

  plane_stride = ybf->uv_stride;
  Border /= 2;
  src_ptr1 = ybf->u_buffer - (int)Border;
  dest_ptr1 = src_ptr1 - ((int)Border * plane_stride);

  for (i = 0; i < (int)Border; ++i) {
    zd_memcpy(dest_ptr1, src_ptr1, (size_t)plane_stride);
    dest_ptr1 += plane_stride;
  }

  src_ptr1 = ybf->v_buffer - (int)Border;
  dest_ptr1 = src_ptr1 - ((int)Border * plane_stride);

  for (i = 0; i < (int)Border; ++i) {
    zd_memcpy(dest_ptr1, src_ptr1, (size_t)plane_stride);
    dest_ptr1 += plane_stride;
  }
}

void yv12_extend_frame_bottom(YV12 *ybf) {
  int i;
  unsigned char *src_ptr1, *src_ptr2;
  unsigned char *dest_ptr2;
  unsigned int Border;
  int plane_stride;
  int plane_height;

  Border = (unsigned int)ybf->border;
  plane_stride = ybf->y_stride;
  plane_height = ybf->y_height;

  src_ptr1 = ybf->y_buffer - (int)Border;
  src_ptr2 = src_ptr1 + (plane_height * plane_stride) - plane_stride;
  dest_ptr2 = src_ptr2 + plane_stride;

  for (i = 0; i < (int)Border; ++i) {
    zd_memcpy(dest_ptr2, src_ptr2, (size_t)plane_stride);
    dest_ptr2 += plane_stride;
  }

  plane_stride = ybf->uv_stride;
  plane_height = ybf->uv_height;
  Border /= 2;

  src_ptr1 = ybf->u_buffer - (int)Border;
  src_ptr2 = src_ptr1 + (plane_height * plane_stride) - plane_stride;
  dest_ptr2 = src_ptr2 + plane_stride;

  for (i = 0; i < (int)Border; ++i) {
    zd_memcpy(dest_ptr2, src_ptr2, (size_t)plane_stride);
    dest_ptr2 += plane_stride;
  }

  src_ptr1 = ybf->v_buffer - (int)Border;
  src_ptr2 = src_ptr1 + (plane_height * plane_stride) - plane_stride;
  dest_ptr2 = src_ptr2 + plane_stride;

  for (i = 0; i < (int)Border; ++i) {
    zd_memcpy(dest_ptr2, src_ptr2, (size_t)plane_stride);
    dest_ptr2 += plane_stride;
  }
}

/* ---------------- block pointers (mbpitch.c) ---------------- */

void vp8_setup_block_dptrs(MACROBLOCKD *x) {
  int r, c;

  for (r = 0; r < 4; ++r) {
    for (c = 0; c < 4; ++c) {
      x->block[r * 4 + c].predictor = x->predictor + r * 4 * 16 + c * 4;
    }
  }

  for (r = 0; r < 2; ++r) {
    for (c = 0; c < 2; ++c) {
      x->block[16 + r * 2 + c].predictor =
          x->predictor + 256 + r * 4 * 8 + c * 4;
    }
  }

  for (r = 0; r < 2; ++r) {
    for (c = 0; c < 2; ++c) {
      x->block[20 + r * 2 + c].predictor =
          x->predictor + 320 + r * 4 * 8 + c * 4;
    }
  }

  for (r = 0; r < 25; ++r) {
    x->block[r].qcoeff = x->qcoeff + r * 16;
    x->block[r].dqcoeff = x->dqcoeff + r * 16;
    x->block[r].eob = x->eobs + r;
  }
}

void vp8_build_block_doffsets(MACROBLOCKD *x) {
  int block;

  for (block = 0; block < 16; ++block) {
    x->block[block].offset =
        (block >> 2) * 4 * x->dst.y_stride + (block & 3) * 4;
  }

  for (block = 16; block < 20; ++block) {
    x->block[block + 4].offset = x->block[block].offset =
        ((block - 16) >> 1) * 4 * x->dst.uv_stride + (block & 1) * 4;
  }
}
