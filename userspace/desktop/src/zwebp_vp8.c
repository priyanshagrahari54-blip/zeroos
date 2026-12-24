/* zwebp_vp8.c — VP8 lossy keyframe decoder (WebP "VP8 " chunk).
 *
 * Freestanding C11, static pools, no libc.  Clean-room implementation of the
 * VP8 bitstream (RFC 6386): boolean arithmetic decoder, frame/picture header,
 * segmentation, quantizer, token probabilities, intra prediction, residual
 * decoding (zigzag + dequant + IDCT/WHT), in-loop filtering and YUV420->RGB
 * with bilinear ("fancy") chroma upsampling.  Structures and arithmetic follow
 * Google's libwebp decode paths (BSD licensed, used as the reference for
 * bit-exactness).
 *
 * Only keyframes (all WebP images are single keyframes) are decoded.
 */
#include "zeroos/desktop/zwebp.h"
#include "zwebp_vp8_tables.h"
#include <stddef.h>

#define V8_MAX_DIM 4096
#define V8_PIX_CAP (1920 * 1088) /* keep in sync with zwebp.c - full HD */

/* ---- small helpers ---------------------------------------------------- */

static void v8_memset(void *d, int v, size_t n) {
    uint8_t *p = (uint8_t *)d;
    while (n--)
        *p++ = (uint8_t)v;
}
static void v8_memcpy(void *d, const void *s, size_t n) {
    uint8_t *dp = (uint8_t *)d;
    const uint8_t *sp = (const uint8_t *)s;
    while (n--)
        *dp++ = *sp++;
}

/* ---- VP8 boolean arithmetic decoder (RFC 6386 section 7) -------------- */

struct v8_br {
    uint32_t value; /* active window at top of value */
    uint32_t range; /* current range minus 1, in [127,254] */
    int bits;       /* valid lookahead bits minus 8 */
    const uint8_t *buf;
    const uint8_t *buf_end;
    const uint8_t *buf_max;
    int eof;
};

static int v8_log2floor(uint32_t v) {
    int r = 0;
    while (v >>= 1)
        r++;
    return r;
}

static void v8_load_final(struct v8_br *br) {
    if (br->buf < br->buf_end) {
        br->bits += 8;
        br->value = (uint32_t)(*br->buf++) | (br->value << 8);
    } else if (!br->eof) {
        br->value <<= 8;
        br->bits += 8;
        br->eof = 1;
    } else {
        br->bits = 0;
    }
}

static void v8_load_new(struct v8_br *br) {
    if (br->buf < br->buf_max) {
        uint32_t bits = ((uint32_t)br->buf[0] << 16) | ((uint32_t)br->buf[1] << 8) |
                        (uint32_t)br->buf[2];
        br->buf += 3;
        br->value = bits | (br->value << 24);
        br->bits += 24;
    } else {
        v8_load_final(br);
    }
}

static int v8_init_br(struct v8_br *br, const uint8_t *start, uint32_t size) {
    br->range = 254; /* 255 - 1 */
    br->value = 0;
    br->bits = -8; /* load the very first 8 bits */
    br->eof = 0;
    br->buf = start;
    br->buf_end = start + size;
    br->buf_max = (size >= 4) ? start + size - 3 : start;
    v8_load_new(br);
    /* RFC 6386 7.2: initial 8-bit value must be <= range */
    return (int)((br->value >> br->bits) <= br->range);
}

static int v8_get_bit(struct v8_br *br, int prob) {
    uint32_t range = br->range;
    if (br->bits < 0)
        v8_load_new(br);
    {
        const int pos = br->bits;
        const uint32_t split = (range * (uint32_t)prob) >> 8;
        const uint32_t value = br->value >> pos;
        const int bit = (value > split);
        if (bit) {
            range -= split;
            br->value -= (split + 1) << pos;
        } else {
            range = split + 1;
        }
        {
            const int shift = 7 ^ v8_log2floor(range);
            range <<= shift;
            br->bits -= shift;
        }
        br->range = range - 1;
        return bit;
    }
}

/* prob = 0x80 specialised signed magnitude decode */
static int v8_get_signed(struct v8_br *br, int v) {
    if (br->bits < 0)
        v8_load_new(br);
    {
        const int pos = br->bits;
        const uint32_t split = br->range >> 1;
        const uint32_t value = br->value >> pos;
        const int32_t mask = (int32_t)(split - value) >> 31; /* -1 or 0 */
        br->bits -= 1;
        br->range += (uint32_t)mask;
        br->range |= 1;
        br->value -= (uint32_t)((split + 1) & (uint32_t)mask) << pos;
        return (v ^ mask) - mask;
    }
}

static uint32_t v8_get_value(struct v8_br *br, int n) {
    uint32_t v = 0;
    while (n-- > 0)
        v |= (uint32_t)v8_get_bit(br, 0x80) << n;
    return v;
}

static int v8_get_signed_value(struct v8_br *br, int n) {
    const int v = (int)v8_get_value(br, n);
    return v8_get_bit(br, 0x80) ? -v : v;
}

/* ---- decoder state ---------------------------------------------------- */

#define V8_NUM_MB_SEGMENTS 4
#define V8_NUM_TYPES 4
#define V8_NUM_BANDS 8
#define V8_NUM_CTX 3
#define V8_NUM_PROBAS 11
#define V8_MB_W_MAX ((V8_MAX_DIM + 15) / 16) /* 256 */

enum {
    V8_B_DC_PRED = 0,
    V8_B_TM_PRED = 1,
    V8_B_VE_PRED = 2,
    V8_B_HE_PRED = 3,
    V8_B_RD_PRED = 4,
    V8_B_VR_PRED = 5,
    V8_B_LD_PRED = 6,
    V8_B_VL_PRED = 7,
    V8_B_HD_PRED = 8,
    V8_B_HU_PRED = 9,
    V8_DC_PRED = 0,
    V8_V_PRED = 2,
    V8_H_PRED = 3,
    V8_TM_PRED = 1,
    V8_B_DC_PRED_NOTOP = 4,
    V8_B_DC_PRED_NOLEFT = 5,
    V8_B_DC_PRED_NOTOPLEFT = 6
};

struct v8_mbdata {
    uint8_t segment;
    uint8_t skip;
    uint8_t is_i4x4;
    uint8_t imodes[16];
    uint8_t uvmode;
    uint32_t non_zero_y;
    uint32_t non_zero_uv;
};

struct v8_mbinfo {
    uint32_t nz;
    int nz_dc;
};

struct v8_finfo {
    int f_ilevel;
    int f_limit;
    int hev_thresh;
    int f_inner;
};

/* 1920x1088 + padding: (mb_w*16+4) x (mb_h*16+1) <= 1924*1089 */
static uint8_t v8_yplane[2100000];
static uint8_t v8_uplane[530000];  /* (mb_w*8+4)  x (mb_h*8+1)  */
static uint8_t v8_vplane[530000];
static int16_t v8_coeffs[384]; /* shared residual buffer for current MB */

static struct {
    struct v8_br br;       /* partition 0 */
    struct v8_br parts[8]; /* token partitions */
    int num_parts_minus_one;
    int width, height, mb_w, mb_h;
    /* segment header */
    int use_segment, update_map, absolute_delta;
    int quantizer[V8_NUM_MB_SEGMENTS];
    int filter_strength[V8_NUM_MB_SEGMENTS];
    uint8_t seg_probs[3];
    /* filter header */
    int simple, level, sharpness, use_lf_delta;
    int ref_lf_delta[4], mode_lf_delta[4];
    int filter_type; /* 0 none, 1 simple, 2 complex */
    /* token probabilities: [type][band][ctx][proba] */
    uint8_t bands[V8_NUM_TYPES][V8_NUM_BANDS][V8_NUM_CTX][V8_NUM_PROBAS];
    /* dequant matrices per segment */
    int y1_mat[V8_NUM_MB_SEGMENTS][2];
    int y2_mat[V8_NUM_MB_SEGMENTS][2];
    int uv_mat[V8_NUM_MB_SEGMENTS][2];
    int use_skip_proba, skip_p;
    /* intra mode context */
    uint8_t intra_t[4 * V8_MB_W_MAX];
    uint8_t intra_l[4];
    /* per-column nz context: [0]=left, [1+x]=top of column x */
    struct v8_mbinfo mbinfo[V8_MB_W_MAX + 1];
    /* current row data */
    struct v8_mbdata mbdata[V8_MB_W_MAX];
    /* filter info is per macroblock: decoded row-by-row but applied later,
     * so every MB needs its own entry (w*h <= 1M px => <= 5000 MBs) */
    struct v8_finfo finfo[8192];
    int finfo_stride;
    struct v8_finfo fstrengths[V8_NUM_MB_SEGMENTS][2];
    /* planes */
    uint8_t *yp, *up, *vp;
    int y_stride, uv_stride;
} v8d;

/* ---- quant tables (VP8 spec paragraph 14.1) ---------------------------- */

static const uint16_t v8_dc_table[128] = {
    4,   5,   6,   7,   8,   9,   10,  10,  11,  12,  13,  14,  15,  16,  17,
    17,  18,  19,  20,  20,  21,  21,  22,  22,  23,  23,  24,  25,  25,  26,
    27,  28,  29,  30,  31,  32,  33,  34,  35,  36,  37,  37,  38,  39,  40,
    41,  42,  43,  44,  45,  46,  46,  47,  48,  49,  50,  51,  52,  53,  54,
    55,  56,  57,  58,  59,  60,  61,  62,  63,  64,  65,  66,  67,  68,  69,
    70,  71,  72,  73,  74,  75,  76,  76,  77,  78,  79,  80,  81,  82,  83,
    84,  85,  86,  87,  88,  89,  91,  93,  95,  96,  98,  100, 101, 102, 104,
    106, 108, 110, 112, 114, 116, 118, 122, 124, 126, 128, 130, 132, 134, 136,
    138, 140, 143, 145, 148, 151, 154, 157};

static const uint16_t v8_ac_table[128] = {
    4,   5,   6,   7,   8,   9,   10,  11,  12,  13,  14,  15,  16,  17,  18,
    19,  20,  21,  22,  23,  24,  25,  26,  27,  28,  29,  30,  31,  32,  33,
    34,  35,  36,  37,  38,  39,  40,  41,  42,  43,  44,  45,  46,  47,  48,
    49,  50,  51,  52,  53,  54,  55,  56,  57,  58,  60,  62,  64,  66,  68,
    70,  72,  74,  76,  78,  80,  82,  84,  86,  88,  90,  92,  94,  96,  98,
    100, 102, 104, 106, 108, 110, 112, 114, 116, 119, 122, 125, 128, 131, 134,
    137, 140, 143, 146, 149, 152, 155, 158, 161, 164, 167, 170, 173, 177, 181,
    185, 189, 193, 197, 201, 205, 209, 213, 217, 221, 225, 229, 234, 239, 245,
    249, 254, 259, 264, 269, 274, 279, 284};

static const uint8_t v8_bands_map[17] = {0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6,
                                         6, 6, 6, 6, 7, 0};

static const uint8_t v8_zigzag[16] = {0, 1, 4, 8, 5, 2,  3,  6,
                                      9, 12, 13, 10, 7, 11, 14, 15};

static const uint8_t v8_cat3[4] = {173, 148, 140, 0};
static const uint8_t v8_cat4[5] = {176, 155, 140, 135, 0};
static const uint8_t v8_cat5[6] = {180, 157, 141, 134, 130, 0};
static const uint8_t v8_cat6[12] = {254, 254, 243, 230, 196, 177,
                                     153, 140, 133, 130, 129, 0};

/* ---- IDCT / WHT (VP8 spec 14.3 / 14.4) --------------------------------- */

#define V8_CLIP8(v) ((v) < 0 ? 0 : (v) > 255 ? 255 : (v))
#define V8_MUL1(a) ((int)(((int32_t)((uint32_t)(a) * 20091) >> 16) + (a)))
#define V8_MUL2(a) ((int)((int32_t)((uint32_t)(a) * 35468) >> 16))

static void v8_transform_one(const int16_t *in, uint8_t *dst, int stride) {
    int C[16];
    int i;
    int *tmp = C;
    for (i = 0; i < 4; ++i) { /* vertical pass (columns) */
        const int a = in[0] + in[8];
        const int b = in[0] - in[8];
        const int c = V8_MUL2(in[4]) - V8_MUL1(in[12]);
        const int d = V8_MUL1(in[4]) + V8_MUL2(in[12]);
        tmp[0] = a + d;
        tmp[1] = b + c;
        tmp[2] = b - c;
        tmp[3] = a - d;
        tmp += 4;
        in++;
    }
    tmp = C;
    for (i = 0; i < 4; ++i) { /* horizontal pass (rows) */
        const int dc = tmp[0] + 4;
        const int a = dc + tmp[8];
        const int b = dc - tmp[8];
        const int c = V8_MUL2(tmp[4]) - V8_MUL1(tmp[12]);
        const int d = V8_MUL1(tmp[4]) + V8_MUL2(tmp[12]);
        dst[0] = (uint8_t)V8_CLIP8(dst[0] + ((a + d) >> 3));
        dst[1] = (uint8_t)V8_CLIP8(dst[1] + ((b + c) >> 3));
        dst[2] = (uint8_t)V8_CLIP8(dst[2] + ((b - c) >> 3));
        dst[3] = (uint8_t)V8_CLIP8(dst[3] + ((a - d) >> 3));
        tmp++;
        dst += stride;
    }
}

/* simplified transform when only in[0], in[1], in[4] are non-zero */
static void v8_transform_ac3(const int16_t *in, uint8_t *dst, int stride) {
    const int a = in[0] + 4;
    const int c4 = V8_MUL2(in[4]);
    const int d4 = V8_MUL1(in[4]);
    const int c1 = V8_MUL2(in[1]);
    const int d1 = V8_MUL1(in[1]);
#define V8_ST(y, dc, d, c)                                                 \
    do {                                                                   \
        const int DC = (dc);                                               \
        dst[(y) * stride + 0] =                                            \
            (uint8_t)V8_CLIP8(dst[(y) * stride + 0] + ((DC + (d)) >> 3));   \
        dst[(y) * stride + 1] =                                            \
            (uint8_t)V8_CLIP8(dst[(y) * stride + 1] + ((DC + (c)) >> 3));   \
        dst[(y) * stride + 2] =                                            \
            (uint8_t)V8_CLIP8(dst[(y) * stride + 2] + ((DC - (c)) >> 3));   \
        dst[(y) * stride + 3] =                                            \
            (uint8_t)V8_CLIP8(dst[(y) * stride + 3] + ((DC - (d)) >> 3));   \
    } while (0)
    V8_ST(0, a + d4, d1, c1);
    V8_ST(1, a + c4, d1, c1);
    V8_ST(2, a - c4, d1, c1);
    V8_ST(3, a - d4, d1, c1);
#undef V8_ST
}

static void v8_transform_dc(const int16_t *in, uint8_t *dst, int stride) {
    const int dc = in[0] + 4;
    int i, j;
    for (j = 0; j < 4; ++j) {
        for (i = 0; i < 4; ++i)
            dst[i] = (uint8_t)V8_CLIP8(dst[i] + (dc >> 3));
        dst += stride;
    }
}

static void v8_transform_wht(const int16_t *in, int16_t *out) {
    int tmp[16];
    int i;
    for (i = 0; i < 4; ++i) {
        const int a0 = in[0 + i] + in[12 + i];
        const int a1 = in[4 + i] + in[8 + i];
        const int a2 = in[4 + i] - in[8 + i];
        const int a3 = in[0 + i] - in[12 + i];
        tmp[0 + i] = a0 + a1;
        tmp[8 + i] = a0 - a1;
        tmp[4 + i] = a3 + a2;
        tmp[12 + i] = a3 - a2;
    }
    for (i = 0; i < 4; ++i) {
        const int dc = tmp[0 + i * 4] + 3;
        const int a0 = dc + tmp[3 + i * 4];
        const int a1 = tmp[1 + i * 4] + tmp[2 + i * 4];
        const int a2 = tmp[1 + i * 4] - tmp[2 + i * 4];
        const int a3 = dc - tmp[3 + i * 4];
        out[0] = (int16_t)((a0 + a1) >> 3);
        out[16] = (int16_t)((a3 + a2) >> 3);
        out[32] = (int16_t)((a0 - a1) >> 3);
        out[48] = (int16_t)((a3 - a2) >> 3);
        out += 64;
    }
}

/* ---- intra prediction (VP8 spec 12) ------------------------------------ */

#define V8_AVG3(a, b, c) ((uint8_t)(((a) + 2 * (b) + (c) + 2) >> 2))
#define V8_AVG2(a, b) (((a) + (b) + 1) >> 1)

static void v8_true_motion(uint8_t *dst, int size, int stride) {
    const uint8_t *top = dst - stride;
    int y;
    for (y = 0; y < size; ++y) {
        const int left = dst[-1];
        int x;
        for (x = 0; x < size; ++x) {
            int v = top[x] + left - top[-1];
            dst[x] = (uint8_t)V8_CLIP8(v);
        }
        dst += stride;
    }
}

static void v8_pred_16x16(int mode, uint8_t *dst, int stride) {
    switch (mode) {
    case V8_V_PRED: { /* vertical */
        int j;
        for (j = 0; j < 16; ++j)
            v8_memcpy(dst + j * stride, dst - stride, 16);
        break;
    }
    case V8_H_PRED: { /* horizontal */
        int j;
        for (j = 0; j < 16; ++j) {
            v8_memset(dst, dst[-1], 16);
            dst += stride;
        }
        break;
    }
    case V8_TM_PRED:
        v8_true_motion(dst, 16, stride);
        break;
    case V8_B_DC_PRED: { /* DC */
        int dc = 16;
        int j, k;
        for (j = 0; j < 16; ++j)
            dc += dst[-1 + j * stride] + dst[j - stride];
        for (k = 0; k < 16; ++k)
            v8_memset(dst + k * stride, dc >> 5, 16);
        break;
    }
    case V8_B_DC_PRED_NOTOP: {
        int dc = 8;
        int j, k;
        for (j = 0; j < 16; ++j)
            dc += dst[-1 + j * stride];
        for (k = 0; k < 16; ++k)
            v8_memset(dst + k * stride, dc >> 4, 16);
        break;
    }
    case V8_B_DC_PRED_NOLEFT: {
        int dc = 8;
        int i, k;
        for (i = 0; i < 16; ++i)
            dc += dst[i - stride];
        for (k = 0; k < 16; ++k)
            v8_memset(dst + k * stride, dc >> 4, 16);
        break;
    }
    default: { /* V8_B_DC_PRED_NOTOPLEFT */
        int k;
        for (k = 0; k < 16; ++k)
            v8_memset(dst + k * stride, 0x80, 16);
        break;
    }
    }
}

static void v8_pred_8x8(int mode, uint8_t *dst, int stride) {
    switch (mode) {
    case V8_V_PRED: {
        int j;
        for (j = 0; j < 8; ++j)
            v8_memcpy(dst + j * stride, dst - stride, 8);
        break;
    }
    case V8_H_PRED: {
        int j;
        for (j = 0; j < 8; ++j) {
            v8_memset(dst, dst[-1], 8);
            dst += stride;
        }
        break;
    }
    case V8_TM_PRED:
        v8_true_motion(dst, 8, stride);
        break;
    case V8_B_DC_PRED: {
        int dc0 = 8;
        int i, j;
        for (i = 0; i < 8; ++i)
            dc0 += dst[i - stride] + dst[-1 + i * stride];
        for (j = 0; j < 8; ++j)
            v8_memset(dst + j * stride, dc0 >> 4, 8);
        break;
    }
    case V8_B_DC_PRED_NOTOP: {
        int dc0 = 4;
        int i, j;
        for (i = 0; i < 8; ++i)
            dc0 += dst[-1 + i * stride];
        for (j = 0; j < 8; ++j)
            v8_memset(dst + j * stride, dc0 >> 3, 8);
        break;
    }
    case V8_B_DC_PRED_NOLEFT: {
        int dc0 = 4;
        int i, j;
        for (i = 0; i < 8; ++i)
            dc0 += dst[i - stride];
        for (j = 0; j < 8; ++j)
            v8_memset(dst + j * stride, dc0 >> 3, 8);
        break;
    }
    default: {
        int j;
        for (j = 0; j < 8; ++j)
            v8_memset(dst + j * stride, 0x80, 8);
        break;
    }
    }
}

/* 4x4 prediction; dst points at the block top-left, stride = plane stride */
static void v8_pred_4x4(int mode, uint8_t *dst, int stride) {
    int x, y;
#define DST(x, y) dst[(x) + (y) * stride]
    switch (mode) {
    case V8_B_VE_PRED: {
        const uint8_t *top = dst - stride;
        const uint8_t vals[4] = {
            V8_AVG3(top[-1], top[0], top[1]), V8_AVG3(top[0], top[1], top[2]),
            V8_AVG3(top[1], top[2], top[3]), V8_AVG3(top[2], top[3], top[4])};
        for (y = 0; y < 4; ++y)
            for (x = 0; x < 4; ++x)
                DST(x, y) = vals[x];
        break;
    }
    case V8_B_HE_PRED: {
        const int A = dst[-1 - stride];
        const int B = dst[-1];
        const int C = dst[-1 + stride];
        const int D = dst[-1 + 2 * stride];
        const int E = dst[-1 + 3 * stride];
        const uint8_t r0 = V8_AVG3(A, B, C), r1 = V8_AVG3(B, C, D),
                      r2 = V8_AVG3(C, D, E), r3 = V8_AVG3(D, E, E);
        for (x = 0; x < 4; ++x) {
            DST(x, 0) = r0;
            DST(x, 1) = r1;
            DST(x, 2) = r2;
            DST(x, 3) = r3;
        }
        break;
    }
    case V8_B_DC_PRED: {
        int dc = 4;
        for (x = 0; x < 4; ++x)
            dc += dst[x - stride] + dst[-1 + x * stride];
        dc >>= 3;
        for (y = 0; y < 4; ++y)
            for (x = 0; x < 4; ++x)
                DST(x, y) = (uint8_t)dc;
        break;
    }
    case V8_B_TM_PRED:
        v8_true_motion(dst, 4, stride);
        break;
    case V8_B_RD_PRED: {
        const int I = dst[-1 + 0 * stride];
        const int J = dst[-1 + 1 * stride];
        const int K = dst[-1 + 2 * stride];
        const int L = dst[-1 + 3 * stride];
        const int X = dst[-1 - stride];
        const int A = dst[0 - stride];
        const int B = dst[1 - stride];
        const int C = dst[2 - stride];
        const int D = dst[3 - stride];
        DST(0, 3) = V8_AVG3(J, K, L);
        DST(1, 3) = DST(0, 2) = V8_AVG3(I, J, K);
        DST(2, 3) = DST(1, 2) = DST(0, 1) = V8_AVG3(X, I, J);
        DST(3, 3) = DST(2, 2) = DST(1, 1) = DST(0, 0) = V8_AVG3(A, X, I);
        DST(3, 2) = DST(2, 1) = DST(1, 0) = V8_AVG3(B, A, X);
        DST(3, 1) = DST(2, 0) = V8_AVG3(C, B, A);
        DST(3, 0) = V8_AVG3(D, C, B);
        break;
    }
    case V8_B_LD_PRED: {
        const int A = dst[0 - stride];
        const int B = dst[1 - stride];
        const int C = dst[2 - stride];
        const int D = dst[3 - stride];
        const int E = dst[4 - stride];
        const int F = dst[5 - stride];
        const int G = dst[6 - stride];
        const int H = dst[7 - stride];
        DST(0, 0) = V8_AVG3(A, B, C);
        DST(1, 0) = DST(0, 1) = V8_AVG3(B, C, D);
        DST(2, 0) = DST(1, 1) = DST(0, 2) = V8_AVG3(C, D, E);
        DST(3, 0) = DST(2, 1) = DST(1, 2) = DST(0, 3) = V8_AVG3(D, E, F);
        DST(3, 1) = DST(2, 2) = DST(1, 3) = V8_AVG3(E, F, G);
        DST(3, 2) = DST(2, 3) = V8_AVG3(F, G, H);
        DST(3, 3) = V8_AVG3(G, H, H);
        break;
    }
    case V8_B_VR_PRED: {
        const int I = dst[-1 + 0 * stride];
        const int J = dst[-1 + 1 * stride];
        const int K = dst[-1 + 2 * stride];
        const int X = dst[-1 - stride];
        const int A = dst[0 - stride];
        const int B = dst[1 - stride];
        const int C = dst[2 - stride];
        const int D = dst[3 - stride];
        DST(0, 0) = DST(1, 2) = V8_AVG2(X, A);
        DST(1, 0) = DST(2, 2) = V8_AVG2(A, B);
        DST(2, 0) = DST(3, 2) = V8_AVG2(B, C);
        DST(3, 0) = V8_AVG2(C, D);
        DST(0, 3) = V8_AVG3(K, J, I);
        DST(0, 2) = V8_AVG3(J, I, X);
        DST(0, 1) = DST(1, 3) = V8_AVG3(I, X, A);
        DST(1, 1) = DST(2, 3) = V8_AVG3(X, A, B);
        DST(2, 1) = DST(3, 3) = V8_AVG3(A, B, C);
        DST(3, 1) = V8_AVG3(B, C, D);
        break;
    }
    case V8_B_VL_PRED: {
        const int A = dst[0 - stride];
        const int B = dst[1 - stride];
        const int C = dst[2 - stride];
        const int D = dst[3 - stride];
        const int E = dst[4 - stride];
        const int F = dst[5 - stride];
        const int G = dst[6 - stride];
        const int H = dst[7 - stride];
        DST(0, 0) = V8_AVG2(A, B);
        DST(1, 0) = DST(0, 2) = V8_AVG2(B, C);
        DST(2, 0) = DST(1, 2) = V8_AVG2(C, D);
        DST(3, 0) = DST(2, 2) = V8_AVG2(D, E);
        DST(0, 1) = V8_AVG3(A, B, C);
        DST(1, 1) = DST(0, 3) = V8_AVG3(B, C, D);
        DST(2, 1) = DST(1, 3) = V8_AVG3(C, D, E);
        DST(3, 1) = DST(2, 3) = V8_AVG3(D, E, F);
        DST(3, 2) = V8_AVG3(E, F, G);
        DST(3, 3) = V8_AVG3(F, G, H);
        break;
    }
    case V8_B_HU_PRED: {
        const int I = dst[-1 + 0 * stride];
        const int J = dst[-1 + 1 * stride];
        const int K = dst[-1 + 2 * stride];
        const int L = dst[-1 + 3 * stride];
        DST(0, 0) = V8_AVG2(I, J);
        DST(2, 0) = DST(0, 1) = V8_AVG2(J, K);
        DST(2, 1) = DST(0, 2) = V8_AVG2(K, L);
        DST(1, 0) = V8_AVG3(I, J, K);
        DST(3, 0) = DST(1, 1) = V8_AVG3(J, K, L);
        DST(3, 1) = DST(1, 2) = V8_AVG3(K, L, L);
        DST(3, 2) = DST(2, 2) = DST(0, 3) = DST(1, 3) = DST(2, 3) =
            DST(3, 3) = (uint8_t)L;
        break;
    }
    default: { /* V8_B_HD_PRED */
        const int I = dst[-1 + 0 * stride];
        const int J = dst[-1 + 1 * stride];
        const int K = dst[-1 + 2 * stride];
        const int L = dst[-1 + 3 * stride];
        const int X = dst[-1 - stride];
        const int A = dst[0 - stride];
        const int B = dst[1 - stride];
        const int C = dst[2 - stride];
        DST(0, 0) = DST(2, 1) = V8_AVG2(I, X);
        DST(0, 1) = DST(2, 2) = V8_AVG2(J, I);
        DST(0, 2) = DST(2, 3) = V8_AVG2(K, J);
        DST(0, 3) = V8_AVG2(L, K);
        DST(3, 0) = V8_AVG3(A, B, C);
        DST(2, 0) = V8_AVG3(X, A, B);
        DST(1, 0) = DST(3, 1) = V8_AVG3(I, X, A);
        DST(1, 1) = DST(3, 2) = V8_AVG3(J, I, X);
        DST(1, 2) = DST(3, 3) = V8_AVG3(K, J, I);
        DST(1, 3) = V8_AVG3(L, K, J);
        break;
    }
    }
#undef DST
}

static int v8_check_mode(int mb_x, int mb_y, int mode) {
    if (mode == V8_B_DC_PRED) {
        if (mb_x == 0)
            return (mb_y == 0) ? V8_B_DC_PRED_NOTOPLEFT : V8_B_DC_PRED_NOLEFT;
        return (mb_y == 0) ? V8_B_DC_PRED_NOTOP : V8_B_DC_PRED;
    }
    return mode;
}

/* ---- loop filter (VP8 spec 15) ----------------------------------------- */

static int v8_abs0(int v) { return v < 0 ? -v : v; }
static int v8_sclip1(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }
static int v8_sclip2(int v) { return v < -16 ? -16 : v > 15 ? 15 : v; }

static void v8_filter2(uint8_t *p, int step) {
    const int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
    const int a = 3 * (q0 - p0) + v8_sclip1(p1 - q1);
    const int a1 = v8_sclip2((a + 4) >> 3);
    const int a2 = v8_sclip2((a + 3) >> 3);
    p[-step] = (uint8_t)V8_CLIP8(p0 + a2);
    p[0] = (uint8_t)V8_CLIP8(q0 - a1);
}

static void v8_filter4(uint8_t *p, int step) {
    const int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
    const int a = 3 * (q0 - p0);
    const int a1 = v8_sclip2((a + 4) >> 3);
    const int a2 = v8_sclip2((a + 3) >> 3);
    const int a3 = (a1 + 1) >> 1;
    p[-2 * step] = (uint8_t)V8_CLIP8(p1 + a3);
    p[-step] = (uint8_t)V8_CLIP8(p0 + a2);
    p[0] = (uint8_t)V8_CLIP8(q0 - a1);
    p[step] = (uint8_t)V8_CLIP8(q1 - a3);
}

static void v8_filter6(uint8_t *p, int step) {
    const int p2 = p[-3 * step], p1 = p[-2 * step], p0 = p[-step];
    const int q0 = p[0], q1 = p[step], q2 = p[2 * step];
    const int a = v8_sclip1(3 * (q0 - p0) + v8_sclip1(p1 - q1));
    const int a1 = (27 * a + 63) >> 7;
    const int a2 = (18 * a + 63) >> 7;
    const int a3 = (9 * a + 63) >> 7;
    p[-3 * step] = (uint8_t)V8_CLIP8(p2 + a3);
    p[-2 * step] = (uint8_t)V8_CLIP8(p1 + a2);
    p[-step] = (uint8_t)V8_CLIP8(p0 + a1);
    p[0] = (uint8_t)V8_CLIP8(q0 - a1);
    p[step] = (uint8_t)V8_CLIP8(q1 - a2);
    p[2 * step] = (uint8_t)V8_CLIP8(q2 - a3);
}

static int v8_hev(const uint8_t *p, int step, int thresh) {
    const int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
    return (v8_abs0(p1 - p0) > thresh) || (v8_abs0(q1 - q0) > thresh);
}

static int v8_needs_filter(const uint8_t *p, int step, int t) {
    const int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
    return ((4 * v8_abs0(p0 - q0) + v8_abs0(p1 - q1)) <= t);
}

static int v8_needs_filter2(const uint8_t *p, int step, int t, int it) {
    const int p3 = p[-4 * step], p2 = p[-3 * step], p1 = p[-2 * step];
    const int p0 = p[-step], q0 = p[0];
    const int q1 = p[step], q2 = p[2 * step], q3 = p[3 * step];
    if ((4 * v8_abs0(p0 - q0) + v8_abs0(p1 - q1)) > t)
        return 0;
    return v8_abs0(p3 - p2) <= it && v8_abs0(p2 - p1) <= it &&
           v8_abs0(p1 - p0) <= it && v8_abs0(q3 - q2) <= it &&
           v8_abs0(q2 - q1) <= it && v8_abs0(q1 - q0) <= it;
}

/* p points at the boundary; hstride = across-edge step, vstride = along-edge */
static void v8_filter_loop26(uint8_t *p, int hstride, int vstride, int size,
                             int thresh, int ithresh, int hev_thresh) {
    const int thresh2 = 2 * thresh + 1;
    while (size-- > 0) {
        if (v8_needs_filter2(p, hstride, thresh2, ithresh)) {
            if (v8_hev(p, hstride, hev_thresh))
                v8_filter2(p, hstride);
            else
                v8_filter6(p, hstride);
        }
        p += vstride;
    }
}

static void v8_filter_loop24(uint8_t *p, int hstride, int vstride, int size,
                             int thresh, int ithresh, int hev_thresh) {
    const int thresh2 = 2 * thresh + 1;
    while (size-- > 0) {
        if (v8_needs_filter2(p, hstride, thresh2, ithresh)) {
            if (v8_hev(p, hstride, hev_thresh))
                v8_filter2(p, hstride);
            else
                v8_filter4(p, hstride);
        }
        p += vstride;
    }
}

static void v8_simple_vfilter16(uint8_t *p, int stride, int thresh) {
    const int thresh2 = 2 * thresh + 1;
    int i;
    for (i = 0; i < 16; ++i)
        if (v8_needs_filter(p + i, stride, thresh2))
            v8_filter2(p + i, stride);
}

static void v8_simple_hfilter16(uint8_t *p, int stride, int thresh) {
    const int thresh2 = 2 * thresh + 1;
    int i;
    for (i = 0; i < 16; ++i)
        if (v8_needs_filter(p + i * stride, 1, thresh2))
            v8_filter2(p + i * stride, 1);
}

static void v8_vfilter16(uint8_t *p, int stride, int thresh, int ithresh,
                         int hev_thresh) {
    v8_filter_loop26(p, stride, 1, 16, thresh, ithresh, hev_thresh);
}

static void v8_hfilter16(uint8_t *p, int stride, int thresh, int ithresh,
                         int hev_thresh) {
    v8_filter_loop26(p, 1, stride, 16, thresh, ithresh, hev_thresh);
}

static void v8_vfilter16i(uint8_t *p, int stride, int thresh, int ithresh,
                          int hev_thresh) {
    int k;
    for (k = 3; k > 0; --k) {
        p += 4 * stride;
        v8_filter_loop24(p, stride, 1, 16, thresh, ithresh, hev_thresh);
    }
}

static void v8_hfilter16i(uint8_t *p, int stride, int thresh, int ithresh,
                          int hev_thresh) {
    int k;
    for (k = 3; k > 0; --k) {
        p += 4;
        v8_filter_loop24(p, 1, stride, 16, thresh, ithresh, hev_thresh);
    }
}

static void v8_vfilter8(uint8_t *u, uint8_t *v, int stride, int thresh,
                        int ithresh, int hev_thresh) {
    v8_filter_loop26(u, stride, 1, 8, thresh, ithresh, hev_thresh);
    v8_filter_loop26(v, stride, 1, 8, thresh, ithresh, hev_thresh);
}

static void v8_hfilter8(uint8_t *u, uint8_t *v, int stride, int thresh,
                        int ithresh, int hev_thresh) {
    v8_filter_loop26(u, 1, stride, 8, thresh, ithresh, hev_thresh);
    v8_filter_loop26(v, 1, stride, 8, thresh, ithresh, hev_thresh);
}

static void v8_vfilter8i(uint8_t *u, uint8_t *v, int stride, int thresh,
                         int ithresh, int hev_thresh) {
    v8_filter_loop24(u + 4 * stride, stride, 1, 8, thresh, ithresh, hev_thresh);
    v8_filter_loop24(v + 4 * stride, stride, 1, 8, thresh, ithresh, hev_thresh);
}

static void v8_hfilter8i(uint8_t *u, uint8_t *v, int stride, int thresh,
                         int ithresh, int hev_thresh) {
    v8_filter_loop24(u + 4, 1, stride, 8, thresh, ithresh, hev_thresh);
    v8_filter_loop24(v + 4, 1, stride, 8, thresh, ithresh, hev_thresh);
}

/* ---- residual decoding (VP8 spec 13.2 / 13.3) -------------------------- */

static int v8_get_large_value(struct v8_br *br, const uint8_t *p) {
    int v;
    if (!v8_get_bit(br, p[3])) {
        if (!v8_get_bit(br, p[4]))
            v = 2;
        else
            v = 3 + v8_get_bit(br, p[5]);
    } else {
        if (!v8_get_bit(br, p[6])) {
            if (!v8_get_bit(br, p[7]))
                v = 5 + v8_get_bit(br, 159);
            else
                v = 7 + 2 * v8_get_bit(br, 165) + v8_get_bit(br, 145);
        } else {
            const uint8_t *tab;
            const int bit1 = v8_get_bit(br, p[8]);
            const int bit0 = v8_get_bit(br, p[9 + bit1]);
            const int cat = 2 * bit1 + bit0;
            v = 0;
            for (tab = (cat == 0)   ? v8_cat3
                       : (cat == 1) ? v8_cat4
                       : (cat == 2) ? v8_cat5
                                    : v8_cat6;
                 *tab; ++tab) {
                v += v + v8_get_bit(br, *tab);
            }
            v += 3 + (8 << cat);
        }
    }
    return v;
}

/* Returns the position of the last non-zero coeff plus one. */
static int v8_get_coeffs(struct v8_br *br, int type, int ctx, const int *dq,
                         int n, int16_t *out) {
    const uint8_t *p = v8d.bands[type][v8_bands_map[n]][ctx];
    for (; n < 16; ++n) {
        if (!v8_get_bit(br, p[0]))
            return n;
        while (!v8_get_bit(br, p[1])) {
            ++n;
            if (n == 16)
                return 16;
            p = v8d.bands[type][v8_bands_map[n]][0];
        }
        { /* non zero coeff */
            const uint8_t (*p_ctx)[V8_NUM_PROBAS] =
                &v8d.bands[type][v8_bands_map[n + 1]][0];
            int v;
            if (!v8_get_bit(br, p[2])) {
                v = 1;
                p = p_ctx[1];
            } else {
                v = v8_get_large_value(br, p);
                p = p_ctx[2];
            }
            out[v8_zigzag[n]] = (int16_t)(v8_get_signed(br, v) * dq[n > 0]);
        }
    }
    return 16;
}

static uint32_t v8_nz_code_bits(uint32_t nz_coeffs, int nz, int dc_nz) {
    nz_coeffs <<= 2;
    nz_coeffs |= (uint32_t)((nz > 3) ? 3 : (nz > 1) ? 2 : (dc_nz ? 1 : 0));
    return nz_coeffs;
}

/* Parse all residuals for the current macroblock; returns 1 if all zero. */
static int v8_parse_residuals(struct v8_mbdata *mb, struct v8_mbinfo *mbinfo,
                              struct v8_mbinfo *left_mb,
                              struct v8_br *token_br, int16_t *coeffs) {
    const int *q1 = v8d.y1_mat[mb->segment];
    const int *q2 = v8d.y2_mat[mb->segment];
    const int *quv = v8d.uv_mat[mb->segment];
    int16_t *dst = coeffs;
    uint8_t tnz, lnz;
    uint32_t non_zero_y = 0, non_zero_uv = 0;
    uint32_t out_t_nz, out_l_nz;
    int first, x, y, ch;

    v8_memset(coeffs, 0, 384 * sizeof(int16_t));
    if (!mb->is_i4x4) { /* parse DC */
        int16_t dc[16];
        v8_memset(dc, 0, sizeof(dc));
        const int ctx = mbinfo->nz_dc + left_mb->nz_dc;
        const int nz = v8_get_coeffs(token_br, 1, ctx, q2, 0, dc);
        mbinfo->nz_dc = left_mb->nz_dc = (nz > 0);
        if (nz > 1) {
            v8_transform_wht(dc, dst);
        } else {
            int i;
            const int dc0 = (dc[0] + 3) >> 3;
            for (i = 0; i < 16 * 16; i += 16)
                dst[i] = (int16_t)dc0;
        }
        first = 1;
    } else {
        first = 0;
    }

    tnz = (uint8_t)(mbinfo->nz & 0x0f);
    lnz = (uint8_t)(left_mb->nz & 0x0f);
    for (y = 0; y < 4; ++y) {
        int l = lnz & 1;
        uint32_t nz_coeffs = 0;
        for (x = 0; x < 4; ++x) {
            const int ctx = l + (tnz & 1);
            const int nz = v8_get_coeffs(token_br, mb->is_i4x4 ? 3 : 0, ctx,
                                         q1, first, dst);
            l = (nz > first);
            tnz = (uint8_t)((tnz >> 1) | (l << 7));
            nz_coeffs = v8_nz_code_bits(nz_coeffs, nz, dst[0] != 0);
            dst += 16;
        }
        tnz >>= 4;
        lnz = (uint8_t)((lnz >> 1) | (l << 7));
        non_zero_y = (non_zero_y << 8) | nz_coeffs;
    }
    out_t_nz = tnz;
    out_l_nz = lnz >> 4;

    for (ch = 0; ch < 4; ch += 2) {
        uint32_t nz_coeffs = 0;
        tnz = (uint8_t)(mbinfo->nz >> (4 + ch));
        lnz = (uint8_t)(left_mb->nz >> (4 + ch));
        for (y = 0; y < 2; ++y) {
            int l = lnz & 1;
            for (x = 0; x < 2; ++x) {
                const int ctx = l + (tnz & 1);
                const int nz = v8_get_coeffs(token_br, 2, ctx, quv, 0, dst);
                l = (nz > 0);
                tnz = (uint8_t)((tnz >> 1) | (l << 3));
                nz_coeffs = v8_nz_code_bits(nz_coeffs, nz, dst[0] != 0);
                dst += 16;
            }
            tnz >>= 2;
            lnz = (uint8_t)((lnz >> 1) | (l << 5));
        }
        non_zero_uv |= nz_coeffs << (4 * ch);
        out_t_nz |= ((uint32_t)tnz << 4) << ch;
        out_l_nz |= ((uint32_t)(lnz & 0xf0)) << ch;
    }
    mbinfo->nz = out_t_nz;
    left_mb->nz = out_l_nz;
    mb->non_zero_y = non_zero_y;
    mb->non_zero_uv = non_zero_uv;
    return !(non_zero_y | non_zero_uv);
}

/* ---- reconstruction --------------------------------------------------- */

static void v8_do_transform(uint32_t bits, const int16_t *src, uint8_t *dst,
                            int stride) {
    switch (bits >> 30) {
    case 3:
        v8_transform_one(src, dst, stride);
        break;
    case 2:
        v8_transform_ac3(src, dst, stride);
        break;
    case 1:
        v8_transform_dc(src, dst, stride);
        break;
    default:
        break;
    }
}

static void v8_do_uv_transform(uint32_t bits, const int16_t *src, uint8_t *dst,
                               int stride) {
    if (bits & 0xff) {
        if (bits & 0xaa) { /* any AC coefficient: full transform, 2x2 raster */
            v8_transform_one(src + 0 * 16, dst, stride);
            v8_transform_one(src + 1 * 16, dst + 4, stride);
            v8_transform_one(src + 2 * 16, dst + 4 * stride, stride);
            v8_transform_one(src + 3 * 16, dst + 4 * stride + 4, stride);
        } else {
            if (src[0 * 16])
                v8_transform_dc(src + 0 * 16, dst, stride);
            if (src[1 * 16])
                v8_transform_dc(src + 1 * 16, dst + 4, stride);
            if (src[2 * 16])
                v8_transform_dc(src + 2 * 16, dst + 4 * stride, stride);
            if (src[3 * 16])
                v8_transform_dc(src + 3 * 16, dst + 4 * stride + 4, stride);
        }
    }
}

static void v8_reconstruct_mb(int mb_x, int mb_y, struct v8_mbdata *mb,
                              const int16_t *coeffs) {
    uint8_t *yd = v8d.yp + mb_y * 16 * v8d.y_stride + mb_x * 16;
    uint8_t *ud = v8d.up + mb_y * 8 * v8d.uv_stride + mb_x * 8;
    uint8_t *vd = v8d.vp + mb_y * 8 * v8d.uv_stride + mb_x * 8;
    uint32_t bits = mb->non_zero_y;
    int n;
    if (mb->is_i4x4) {
        uint8_t tr[4];
        int k, j;
        if (mb_y > 0) {
            if (mb_x >= v8d.mb_w - 1) { /* rightmost border: replicate last */
                const uint8_t v = yd[-v8d.y_stride + 15];
                tr[0] = tr[1] = tr[2] = tr[3] = v;
            } else {
                for (k = 0; k < 4; ++k)
                    tr[k] = yd[-v8d.y_stride + 16 + k];
            }
        } else {
            tr[0] = tr[1] = tr[2] = tr[3] = 127; /* above-image pad row */
        }
        /* write the top-right context: the row above (k=0, libwebp's
         * top_right[0]) and the three 4x4 rows below (libwebp: uint32
         * indexing, i.e. one 4x4 block per step).  The k=0 write matters on
         * the rightmost border, where those columns are pad columns that
         * nothing else initializes. */
        for (k = 0; k <= 3; ++k)
            for (j = 0; j < 4; ++j)
                yd[(4 * k - 1) * v8d.y_stride + 16 + j] = tr[j];
        for (n = 0; n < 16; ++n, bits <<= 2) {
            const int bx = n & 3, by = n >> 2;
            uint8_t *dst = yd + by * 4 * v8d.y_stride + bx * 4;
            v8_pred_4x4(mb->imodes[n], dst, v8d.y_stride);
            v8_do_transform(bits, coeffs + n * 16, dst, v8d.y_stride);
        }
    } else {
        const int mode = v8_check_mode(mb_x, mb_y, mb->imodes[0]);
        v8_pred_16x16(mode, yd, v8d.y_stride);
        if (bits != 0) {
            for (n = 0; n < 16; ++n, bits <<= 2) {
                const int bx = n & 3, by = n >> 2;
                uint8_t *dst = yd + by * 4 * v8d.y_stride + bx * 4;
                v8_do_transform(bits, coeffs + n * 16, dst, v8d.y_stride);
            }
        }
    }
    { /* chroma */
        const uint32_t bits_uv = mb->non_zero_uv;
        const int umode = v8_check_mode(mb_x, mb_y, mb->uvmode);
        v8_pred_8x8(umode, ud, v8d.uv_stride);
        v8_pred_8x8(umode, vd, v8d.uv_stride);
        v8_do_uv_transform(bits_uv, coeffs + 16 * 16, ud, v8d.uv_stride);
        v8_do_uv_transform(bits_uv >> 8, coeffs + 20 * 16, vd, v8d.uv_stride);
    }
}

/* ---- filter strength precomputation (libwebp PrecomputeFilterStrengths) */

static void v8_precompute_filter_strengths(void) {
    if (v8d.filter_type > 0) {
        int s, i4x4;
        for (s = 0; s < V8_NUM_MB_SEGMENTS; ++s) {
            int base_level;
            if (v8d.use_segment) {
                base_level = v8d.filter_strength[s];
                if (!v8d.absolute_delta)
                    base_level += v8d.level;
            } else {
                base_level = v8d.level;
            }
            for (i4x4 = 0; i4x4 <= 1; ++i4x4) {
                struct v8_finfo *info = &v8d.fstrengths[s][i4x4];
                int level = base_level;
                if (v8d.use_lf_delta) {
                    level += v8d.ref_lf_delta[0];
                    if (i4x4)
                        level += v8d.mode_lf_delta[0];
                }
                level = (level < 0) ? 0 : (level > 63) ? 63 : level;
                if (level > 0) {
                    int ilevel = level;
                    if (v8d.sharpness > 0) {
                        if (v8d.sharpness > 4)
                            ilevel >>= 2;
                        else
                            ilevel >>= 1;
                        if (ilevel > 9 - v8d.sharpness)
                            ilevel = 9 - v8d.sharpness;
                    }
                    if (ilevel < 1)
                        ilevel = 1;
                    info->f_ilevel = ilevel;
                    info->f_limit = 2 * level + ilevel;
                    info->hev_thresh = (level >= 40) ? 2 : (level >= 15) ? 1 : 0;
                } else {
                    info->f_limit = 0; /* no filtering */
                }
                info->f_inner = i4x4;
            }
        }
    }
}

static void v8_do_filter(int mb_x, int mb_y) {
    const struct v8_finfo *f_info = &v8d.finfo[(size_t)mb_y * v8d.finfo_stride + mb_x];
    const int ilevel = f_info->f_ilevel;
    const int limit = f_info->f_limit;
    uint8_t *yd = v8d.yp + mb_y * 16 * v8d.y_stride + mb_x * 16;
    if (limit == 0)
        return;
    if (v8d.filter_type == 1) { /* simple: luma only */
        if (mb_x > 0)
            v8_simple_hfilter16(yd, v8d.y_stride, limit + 4);
        if (f_info->f_inner) { /* three inner vertical edges at x=4,8,12 */
            v8_simple_hfilter16(yd + 4, v8d.y_stride, limit);
            v8_simple_hfilter16(yd + 8, v8d.y_stride, limit);
            v8_simple_hfilter16(yd + 12, v8d.y_stride, limit);
        }
        if (mb_y > 0)
            v8_simple_vfilter16(yd, v8d.y_stride, limit + 4);
        if (f_info->f_inner) {
            v8_simple_vfilter16(yd + 4 * v8d.y_stride, v8d.y_stride, limit);
            v8_simple_vfilter16(yd + 8 * v8d.y_stride, v8d.y_stride, limit);
            v8_simple_vfilter16(yd + 12 * v8d.y_stride, v8d.y_stride, limit);
        }
    } else { /* complex */
        const int hev_thresh = f_info->hev_thresh;
        uint8_t *ud = v8d.up + mb_y * 8 * v8d.uv_stride + mb_x * 8;
        uint8_t *vd = v8d.vp + mb_y * 8 * v8d.uv_stride + mb_x * 8;
        if (mb_x > 0) {
            v8_hfilter16(yd, v8d.y_stride, limit + 4, ilevel, hev_thresh);
            v8_hfilter8(ud, vd, v8d.uv_stride, limit + 4, ilevel, hev_thresh);
        }
        if (f_info->f_inner) {
            v8_hfilter16i(yd, v8d.y_stride, limit, ilevel, hev_thresh);
            v8_hfilter8i(ud, vd, v8d.uv_stride, limit, ilevel, hev_thresh);
        }
        if (mb_y > 0) {
            v8_vfilter16(yd, v8d.y_stride, limit + 4, ilevel, hev_thresh);
            v8_vfilter8(ud, vd, v8d.uv_stride, limit + 4, ilevel, hev_thresh);
        }
        if (f_info->f_inner) {
            v8_vfilter16i(yd, v8d.y_stride, limit, ilevel, hev_thresh);
            v8_vfilter8i(ud, vd, v8d.uv_stride, limit, ilevel, hev_thresh);
        }
    }
}

/* ---- header parsing --------------------------------------------------- */

static int v8_clip_q(int v, int M) { return v < 0 ? 0 : v > M ? M : v; }

static void v8_parse_segment_header(struct v8_br *br) {
    v8d.use_segment = v8_get_bit(br, 0x80);
    if (v8d.use_segment) {
        int s;
        v8d.update_map = v8_get_bit(br, 0x80);
        if (v8_get_bit(br, 0x80)) { /* update data */
            v8d.absolute_delta = v8_get_bit(br, 0x80);
            for (s = 0; s < V8_NUM_MB_SEGMENTS; ++s)
                v8d.quantizer[s] = v8_get_bit(br, 0x80)
                                       ? v8_get_signed_value(br, 7)
                                       : 0;
            for (s = 0; s < V8_NUM_MB_SEGMENTS; ++s)
                v8d.filter_strength[s] = v8_get_bit(br, 0x80)
                                             ? v8_get_signed_value(br, 6)
                                             : 0;
        }
        if (v8d.update_map) {
            for (s = 0; s < 3; ++s)
                v8d.seg_probs[s] = v8_get_bit(br, 0x80)
                                       ? (uint8_t)v8_get_value(br, 8)
                                       : 255;
        }
    } else {
        v8d.update_map = 0;
    }
}

static void v8_parse_filter_header(struct v8_br *br) {
    v8d.simple = v8_get_bit(br, 0x80);
    v8d.level = (int)v8_get_value(br, 6);
    v8d.sharpness = (int)v8_get_value(br, 3);
    v8d.use_lf_delta = v8_get_bit(br, 0x80);
    if (v8d.use_lf_delta) {
        if (v8_get_bit(br, 0x80)) { /* update lf-delta? */
            int i;
            for (i = 0; i < 4; ++i)
                if (v8_get_bit(br, 0x80))
                    v8d.ref_lf_delta[i] = v8_get_signed_value(br, 6);
            for (i = 0; i < 4; ++i)
                if (v8_get_bit(br, 0x80))
                    v8d.mode_lf_delta[i] = v8_get_signed_value(br, 6);
        }
    }
    v8d.filter_type = (v8d.level == 0) ? 0 : v8d.simple ? 1 : 2;
}

static void v8_parse_quant(struct v8_br *br) {
    const int base_q0 = (int)v8_get_value(br, 7);
    const int dqy1_dc =
        v8_get_bit(br, 0x80) ? v8_get_signed_value(br, 4) : 0;
    const int dqy2_dc =
        v8_get_bit(br, 0x80) ? v8_get_signed_value(br, 4) : 0;
    const int dqy2_ac =
        v8_get_bit(br, 0x80) ? v8_get_signed_value(br, 4) : 0;
    const int dquv_dc =
        v8_get_bit(br, 0x80) ? v8_get_signed_value(br, 4) : 0;
    const int dquv_ac =
        v8_get_bit(br, 0x80) ? v8_get_signed_value(br, 4) : 0;
    int i;
    for (i = 0; i < V8_NUM_MB_SEGMENTS; ++i) {
        int q;
        if (v8d.use_segment) {
            q = v8d.quantizer[i];
            if (!v8d.absolute_delta)
                q += base_q0;
        } else {
            if (i > 0) {
                v8d.y1_mat[i][0] = v8d.y1_mat[0][0];
                v8d.y1_mat[i][1] = v8d.y1_mat[0][1];
                v8d.y2_mat[i][0] = v8d.y2_mat[0][0];
                v8d.y2_mat[i][1] = v8d.y2_mat[0][1];
                v8d.uv_mat[i][0] = v8d.uv_mat[0][0];
                v8d.uv_mat[i][1] = v8d.uv_mat[0][1];
                continue;
            }
            q = base_q0;
        }
        v8d.y1_mat[i][0] = v8_dc_table[v8_clip_q(q + dqy1_dc, 127)];
        v8d.y1_mat[i][1] = v8_ac_table[v8_clip_q(q + 0, 127)];
        v8d.y2_mat[i][0] = v8_dc_table[v8_clip_q(q + dqy2_dc, 127)] * 2;
        v8d.y2_mat[i][1] = (v8_ac_table[v8_clip_q(q + dqy2_ac, 127)] * 101581) >> 16;
        if (v8d.y2_mat[i][1] < 8)
            v8d.y2_mat[i][1] = 8;
        v8d.uv_mat[i][0] = v8_dc_table[v8_clip_q(q + dquv_dc, 117)];
        v8d.uv_mat[i][1] = v8_ac_table[v8_clip_q(q + dquv_ac, 127)];
    }
}

static void v8_parse_proba(struct v8_br *br) {
    int t, b, c, p;
    for (t = 0; t < V8_NUM_TYPES; ++t) {
        for (b = 0; b < V8_NUM_BANDS; ++b) {
            for (c = 0; c < V8_NUM_CTX; ++c) {
                for (p = 0; p < V8_NUM_PROBAS; ++p) {
                    const int v =
                        v8_get_bit(br, kCoeffsUpdateProba[t][b][c][p])
                            ? (int)v8_get_value(br, 8)
                            : kCoeffsProba0[t][b][c][p];
                    v8d.bands[t][b][c][p] = (uint8_t)v;
                }
            }
        }
    }
    v8d.use_skip_proba = v8_get_bit(br, 0x80);
    if (v8d.use_skip_proba)
        v8d.skip_p = (int)v8_get_value(br, 8);
}

static void v8_parse_intra_mode(struct v8_br *br, int mb_x) {
    uint8_t *top = v8d.intra_t + 4 * mb_x;
    uint8_t *left = v8d.intra_l;
    struct v8_mbdata *block = &v8d.mbdata[mb_x];
    if (v8d.update_map) {
        block->segment =
            !v8_get_bit(br, v8d.seg_probs[0])
                ? (uint8_t)v8_get_bit(br, v8d.seg_probs[1])
                : (uint8_t)(v8_get_bit(br, v8d.seg_probs[2]) + 2);
    } else {
        block->segment = 0;
    }
    block->skip = v8d.use_skip_proba ? (uint8_t)v8_get_bit(br, v8d.skip_p) : 0;
    block->is_i4x4 = (uint8_t)(!v8_get_bit(br, 145));
    if (!block->is_i4x4) {
        const int ymode =
            v8_get_bit(br, 156)
                ? (v8_get_bit(br, 128) ? V8_TM_PRED : V8_H_PRED)
                : (v8_get_bit(br, 163) ? V8_V_PRED : V8_DC_PRED);
        block->imodes[0] = (uint8_t)ymode;
        v8_memset(top, ymode, 4);
        v8_memset(left, ymode, 4);
    } else {
        uint8_t *modes = block->imodes;
        int y;
        for (y = 0; y < 4; ++y) {
            int ymode = left[y];
            int x;
            for (x = 0; x < 4; ++x) {
                const uint8_t *prob = kBModesProba[top[x]][ymode];
                ymode =
                    !v8_get_bit(br, prob[0])   ? V8_B_DC_PRED
                    : !v8_get_bit(br, prob[1]) ? V8_B_TM_PRED
                    : !v8_get_bit(br, prob[2]) ? V8_B_VE_PRED
                    : !v8_get_bit(br, prob[3])
                        ? (!v8_get_bit(br, prob[4])
                               ? V8_B_HE_PRED
                               : (!v8_get_bit(br, prob[5]) ? V8_B_RD_PRED
                                                            : V8_B_VR_PRED))
                        : (!v8_get_bit(br, prob[6])
                               ? V8_B_LD_PRED
                               : (!v8_get_bit(br, prob[7])
                                      ? V8_B_VL_PRED
                                      : (!v8_get_bit(br, prob[8]) ? V8_B_HD_PRED
                                                                    : V8_B_HU_PRED)));
                top[x] = (uint8_t)ymode;
            }
            v8_memcpy(modes, top, 4);
            modes += 4;
            left[y] = (uint8_t)ymode;
        }
    }
    block->uvmode = !v8_get_bit(br, 142)   ? V8_DC_PRED
                    : !v8_get_bit(br, 114) ? V8_V_PRED
                    : v8_get_bit(br, 183)  ? V8_TM_PRED
                                           : V8_H_PRED;
}

/* ---- YUV420 -> RGB with fancy (bilinear) chroma upsampling ------------- */

static int v8_clip8yuv(int v) {
    return ((v & ~((256 << 6) - 1)) == 0) ? (v >> 6) : (v < 0) ? 0 : 255;
}

static void v8_yuv_to_rgb(int y, int u, int v, uint8_t *rgb) {
    rgb[0] = (uint8_t)v8_clip8yuv(((y * 19077) >> 8) + ((v * 26149) >> 8) - 14234);
    rgb[1] = (uint8_t)v8_clip8yuv(((y * 19077) >> 8) - ((u * 6419) >> 8) -
                                  ((v * 13320) >> 8) + 8708);
    rgb[2] = (uint8_t)v8_clip8yuv(((y * 19077) >> 8) + ((u * 33050) >> 8) - 17685);
}

static void v8_upsample_rgb(const uint8_t *top_y, const uint8_t *bot_y,
                            const uint8_t *top_u, const uint8_t *top_v,
                            const uint8_t *cur_u, const uint8_t *cur_v,
                            uint8_t *top_dst, uint8_t *bot_dst, int len) {
    int x;
    const int last_pixel_pair = (len - 1) >> 1;
    uint32_t tl_uv =
        (uint32_t)top_u[0] | ((uint32_t)top_v[0] << 16); /* top-left sample */
    uint32_t l_uv = (uint32_t)cur_u[0] | ((uint32_t)cur_v[0] << 16);
    {
        const uint32_t uv0 = (3 * tl_uv + l_uv + 0x00020002u) >> 2;
        v8_yuv_to_rgb(top_y[0], (int)(uv0 & 0xff), (int)(uv0 >> 16), top_dst);
    }
    if (bot_y != NULL) {
        const uint32_t uv0 = (3 * l_uv + tl_uv + 0x00020002u) >> 2;
        v8_yuv_to_rgb(bot_y[0], (int)(uv0 & 0xff), (int)(uv0 >> 16), bot_dst);
    }
    for (x = 1; x <= last_pixel_pair; ++x) {
        const uint32_t t_uv =
            (uint32_t)top_u[x] | ((uint32_t)top_v[x] << 16); /* top sample */
        const uint32_t uv =
            (uint32_t)cur_u[x] | ((uint32_t)cur_v[x] << 16); /* cur sample */
        /* precompute invariants associated with the two diagonals */
        const uint32_t avg = tl_uv + t_uv + l_uv + uv + 0x00080008u;
        const uint32_t diag_12 = (avg + 2 * (t_uv + l_uv)) >> 3;
        const uint32_t diag_03 = (avg + 2 * (tl_uv + uv)) >> 3;
        {
            const uint32_t uv0 = (diag_12 + tl_uv) >> 1;
            const uint32_t uv1 = (diag_03 + t_uv) >> 1;
            v8_yuv_to_rgb(top_y[2 * x - 1], (int)(uv0 & 0xff), (int)(uv0 >> 16),
                          top_dst + (2 * x - 1) * 3);
            v8_yuv_to_rgb(top_y[2 * x - 0], (int)(uv1 & 0xff), (int)(uv1 >> 16),
                          top_dst + (2 * x - 0) * 3);
        }
        if (bot_y != NULL) {
            const uint32_t uv0 = (diag_03 + l_uv) >> 1;
            const uint32_t uv1 = (diag_12 + uv) >> 1;
            v8_yuv_to_rgb(bot_y[2 * x - 1], (int)(uv0 & 0xff), (int)(uv0 >> 16),
                          bot_dst + (2 * x - 1) * 3);
            v8_yuv_to_rgb(bot_y[2 * x + 0], (int)(uv1 & 0xff), (int)(uv1 >> 16),
                          bot_dst + (2 * x + 0) * 3);
        }
        tl_uv = t_uv;
        l_uv = uv;
    }
    if (!(len & 1)) {
        {
            const uint32_t uv0 = (3 * tl_uv + l_uv + 0x00020002u) >> 2;
            v8_yuv_to_rgb(top_y[len - 1], (int)(uv0 & 0xff), (int)(uv0 >> 16),
                          top_dst + (len - 1) * 3);
        }
        if (bot_y != NULL) {
            const uint32_t uv0 = (3 * l_uv + tl_uv + 0x00020002u) >> 2;
            v8_yuv_to_rgb(bot_y[len - 1], (int)(uv0 & 0xff), (int)(uv0 >> 16),
                          bot_dst + (len - 1) * 3);
        }
    }
}

/* Convert the full planes to 0x00RRGGBB in `out` (w*h). */
static void v8_emit_rgb(uint32_t *out) {
    const int w = v8d.width, h = v8d.height;
    uint8_t *rgb = (uint8_t *)out; /* write RGB triplets, pack at the end */
    int y;
    /* row 0: u/v mirrored at the boundary */
    v8_upsample_rgb(v8d.yp, NULL, v8d.up, v8d.vp, v8d.up, v8d.vp, rgb, NULL, w);
    for (y = 0; y + 2 < h; y += 2) {
        v8_upsample_rgb(v8d.yp + (y + 1) * v8d.y_stride,
                        v8d.yp + (y + 2) * v8d.y_stride, v8d.up + (y >> 1) * v8d.uv_stride,
                        v8d.vp + (y >> 1) * v8d.uv_stride,
                        v8d.up + ((y >> 1) + 1) * v8d.uv_stride,
                        v8d.vp + ((y >> 1) + 1) * v8d.uv_stride,
                        rgb + (y + 1) * w * 3, rgb + (y + 2) * w * 3, w);
    }
    if (!(h & 1)) { /* last row of even-sized picture: mirrored u/v */
        v8_upsample_rgb(v8d.yp + (h - 1) * v8d.y_stride, NULL,
                        v8d.up + ((h - 1) >> 1) * v8d.uv_stride,
                        v8d.vp + ((h - 1) >> 1) * v8d.uv_stride,
                        v8d.up + ((h - 1) >> 1) * v8d.uv_stride,
                        v8d.vp + ((h - 1) >> 1) * v8d.uv_stride,
                        rgb + (h - 1) * w * 3, NULL, w);
    }
    /* pack RGB triplets into 0x00RRGGBB */
    {
        const uint8_t *s = rgb;
        int i, n = w * h;
        for (i = n - 1; i >= 0; --i) {
            out[i] = ((uint32_t)s[i * 3] << 16) | ((uint32_t)s[i * 3 + 1] << 8) |
                     (uint32_t)s[i * 3 + 2];
        }
    }
}

/* ---- top level -------------------------------------------------------- */

int zwebp_vp8_decode(const uint8_t *d, uint32_t len, uint32_t *out,
                     int32_t *ow, int32_t *oh) {
    uint32_t bits, part_len;
    const uint8_t *buf;
    uint32_t buf_size;
    int mb_y, mb_x, i;

    if (len < 10)
        return -1;
    bits = (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16);
    {
        const int key_frame = !(bits & 1);
        const int profile = (bits >> 1) & 7;
        const int show = (bits >> 4) & 1;
        part_len = bits >> 5;
        if (!key_frame || profile > 3 || !show)
            return -1;
    }
    if (!(d[3] == 0x9d && d[4] == 0x01 && d[5] == 0x2a))
        return -1;
    v8d.width = ((int)d[6] | ((int)d[7] << 8)) & 0x3fff;
    v8d.height = ((int)d[8] | ((int)d[9] << 8)) & 0x3fff;
    if (v8d.width <= 0 || v8d.height <= 0 || v8d.width > V8_MAX_DIM ||
        v8d.height > V8_MAX_DIM ||
        (int64_t)v8d.width * v8d.height > V8_PIX_CAP)
        return -1;
    v8d.mb_w = (v8d.width + 15) >> 4;
    v8d.mb_h = (v8d.height + 15) >> 4;
    if (v8d.mb_w > V8_MB_W_MAX)
        return -1;

    /* reset header state */
    v8d.use_segment = 0;
    v8d.update_map = 0;
    v8d.absolute_delta = 1;
    v8_memset(v8d.quantizer, 0, sizeof(v8d.quantizer));
    v8_memset(v8d.filter_strength, 0, sizeof(v8d.filter_strength));
    v8_memset(v8d.ref_lf_delta, 0, sizeof(v8d.ref_lf_delta));
    v8_memset(v8d.mode_lf_delta, 0, sizeof(v8d.mode_lf_delta));
    v8d.seg_probs[0] = v8d.seg_probs[1] = v8d.seg_probs[2] = 255;

    buf = d + 10;
    buf_size = len - 10;
    if (part_len > buf_size)
        return -1;
    if (!v8_init_br(&v8d.br, buf, part_len))
        return -1;
    buf += part_len;
    buf_size -= part_len;

    /* keyframe: colorspace + clamp bits (ignored) */
    v8_get_bit(&v8d.br, 0x80);
    v8_get_bit(&v8d.br, 0x80);
    v8_parse_segment_header(&v8d.br);
    v8_parse_filter_header(&v8d.br);

    /* token partitions */
    {
        const uint8_t *sz = buf;
        const uint8_t *buf_end = buf + buf_size;
        const uint8_t *part_start;
        uint32_t size_left = buf_size;
        uint32_t last_part, p;
        v8d.num_parts_minus_one = (1 << v8_get_value(&v8d.br, 2)) - 1;
        last_part = (uint32_t)v8d.num_parts_minus_one;
        if (buf_size < 3 * last_part)
            return -1;
        part_start = buf + last_part * 3;
        size_left -= last_part * 3;
        for (p = 0; p < last_part; ++p) {
            uint32_t psize =
                (uint32_t)sz[0] | ((uint32_t)sz[1] << 8) | ((uint32_t)sz[2] << 16);
            if (psize > size_left)
                psize = size_left;
            if (!v8_init_br(&v8d.parts[p], part_start, psize))
                return -1;
            part_start += psize;
            size_left -= psize;
            sz += 3;
        }
        if (!v8_init_br(&v8d.parts[last_part], part_start, size_left))
            return -1;
        if (part_start >= buf_end) /* last partition must have >= 1 byte */
            return -1;
    }

    v8_parse_quant(&v8d.br);
    v8_get_bit(&v8d.br, 0x80); /* ignore update_proba */
    v8_parse_proba(&v8d.br);
    if (v8d.br.eof)
        return -1;

    v8d.finfo_stride = v8d.mb_w;
    if ((long)v8d.mb_w * (long)v8d.mb_h > 8192)
        return -1;
    /* plane layout: pad column (left) + pad row (top) + +4 right pad.
     * y_stride is the MEMORY stride and includes the pad column, so that
     * pixel (x,y) lives at yp + y*y_stride + x for x in [-1, mb_w*16+3]. */
    v8d.y_stride = v8d.mb_w * 16 + 5;
    v8d.uv_stride = v8d.mb_w * 8 + 5;
    {
        const int yrows = v8d.mb_h * 16 + 1;
        const int uvrows = v8d.mb_h * 8 + 1;
        const int ycols = v8d.y_stride;
        const int uvcols = v8d.uv_stride;
        if ((long)ycols * yrows > (long)sizeof(v8_yplane) ||
            (long)uvcols * uvrows > (long)sizeof(v8_uplane))
            return -1;
        /* plane origin is (1,1): yp = yplane + ycols + 1 so that index -1
         * addresses the pad column and -ycols the pad row */
        v8d.yp = v8_yplane + ycols + 1;
        v8d.up = v8_uplane + uvcols + 1;
        v8d.vp = v8_vplane + uvcols + 1;
        /* pad row = 127, pad column = 129 (VP8 spec border values) */
        for (i = 0; i < ycols; ++i)
            v8_yplane[i] = 127; /* top pad row (y = -1) */
        for (i = 0; i < yrows; ++i)
            v8_yplane[i * ycols] = 129; /* left pad column (x = -1) */
        for (i = 0; i < uvcols; ++i) {
            v8_uplane[i] = 127;
            v8_vplane[i] = 127;
        }
        for (i = 0; i < uvrows; ++i) {
            v8_uplane[i * uvcols] = 129;
            v8_vplane[i * uvcols] = 129;
        }
        /* top-left corner pixel: 127 (libwebp memsets the top row including
         * the corner at block (0,0); the pad column's 129 is overridden here
         * for that single pixel) */
        v8d.yp[-1 - v8d.y_stride] = 127;
        v8d.up[-1 - v8d.uv_stride] = 127;
        v8d.vp[-1 - v8d.uv_stride] = 127;
    }

    v8_memset(v8d.intra_t, V8_DC_PRED, sizeof(v8d.intra_t));
    v8_memset(&v8d.mbinfo[0], 0, sizeof(v8d.mbinfo));

    v8_precompute_filter_strengths();

    /* main decode loop */
    for (mb_y = 0; mb_y < v8d.mb_h; ++mb_y) {
        struct v8_br *token_br = &v8d.parts[mb_y & v8d.num_parts_minus_one];
        v8_memset(v8d.intra_l, V8_B_DC_PRED, sizeof(v8d.intra_l));
        /* only the left context resets per row (libwebp VP8InitScanline);
         * the per-column top contexts persist across rows */
        v8d.mbinfo[0].nz = 0;
        v8d.mbinfo[0].nz_dc = 0;
        for (mb_x = 0; mb_x < v8d.mb_w; ++mb_x)
            v8_parse_intra_mode(&v8d.br, mb_x);
        if (v8d.br.eof)
            return -1;
        for (mb_x = 0; mb_x < v8d.mb_w; ++mb_x) {
            struct v8_mbdata *mb = &v8d.mbdata[mb_x];
            int skip = v8d.use_skip_proba ? mb->skip : 0;
            if (!skip) {
                skip = v8_parse_residuals(mb, &v8d.mbinfo[1 + mb_x],
                                          &v8d.mbinfo[0], token_br, v8_coeffs);
            } else {
                v8d.mbinfo[0].nz = 0;
                v8d.mbinfo[1 + mb_x].nz = 0;
                if (!mb->is_i4x4) {
                    v8d.mbinfo[0].nz_dc = 0;
                    v8d.mbinfo[1 + mb_x].nz_dc = 0;
                }
                mb->non_zero_y = 0;
                mb->non_zero_uv = 0;
            }
            if (v8d.filter_type > 0) {
                struct v8_finfo *finfo = &v8d.finfo[(size_t)mb_y * v8d.finfo_stride + mb_x];
                *finfo = v8d.fstrengths[mb->segment][mb->is_i4x4];
                finfo->f_inner |= !skip;
            }
            if (token_br->eof)
                return -1;
            v8_reconstruct_mb(mb_x, mb_y, mb, v8_coeffs);
        }
    }

    /* in-loop filtering, row-major (libwebp order) */
#ifndef V8_NO_FILTER
    if (v8d.filter_type > 0) {
        for (mb_y = 0; mb_y < v8d.mb_h; ++mb_y)
            for (mb_x = 0; mb_x < v8d.mb_w; ++mb_x)
                v8_do_filter(mb_x, mb_y);
    }
#endif

    v8_emit_rgb(out);
    *ow = v8d.width;
    *oh = v8d.height;
    return 0;
}

/* Debug/testing: expose the reconstructed planes of the last decode.
 * Returns 1 when a decode has run; pointers are valid until the next call. */
int zwebp_vp8_debug_planes(const uint8_t **y, const uint8_t **u,
                           const uint8_t **v, int *y_stride, int *uv_stride,
                           int *w, int *h) {
    if (v8d.yp == 0)
        return 0;
    *y = v8d.yp;
    *u = v8d.up;
    *v = v8d.vp;
    *y_stride = v8d.y_stride;
    *uv_stride = v8d.uv_stride;
    *w = v8d.width;
    *h = v8d.height;
    return 1;
}
