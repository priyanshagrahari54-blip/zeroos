/* ZeroOS desktop — zaac: AAC-LC audio decoder core.
 *
 * Algorithms follow ISO/IEC 14496-3 subpart 4 (AAC-LC), ported from
 * FFmpeg's libavcodec/aac/ (aacdec.c, aacdec_dsp_template.c,
 * aacdec_proc_template.c, aacdec_float.c, aactab.c — LGPL-2.1+,
 * attributed in zaac_tables.h).  Exact semantics preserved:
 *   - global_gain-first ICS layout, section/scalefactor DPCM
 *   - spectral Huffman books 1-11 with VMUL2/VMUL4/VMUL2S/VMUL4S
 *     unpacking and book-11 escapes (cbrt float bit-patterns)
 *   - dequant sf = -pow2sf_tab[sfo+POW_SF2_ZERO], pulse re-quant
 *   - MS/IS stereo, TNS (step-up LPC + AR filter), noise bands
 *   - spec IMDCT (folded buffer) + vector_fmul_window overlap-add
 *     with sine/KBD windows and the FFmpeg transition cases.
 * Tables come from FFmpeg's aactab.c (see zaac_tables.h).
 */
#include <zeroos/desktop/zaac.h>
#include <string.h>
#include <math.h>
#include "zaac_tables.h"
#include "zaac_tables2.h"
#include "zaac_tns.h"
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---------------- bit reader (zavc zbits style) ---------------------- */
struct abits {
    const uint8_t *buf;
    uint32_t nbits, pos;
    int err;
};
static void ab_init(struct abits *b, const uint8_t *buf, uint32_t len) {
    b->buf = buf;
    b->nbits = len * 8u;
    b->pos = 0;
    b->err = 0;
}
static uint32_t ab_show(struct abits *b, int n) {
    /* tolerant peek: zero-fills past the end (like FFmpeg's bit cache) */
    uint32_t v = 0;
    int i;
    if (n <= 0) return 0;
    for (i = 0; i < n; ++i) {
        uint32_t pos = b->pos + (uint32_t)i;
        uint32_t bit = pos < b->nbits
                           ? ((b->buf[pos >> 3] >> (7 - (pos & 7))) & 1u)
                           : 0u;
        v = (v << 1) | bit;
    }
    return v;
}
static uint32_t ab_get(struct abits *b, int n) {
    uint32_t v;
    if (n <= 0) return 0;
    if (b->pos + (uint32_t)n > b->nbits) { b->err = 1; return 0; }
    v = ab_show(b, n);
    b->pos += (uint32_t)n;
    return v;
}
static void ab_skip(struct abits *b, int n) {
    if (n <= 0) return;
    if (b->pos + (uint32_t)n > b->nbits) { b->err = 1; return; }
    b->pos += (uint32_t)n;
}
static int ab_more(struct abits *b) { return !b->err && b->pos + 8u <= b->nbits; }
static void ab_align(struct abits *b) { b->pos = (b->pos + 7u) & ~7u; }

/* Huffman walk: linear match of canonical codes (tables are small). */
static int huff_walk32(struct abits *b, const uint32_t *codes, const uint8_t *bits,
                       int n, int *idx) {
    int i;
    for (i = 0; i < n; ++i) {
        int L = bits[i];
        if (L == 0) continue;
        if (ab_show(b, L) == codes[i]) {
            ab_skip(b, L);
            *idx = i;
            return 0;
        }
    }
    b->err = 1;
    return -1;
}
static int huff_walk(struct abits *b, const uint16_t *codes, const uint8_t *bits,
                     int n, int *idx) {
    int i;
    for (i = 0; i < n; ++i) {
        int L = bits[i];
        if (L == 0) continue;
        if (ab_show(b, L) == codes[i]) {
            ab_skip(b, L);
            *idx = i;
            return 0;
        }
    }
    b->err = 1;
    return -1;
}

/* ---------------- constants (libavcodec/aac.h equivalents) ---------- */
#define SCALE_DIFF_ZERO 60
#define NOISE_PRE_BITS  9
#define NOISE_PRE       256
#define NOISE_OFFSET    90
#define POW_SF2_ZERO    200
#define TNS_MAX_ORDER   20
enum {
    ZERO_BT = 0,
    ESC_BT = 11,
    NOISE_BT = 13,
    INTENSITY_BT2 = 14,
    INTENSITY_BT = 15
};

/* ---------------- runtime tables (init once) ------------------------ */
static float pow2sf_tab[428];           /* ff_aac_pow2sf_tab */
static int noise_state;                 /* ac->random_state (PNS LCG), init 0x1f2e3d4c */
static uint32_t cbrt_tab[8192];         /* ff_cbrt_tab: float bit patterns */
static float sine_long[1024], kbd_long[1024];
static float sine_short[128], kbd_short[128];
static int rt_done;

/* av_bessel_i0: modified Bessel I0 (kbdwin.c) */
static double av_bessel_i0(double x) {
    double s = 1.0, t = 1.0;
    double y = x * 0.5;
    int q;
    for (q = 1; q < 32; ++q) {
        t *= y / q;
        t *= y / q;
        s += t;
        if (t < 1e-20 * s) break;
    }
    return s;
}

/* kbd_window_init (kbdwin.c): n-entry half window, alpha as in FFmpeg */
static void kbd_window_init(float *window, float alpha, int n) {
    int i;
    double sum = 0.0, tmp, scale = 0.0;
    double temp[1024 / 2 + 1];
    double alpha2 = 4 * (alpha * M_PI / n) * (alpha * M_PI / n);

    for (i = 0; i <= n / 2; i++) {
        tmp = i * (n - i) * alpha2;
        temp[i] = av_bessel_i0(sqrt(tmp));
        scale += temp[i] * (1 + (i && i < n / 2));
    }
    scale = 1.0 / (scale + 1);
    for (i = 0; i <= n / 2; i++) {
        sum += temp[i];
        window[i] = (float)sqrt(sum * scale);
    }
    for (; i < n; i++) {
        sum += temp[n - i];
        window[i] = (float)sqrt(sum * scale);
    }
}

static void rt_init(void) {
    /* aac_tableinit: exact integer-approach exp2 table build */
    static const float exp2_lut[16] = {
        1.00000000000000000000f, 1.04427378242741384032f,
        1.09050773266525765921f, 1.13878863475669165370f,
        1.18920711500272106672f, 1.24185781207348404859f,
        1.29683955465100966593f, 1.35425554693689272830f,
        1.41421356237309504880f, 1.47682614593949931139f,
        1.54221082540794082361f, 1.61049033194925430818f,
        1.68179283050742908606f, 1.75625216037329948311f,
        1.83400808640934246349f, 1.91520656139714729387f
    };
    float t1 = 8.8817841970012523233890533447265625e-16f; /* 2^-50 */
    float t2 = 3.63797880709171295166015625e-12f;         /* 2^-38 */
    int t1_inc_cur, t2_inc_cur, t1_inc_prev = 0, t2_inc_prev = 8, i;

    if (rt_done) return;

    for (i = 0; i < 428; i++) {
        t1_inc_cur = 4 * (i % 4);
        t2_inc_cur = (8 + 3 * i) % 16;
        if (t1_inc_cur < t1_inc_prev) t1 *= 2;
        if (t2_inc_cur < t2_inc_prev) t2 *= 2;
        pow2sf_tab[i] = t1 * exp2_lut[t1_inc_cur];
        t1_inc_prev = t1_inc_cur;
        t2_inc_prev = t2_inc_cur;
    }

    /* ff_cbrt_tab: float bit pattern of n^(4/3) (escape book 11 IQ) */
    for (i = 0; i < 8192; i++) {
        union { float f; uint32_t u; } u;
        u.f = (float)pow((double)i, 4.0 / 3.0);
        cbrt_tab[i] = u.u;
    }

    /* windows: sine_1024/128 (sinewin.c) + KBD 4.0/1024, 6.0/128 */
    for (i = 0; i < 1024; ++i)
        sine_long[i] = (float)sin(M_PI / 2048.0 * (i + 0.5));
    for (i = 0; i < 128; ++i)
        sine_short[i] = (float)sin(M_PI / 256.0 * (i + 0.5));
    kbd_window_init(kbd_long, 4.0f, 1024);
    kbd_window_init(kbd_short, 6.0f, 128);

    rt_done = 1;
}

/* ---------------- sample-rate / scalefactor-band tables -------------- */
static const uint32_t sr_table[16] = {
    96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
    16000, 12000, 11025, 8000, 7350, 0, 0, 0
};

struct swb_set {
    const uint16_t *l; int nl; const uint16_t *s; int ns;
};
static const struct swb_set *swb_for(int sr_idx) {
    /* maps the 13 sampled rates to ffmpeg's tables (long/short) */
    static const struct swb_set t[13] = {
        { swb_offset_1024_96, 40, swb_offset_128_96, 12 },
        { swb_offset_1024_64, 45, swb_offset_128_96, 12 },
        { swb_offset_1024_64, 45, swb_offset_128_96, 12 },
        { swb_offset_1024_48, 49, swb_offset_128_48, 14 },
        { swb_offset_1024_48, 49, swb_offset_128_48, 14 },
        { swb_offset_1024_48, 49, swb_offset_128_48, 14 },
        { swb_offset_1024_24, 47, swb_offset_128_24, 15 },
        { swb_offset_1024_24, 47, swb_offset_128_24, 15 },
        { swb_offset_1024_16, 43, swb_offset_128_16, 15 },
        { swb_offset_1024_16, 43, swb_offset_128_16, 15 },
        { swb_offset_1024_16, 43, swb_offset_128_16, 15 },
        { swb_offset_1024_8, 40, swb_offset_128_8, 15 },
        { swb_offset_1024_8, 40, swb_offset_128_8, 15 },
    };
    if (sr_idx < 0 || sr_idx > 12) return &t[3];
    return &t[sr_idx];
}

static const uint8_t tns_max_bands_1024[13] = {
    31, 31, 34, 40, 42, 51, 46, 46, 42, 42, 42, 39, 39
};
static const uint8_t tns_max_bands_128[13] = {
    9, 9, 10, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14
};

/* ---------------- ICS / section data -------------------------------- */
struct ics {
    int win_seq, win_shape, max_sfb, num_windows, num_window_groups;
    int group_len[8];
    int swb_offset[64], num_swb, tns_max_bands;
    int use_kb[2]; /* [0] current, [1] previous frame */
};

/* decode_ics_info (aacdec.c:1472): window info only (caller reads
 * global_gain before this). */
static int parse_ics_info(struct abits *b, struct ics *ic, int ch,
                          struct zaac_ctx *c) {
    int i, g;
    ab_get(b, 1); /* ics_reserved_bit */
    ic->win_seq = (int)ab_get(b, 2);
    ic->win_shape = (int)ab_get(b, 1);
    ic->use_kb[0] = ic->win_shape;
    ic->use_kb[1] = ch < ZAAC_MAX_CH ? c->win_shape[ch] : 0;
    if (ic->win_seq == 2) { /* EIGHT_SHORT_SEQUENCE */
        ic->num_windows = 8;
        ic->max_sfb = (int)ab_get(b, 4);
        {
            int grouping = (int)ab_get(b, 7);
            ic->num_window_groups = 1;
            ic->group_len[0] = 1;
            for (i = 0; i < 7; ++i) {
                if (grouping & (1 << (6 - i))) {
                    ic->group_len[ic->num_window_groups - 1]++;
                } else {
                    ic->num_window_groups++;
                    ic->group_len[ic->num_window_groups - 1] = 1;
                }
            }
        }
    } else {
        ic->num_windows = 1;
        ic->num_window_groups = 1;
        ic->group_len[0] = 1;
        ic->max_sfb = (int)ab_get(b, 6);
        if (ab_get(b, 1)) { /* predictor_data_present: not in LC */
            b->err = 1;
            return -ZD_EINVAL;
        }
    }
    {
        const struct swb_set *sw = swb_for(c->sr_idx);
        if (ic->num_windows == 8) {
            ic->num_swb = sw->ns;
            for (i = 0; i <= sw->ns && i < 64; ++i) ic->swb_offset[i] = sw->s[i];
            ic->tns_max_bands = tns_max_bands_128[c->sr_idx < 13 ? c->sr_idx : 11];
        } else {
            ic->num_swb = sw->nl;
            for (i = 0; i <= sw->nl && i < 64; ++i) ic->swb_offset[i] = sw->l[i];
            ic->tns_max_bands = tns_max_bands_1024[c->sr_idx < 13 ? c->sr_idx : 11];
        }
    }
    if (ic->max_sfb > ic->num_swb) { b->err = 1; return -ZD_EINVAL; }
    (void)g;
    return 0;
}

/* decode_band_types (aacdec.c): section data; EMPTY when max_sfb == 0 */
static int parse_sections(struct abits *b, struct ics *ic,
                          uint8_t band_type[8 * ZAAC_MAX_SFB]) {
    const int bits = (ic->win_seq == 2) ? 3 : 5;
    int g, k;
    for (g = 0; g < ic->num_window_groups; g++) {
        k = 0;
        while (k < ic->max_sfb) {
            int sect_end = k;
            int sect_len_incr;
            int sect_band_type = (int)ab_get(b, 4);
            if (sect_band_type == 12 || b->err) { b->err = 1; return -ZD_EINVAL; }
            do {
                sect_len_incr = (int)ab_get(b, bits);
                sect_end += sect_len_incr;
                if (b->err || sect_end > ic->max_sfb) { b->err = 1; return -ZD_EINVAL; }
            } while (sect_len_incr == (1 << bits) - 1);
            for (; k < sect_end; k++)
                band_type[g * ic->max_sfb + k] = (uint8_t)sect_band_type;
        }
    }
    return 0;
}

/* decode_scalefactors (aacdec.c:1648) — exact offsets + clips */
static int parse_scalefactors(struct abits *b, struct ics *ic,
                              const uint8_t *band_type, int *sfo,
                              unsigned global_gain) {
    int offset[3] = { (int)global_gain, (int)global_gain - NOISE_OFFSET, 0 };
    int noise_flag = 1;
    int g, sfb;
    for (g = 0; g < ic->num_window_groups; g++) {
        for (sfb = 0; sfb < ic->max_sfb; sfb++) {
            int bt = band_type[g * ic->max_sfb + sfb];
            int idx;
            int clipped;
            switch (bt) {
            case ZERO_BT:
                sfo[g * ic->max_sfb + sfb] = 0;
                break;
            case INTENSITY_BT:
            case INTENSITY_BT2:
                if (huff_walk32(b, ff_aac_scalefactor_code,
                                ff_aac_scalefactor_bits, 121, &idx) < 0)
                    return -ZD_EINVAL;
                offset[2] += idx - SCALE_DIFF_ZERO;
                clipped = offset[2];
                if (clipped < -155) clipped = -155;
                if (clipped > 100) clipped = 100;
                sfo[g * ic->max_sfb + sfb] = clipped - 100;
                break;
            case NOISE_BT:
                if (noise_flag-- > 0)
                    offset[1] += (int)ab_get(b, NOISE_PRE_BITS) - NOISE_PRE;
                else {
                    if (huff_walk32(b, ff_aac_scalefactor_code,
                                    ff_aac_scalefactor_bits, 121, &idx) < 0)
                        return -ZD_EINVAL;
                    offset[1] += idx - SCALE_DIFF_ZERO;
                }
                clipped = offset[1];
                if (clipped < -100) clipped = -100;
                if (clipped > 155) clipped = 155;
                sfo[g * ic->max_sfb + sfb] = clipped;
                break;
            default:
                if (huff_walk32(b, ff_aac_scalefactor_code,
                                ff_aac_scalefactor_bits, 121, &idx) < 0)
                    return -ZD_EINVAL;
                offset[0] += idx - SCALE_DIFF_ZERO;
                if (offset[0] > 255 || offset[0] < 0) {
                    b->err = 1;
                    return -ZD_EINVAL;
                }
                sfo[g * ic->max_sfb + sfb] = offset[0] - 100;
                break;
            }
        }
    }
    return 0;
}

/* dequant_scalefactors (aacdec_dsp_template.c:41) — float path */
static void dequant_scalefactors(const struct ics *ic, const uint8_t *band_type,
                                 const int *sfo, float *sf) {
    int idx = 0, g, sfb;
    for (g = 0; g < ic->num_window_groups; g++) {
        for (sfb = 0; sfb < ic->max_sfb; sfb++, idx++) {
            switch (band_type[g * ic->max_sfb + sfb]) {
            case ZERO_BT:
                sf[idx] = 0.f;
                break;
            case INTENSITY_BT:
            case INTENSITY_BT2:
                sf[idx] = pow2sf_tab[-sfo[idx] - 100 + POW_SF2_ZERO];
                break;
            case NOISE_BT:
                sf[idx] = -pow2sf_tab[sfo[idx] + POW_SF2_ZERO];
                break;
            default:
                sf[idx] = -pow2sf_tab[sfo[idx] + POW_SF2_ZERO];
                break;
            }
        }
    }
}

/* decode_pulses (aacdec.c:1707) */
struct pulse {
    int num_pulse, pos[4], amp[4];
};
static int parse_pulses(struct abits *b, struct pulse *p,
                        const int *swb_offset, int num_swb) {
    int i, pulse_swb;
    p->num_pulse = (int)ab_get(b, 2) + 1;
    pulse_swb = (int)ab_get(b, 6);
    if (pulse_swb >= num_swb) return -1;
    p->pos[0] = swb_offset[pulse_swb];
    p->pos[0] += (int)ab_get(b, 5);
    if (p->pos[0] >= swb_offset[num_swb]) return -1;
    p->amp[0] = (int)ab_get(b, 4);
    for (i = 1; i < p->num_pulse; i++) {
        p->pos[i] = (int)ab_get(b, 5) + p->pos[i - 1];
        if (p->pos[i] >= swb_offset[num_swb]) return -1;
        p->amp[i] = (int)ab_get(b, 4);
    }
    return b->err ? -1 : 0;
}

/* decode_tns (aacdec.c:1734) — LC only */
struct tns_flt { int length, order, direction; float coef[TNS_MAX_ORDER]; };
struct tns {
    int present, n_filt[8];
    struct tns_flt f[8][4];
};
static int parse_tns(struct abits *b, struct tns *tns, struct ics *ic) {
    int w, filt, i, coef_len, coef_res, coef_compress;
    const int is8 = (ic->win_seq == 2);
    const int tns_max_order = is8 ? 7 : 12; /* LC */
    for (w = 0; w < ic->num_windows; w++) {
        if ((tns->n_filt[w] = (int)ab_get(b, 2 - is8))) {
            coef_res = (int)ab_get(b, 1);
            for (filt = 0; filt < tns->n_filt[w]; filt++) {
                int tmp2_idx;
                tns->f[w][filt].length = (int)ab_get(b, 6 - 2 * is8);
                tns->f[w][filt].order = (int)ab_get(b, 5 - 2 * is8);
                if (tns->f[w][filt].order > tns_max_order) {
                    tns->f[w][filt].order = 0;
                    return -ZD_EINVAL;
                }
                if (tns->f[w][filt].order) {
                    tns->f[w][filt].direction = (int)ab_get(b, 1);
                    coef_compress = (int)ab_get(b, 1);
                    coef_len = coef_res + 3 - coef_compress;
                    tmp2_idx = 2 * coef_compress + coef_res;
                    for (i = 0; i < tns->f[w][filt].order; i++)
                        tns->f[w][filt].coef[i] =
                            ff_tns_tmp2_map[tmp2_idx][ab_get(b, coef_len)];
                }
            }
        }
    }
    return b->err ? -ZD_EINVAL : 0;
}

/* apply_tns (aacdec_dsp_template.c:173): step-up LPC + AR filter */
/* compute_lpc_coefs (lpc_functions.h) verbatim, normalize=0: Levinson step-up
 * with r = -parcor[i] (float path, LPC_SRA_R identity). */
static void tns_decode_coef(const float *parcor, int order, float *lpc) {
    int i, j;
    for (i = 0; i < order; i++) {
        float r = -parcor[i];
        lpc[i] = r;
        for (j = 0; j < (i + 1) >> 1; j++) {
            float f = lpc[j], b = lpc[i - 1 - j];
            lpc[j] = f + r * b;
            lpc[i - 1 - j] = b + r * f;
        }
    }
}

static void apply_tns(float *coef, struct tns *tns, struct ics *ic) {
    const int mmm = ic->tns_max_bands < ic->max_sfb ? ic->tns_max_bands
                                                    : ic->max_sfb;
    int w, filt, m, i;
    int bottom, top, order, start, end, size, inc;
    float lpc[TNS_MAX_ORDER];

    if (!mmm) return;
    for (w = 0; w < ic->num_windows; w++) {
        bottom = ic->num_swb;
        for (filt = 0; filt < tns->n_filt[w]; filt++) {
            top = bottom;
            bottom = top - tns->f[w][filt].length;
            if (bottom < 0) bottom = 0;
            order = tns->f[w][filt].order;
            if (order == 0) continue;

            tns_decode_coef(tns->f[w][filt].coef, order, lpc);

            start = ic->swb_offset[bottom < mmm ? bottom : mmm];
            end = ic->swb_offset[top < mmm ? top : mmm];
            if ((size = end - start) <= 0) continue;
            if (tns->f[w][filt].direction) {
                inc = -1;
                start = end - 1;
            } else {
                inc = 1;
            }
            start += w * 128;

            /* ar filter */
            for (m = 0; m < size; m++, start += inc)
                for (i = 1; i <= (m < order ? m : order); i++)
                    coef[start] -= coef[start - i * inc] * lpc[i - 1];
        }
    }
}

/* ---------------- spectral decode (aacdec_proc_template.c:57) ------- */
static float *vmul2(float *dst, const float *v, unsigned idx, const float *scale) {
    float s = *scale;
    *dst++ = v[idx & 15] * s;
    *dst++ = v[(idx >> 4) & 15] * s;
    return dst;
}
static float *vmul4(float *dst, const float *v, unsigned idx, const float *scale) {
    float s = *scale;
    *dst++ = v[idx & 3] * s;
    *dst++ = v[(idx >> 2) & 3] * s;
    *dst++ = v[(idx >> 4) & 3] * s;
    *dst++ = v[(idx >> 6) & 3] * s;
    return dst;
}
static float *vmul2s(float *dst, const float *v, unsigned idx,
                     unsigned sign, const float *scale) {
    union { float f; uint32_t i; } s0, s1;
    s0.f = s1.f = *scale;
    s0.i ^= (sign >> 1) << 31;
    s1.i ^= sign << 31;
    *dst++ = v[idx & 15] * s0.f;
    *dst++ = v[(idx >> 4) & 15] * s1.f;
    return dst;
}
static float *vmul4s(float *dst, const float *v, unsigned idx,
                     unsigned sign, const float *scale) {
    unsigned nz = idx >> 12;
    union { float f; uint32_t i; } s, t;
    s.f = *scale;

    t.i = s.i ^ (sign & 1U << 31);
    *dst++ = v[idx & 3] * t.f;
    sign <<= nz & 1; nz >>= 1;
    t.i = s.i ^ (sign & 1U << 31);
    *dst++ = v[(idx >> 2) & 3] * t.f;
    sign <<= nz & 1; nz >>= 1;
    t.i = s.i ^ (sign & 1U << 31);
    *dst++ = v[(idx >> 4) & 3] * t.f;
    sign <<= nz & 1;
    t.i = s.i ^ (sign & 1U << 31);
    *dst++ = v[(idx >> 6) & 3] * t.f;
    return dst;
}

/* one codebook symbol -> cb_idx row mapping */
static int spec_vlc(struct abits *b, int book, unsigned *cb_idx) {
    static const uint16_t *codes_tab[11] = {
        codes1, codes2, codes3, codes4, codes5, codes6,
        codes7, codes8, codes9, codes10, codes11
    };
    static const uint8_t *bits_tab[11] = {
        bits1, bits2, bits3, bits4, bits5, bits6,
        bits7, bits8, bits9, bits10, bits11
    };
    static const int nrows[11] = {
        81, 81, 81, 81, 81, 81, 64, 64, 169, 169, 289
    };
    int row;
    if (huff_walk(b, codes_tab[book - 1], bits_tab[book - 1],
                  nrows[book - 1], &row) < 0)
        return -1;
    *cb_idx = ff_aac_codebook_vector_idx[book - 1][row];
    return 0;
}

/* decode_spectrum_and_dequant — float path verbatim */
static int decode_spectrum(struct abits *b, struct ics *ic,
                           const uint8_t *band_type, const float *sf,
                           float *coef, const struct pulse *pulse) {
    int i, k, g, idx = 0;
    const int c = 1024 / ic->num_windows;
    const int *offsets = ic->swb_offset;
    float *coef_base = coef;

    /* zero above max_sfb in every window */
    for (g = 0; g < ic->num_windows; g++)
        memset(coef + g * 128 + offsets[ic->max_sfb], 0,
               sizeof(float) * (size_t)(c - offsets[ic->max_sfb]));

    for (g = 0; g < ic->num_window_groups; g++) {
        unsigned g_len = (unsigned)ic->group_len[g];

        for (i = 0; i < ic->max_sfb; i++, idx++) {
            const unsigned cbt_m1 = (unsigned)band_type[idx] - 1u;
            float *cfo = coef + offsets[i];
            int off_len = offsets[i + 1] - offsets[i];
            unsigned group;

            if (band_type[idx] == ZERO_BT ||
                band_type[idx] == INTENSITY_BT ||
                band_type[idx] == INTENSITY_BT2) {
                for (group = 0; group < g_len; group++, cfo += 128)
                    memset(cfo, 0, (size_t)off_len * sizeof(float));
            } else if (band_type[idx] == NOISE_BT) {
                for (group = 0; group < g_len; group++, cfo += 128) {
                    float band_energy = 0.f, scale;
                    /* lcg_random (aacdec.h): int state wrap */
                    for (k = 0; k < off_len; k++) {
                        noise_state = (int)((unsigned)noise_state * 1664525u +
                                            1013904223u);
                        cfo[k] = (float)noise_state;
                    }
                    for (k = 0; k < off_len; k++)
                        band_energy += cfo[k] * cfo[k];
                    scale = sf[idx] / sqrtf(band_energy);
                    for (k = 0; k < off_len; k++)
                        cfo[k] *= scale;
                }
            } else {
                const float *vq = ff_aac_codebook_vector_vals[cbt_m1];

                switch (cbt_m1 >> 1) {
                case 0: /* books 1-2: signed quads */
                    for (group = 0; group < g_len; group++, cfo += 128) {
                        float *cf = cfo;
                        int len = off_len;
                        do {
                            unsigned cb_idx;
                            if (spec_vlc(b, (int)cbt_m1 + 1, &cb_idx) < 0)
                                return -ZD_EINVAL;
                            cf = vmul4(cf, vq, cb_idx, sf + idx);
                        } while (len -= 4);
                    }
                    break;
                case 1: /* books 3-4: unsigned quads + signs */
                    for (group = 0; group < g_len; group++, cfo += 128) {
                        float *cf = cfo;
                        int len = off_len;
                        do {
                            unsigned nnz, cb_idx;
                            uint32_t bits;
                            if (spec_vlc(b, (int)cbt_m1 + 1, &cb_idx) < 0)
                                return -ZD_EINVAL;
                            nnz = cb_idx >> 8 & 15;
                            bits = nnz ? ab_show(b, (int)nnz) << (32 - nnz) : 0;
                            ab_skip(b, (int)nnz);
                            cf = vmul4s(cf, vq, cb_idx, bits, sf + idx);
                        } while (len -= 4);
                    }
                    break;
                case 2: /* books 5-6: signed pairs */
                    for (group = 0; group < g_len; group++, cfo += 128) {
                        float *cf = cfo;
                        int len = off_len;
                        do {
                            unsigned cb_idx;
                            if (spec_vlc(b, (int)cbt_m1 + 1, &cb_idx) < 0)
                                return -ZD_EINVAL;
                            cf = vmul2(cf, vq, cb_idx, sf + idx);
                        } while (len -= 2);
                    }
                    break;
                case 3:
                case 4: /* books 7-10: unsigned pairs + signs */
                    for (group = 0; group < g_len; group++, cfo += 128) {
                        float *cf = cfo;
                        int len = off_len;
                        do {
                            unsigned nnz, cb_idx, sign;
                            if (spec_vlc(b, (int)cbt_m1 + 1, &cb_idx) < 0)
                                return -ZD_EINVAL;
                            nnz = cb_idx >> 8 & 15;
                            sign = nnz ? ab_show(b, (int)nnz) << (cb_idx >> 12)
                                       : 0;
                            ab_skip(b, (int)nnz);
                            cf = vmul2s(cf, vq, cb_idx, sign, sf + idx);
                        } while (len -= 2);
                    }
                    break;
                default: /* book 11: escapes */
                    for (group = 0; group < g_len; group++, cfo += 128) {
                        float *cf = cfo;
                        uint32_t *icf = (uint32_t *)cf;
                        int len = off_len;
                        do {
                            unsigned nzt, nnz, cb_idx;
                            uint32_t bits;
                            int j;

                            if (spec_vlc(b, 11, &cb_idx) < 0)
                                return -ZD_EINVAL;

                            if (cb_idx == 0x0000) {
                                *icf++ = 0;
                                *icf++ = 0;
                                continue;
                            }

                            nnz = cb_idx >> 12;
                            nzt = cb_idx >> 8;
                            bits = nnz ? ab_show(b, (int)nnz) << (32 - nnz) : 0;
                            ab_skip(b, (int)nnz);

                            for (j = 0; j < 2; j++) {
                                if (nzt & 1u << j) {
                                    uint32_t peek, nbits_esc, n;
                                    /* escape_sequence total < 22 bits */
                                    int lead = 0;
                                    peek = ab_show(b, 22);
                                    while (lead < 22 && ((peek >> (21 - lead)) & 1u))
                                        lead++;
                                    if (lead > 8) {
                                        b->err = 1;
                                        return -ZD_EINVAL;
                                    }
                                    ab_skip(b, lead + 1);
                                    nbits_esc = (uint32_t)lead + 4;
                                    n = (1u << nbits_esc) + ab_show(b, (int)nbits_esc);
                                    ab_skip(b, (int)nbits_esc);
                                    if (n >= 8192) { b->err = 1; return -ZD_EINVAL; }
                                    *icf++ = cbrt_tab[n] | (bits & 1U << 31);
                                    bits <<= 1;
                                } else {
                                    unsigned v = ((const uint32_t *)vq)[cb_idx & 15];
                                    *icf++ = (bits & 1U << 31) | v;
                                    bits <<= !!v;
                                }
                                cb_idx >>= 4;
                            }
                        } while (len -= 2);
                        for (k = 0; k < off_len; k++)
                            cfo[k] *= sf[idx];
                    }
                    break;
                }
            }
        }
        coef += g_len << 7;
    }

    /* pulse data (aacdec_proc_template.c:295) */
    if (pulse) {
        idx = 0;
        for (i = 0; i < pulse->num_pulse; i++) {
            float co = coef_base[pulse->pos[i]];
            while (offsets[idx + 1] <= pulse->pos[i])
                idx++;
            if (band_type[idx] != NOISE_BT && sf[idx]) {
                float ico = (float)-pulse->amp[i];
                if (co) {
                    co /= sf[idx];
                    ico = co / sqrtf(sqrtf(fabsf(co))) +
                          (co > 0 ? -ico : ico);
                }
                coef_base[pulse->pos[i]] =
                    cbrtf(fabsf(ico)) * ico * sf[idx];
            }
        }
    }
    return 0;
}

/* apply_mid_side (aacdec_dsp_template.c:84) */
static void apply_mid_side(struct ics *ic, const uint8_t *bt0, const uint8_t *bt1,
                           const uint8_t *ms_mask, int max_sfb_ste,
                           float *ch0, float *ch1) {
    const int *offsets = ic->swb_offset;
    int g, sfb;
    for (g = 0; g < ic->num_window_groups; g++) {
        for (sfb = 0; sfb < max_sfb_ste; sfb++) {
            const int idxg = g * max_sfb_ste + sfb;
            if (ms_mask[idxg] && bt0[idxg] < NOISE_BT && bt1[idxg] < NOISE_BT) {
                int group, n = offsets[sfb + 1] - offsets[sfb];
                for (group = 0; group < ic->group_len[g]; group++) {
                    float *a = ch0 + group * 128 + offsets[sfb];
                    float *bb = ch1 + group * 128 + offsets[sfb];
                    int k;
                    for (k = 0; k < n; k++) {
                        float t = a[k];
                        a[k] = t + bb[k];
                        bb[k] = t - bb[k];
                    }
                }
            }
        }
        ch0 += ic->group_len[g] * 128;
        ch1 += ic->group_len[g] * 128;
    }
}

static void apply_intensity(struct ics *ic, const uint8_t *band_type1,
                            const float *sf1, const uint8_t *ms_mask,
                            int ms_present, float *coef0, float *coef1) {
    const int *offsets = ic->swb_offset;
    int g, sfb;
    for (g = 0; g < ic->num_window_groups; g++) {
        for (sfb = 0; sfb < ic->max_sfb; sfb++) {
            const int idx = g * ic->max_sfb + sfb;
            int bt = band_type1[idx];
            if (bt == INTENSITY_BT || bt == INTENSITY_BT2) {
                int c = -1 + 2 * (bt - 14);
                float scale;
                int group, n;
                if (ms_present)
                    c *= 1 - 2 * ms_mask[idx];
                scale = (float)c * sf1[idx];
                n = offsets[sfb + 1] - offsets[sfb];
                for (group = 0; group < ic->group_len[g]; group++) {
                    float *src = coef0 + group * 128 + offsets[sfb];
                    float *dst = coef1 + group * 128 + offsets[sfb];
                    int k;
                    for (k = 0; k < n; k++)
                        dst[k] = src[k] * scale;
                }
            }
        }
        coef0 += ic->group_len[g] * 128;
        coef1 += ic->group_len[g] * 128;
    }
}

/* ---------------- IMDCT + windowing (spec + fmul_window) ------------ */
/* vector_fmul_window semantics (fdsp):
 *   dst[i]        = src0[i]*win[2len-1-i] + src1[i]*win[i]
 *   dst[2len-1-i] = src0[i]*win[i]        - src1[i]*win[2len-1-i]
 */
/* vector_fmul_window (float_dsp.c) verbatim:
 *   dst[i]        = src0[i]*win[2len-1-i] - src1[len-1-i]*win[i]
 *   dst[2len-1-i] = src0[i]*win[i]       + src1[len-1-i]*win[2len-1-i] */
static void fmul_window(float *dst, const float *src0, const float *src1,
                        const float *win, int len) {
    int i;
    for (i = 0; i < len; i++) {
        float w0 = win[i], w1 = win[2 * len - 1 - i];
        float s0 = src0[i], s1 = src1[len - 1 - i];
        dst[i] = s0 * w1 - s1 * w0;
        dst[2 * len - 1 - i] = s0 * w0 + s1 * w1;
    }
}

/* av_tx folded output (verified against ffmpeg decode):
 *   buf[i]       = x[M/2-1-i] / M   (i < M/2)
 *   buf[M/2 + i] = -x[M + i]  / M   (i < M/2)
 * in s16 domain (scale 1/(M*32768) folded in). */
static void imdct_fold(float *buf, const float *in, int M) {
    int i, k;
    const int N = 2 * M;
    const double piN = M_PI / (2.0 * N);
    const float sc = 1.0f / (float)M;
    for (i = 0; i < M / 2; i++) {
        double s = 0.0;
        double a = piN * (2 * (M / 2 - 1 - i) + 1 + M);
        for (k = 0; k < M; k++)
            s += (double)in[k] * cos(a * (2 * k + 1));
        buf[i] = (float)s * sc;
    }
    for (i = 0; i < M / 2; i++) {
        double s = 0.0;
        double a = piN * (2 * (M + i) + 1 + M);
        for (k = 0; k < M; k++)
            s += (double)in[k] * cos(a * (2 * k + 1));
        buf[M / 2 + i] = -(float)s * sc;
    }
}

/* imdct_and_windowing (aacdec_dsp_template.c:356) verbatim layout */
static void imdct_and_windowing(struct zaac_ctx *c, int ch, struct ics *ic,
                                int prev_seq, int prev_shape) {
    float *in = c->spec[ch];
    float *out = c->overlap[ch] + 1024; /* scratch: out area */
    float *saved = c->overlap[ch];      /* 512-float folded tail */
    float *buf = c->mdct[ch];           /* 1024-float folded imdct */
    float temp[128];
    int i;

    const float *swindow = ic->use_kb[0] ? kbd_short : sine_short;
    const float *lwindow_prev = prev_shape ? kbd_long : sine_long;
    const float *swindow_prev = prev_shape ? kbd_short : sine_short;

    /* imdct */
    if (ic->win_seq == 2) {
        for (i = 0; i < 1024; i += 128)
            imdct_fold(buf + i, in + i, 128);
    } else {
        imdct_fold(buf, in, 1024);
    }

    /* window overlapping: long-to-long iff prev in {0,3} and cur in {0,1} */
    if ((prev_seq == 0 || prev_seq == 3) &&
        (ic->win_seq == 0 || ic->win_seq == 1)) {
        fmul_window(out, saved, buf, lwindow_prev, 512);
    } else {
        memcpy(out, saved, 448 * sizeof(float));
        if (ic->win_seq == 2) {
            fmul_window(out + 448 + 0 * 128, saved + 448, buf + 0 * 128, swindow_prev, 64);
            fmul_window(out + 448 + 1 * 128, buf + 0 * 128 + 64, buf + 1 * 128, swindow, 64);
            fmul_window(out + 448 + 2 * 128, buf + 1 * 128 + 64, buf + 2 * 128, swindow, 64);
            fmul_window(out + 448 + 3 * 128, buf + 2 * 128 + 64, buf + 3 * 128, swindow, 64);
            fmul_window(temp, buf + 3 * 128 + 64, buf + 4 * 128, swindow, 64);
            memcpy(out + 448 + 4 * 128, temp, 64 * sizeof(float));
        } else {
            fmul_window(out + 448, saved + 448, buf, swindow_prev, 64);
            memcpy(out + 576, buf + 64, 448 * sizeof(float));
        }
    }

    /* buffer update */
    if (ic->win_seq == 2) {
        memcpy(saved, temp + 64, 64 * sizeof(float));
        fmul_window(saved + 64, buf + 4 * 128 + 64, buf + 5 * 128, swindow, 64);
        fmul_window(saved + 192, buf + 5 * 128 + 64, buf + 6 * 128, swindow, 64);
        fmul_window(saved + 320, buf + 6 * 128 + 64, buf + 7 * 128, swindow, 64);
        memcpy(saved + 448, buf + 7 * 128 + 64, 64 * sizeof(float));
    } else if (ic->win_seq == 1) { /* LONG_START_SEQUENCE */
        memcpy(saved, buf + 512, 448 * sizeof(float));
        memcpy(saved + 448, buf + 7 * 128 + 64, 64 * sizeof(float));
    } else { /* LONG_STOP or ONLY_LONG */
        memcpy(saved, buf + 512, 512 * sizeof(float));
    }
}

/* ---------------- frame decode -------------------------------------- */
int zaac_init(struct zaac_ctx *c, uint32_t sample_rate, uint8_t channels) {
    int i;
    if (!c || channels == 0 || channels > ZAAC_MAX_CH) return -ZD_EINVAL;
    memset(c, 0, sizeof(*c));
    c->sample_rate = sample_rate;
    c->channels = channels;
    c->profile = 1;
    c->frame_len = 1024;
    noise_state = 0x1f2e3d4c;
    for (i = 0; i < 13; ++i) if (sr_table[i] == sample_rate) { c->sr_idx = (uint8_t)i; break; }
    rt_init();
    return 0;
}

struct chan_dec {
    struct ics ic;
    uint8_t band_type[8 * ZAAC_MAX_SFB];
    int sfo[8 * ZAAC_MAX_SFB];
    float sf[8 * ZAAC_MAX_SFB];
};

/* individual_channel_stream (aacdec.c:1843) */
static int decode_ics(struct zaac_ctx *c, struct abits *b, int ch,
                      int common_window, struct chan_dec *cd,
                      struct pulse *pulse, struct tns *tns_out) {
    struct ics *ic = &cd->ic;
    unsigned global_gain;
    int pulse_present = 0;

    global_gain = ab_get(b, 8);
    if (!common_window) {
        if (parse_ics_info(b, ic, ch, c) < 0) return -ZD_EINVAL;
    }
    if (parse_sections(b, ic, cd->band_type) < 0) return -ZD_EINVAL;
    if (parse_scalefactors(b, ic, cd->band_type, cd->sfo, global_gain) < 0)
        return -ZD_EINVAL;
    dequant_scalefactors(ic, cd->band_type, cd->sfo, cd->sf);

    if ((pulse_present = (int)ab_get(b, 1))) {
        if (parse_pulses(b, pulse, ic->swb_offset, ic->num_swb) < 0)
            return -ZD_EINVAL;
    } else {
        pulse->num_pulse = 0;
    }
    tns_out->present = (int)ab_get(b, 1);
    if (tns_out->present) {
        if (parse_tns(b, tns_out, ic) < 0) return -ZD_EINVAL;
    }
    if (ab_get(b, 1)) { /* gain_control_data_present: not LC */
        b->err = 1;
        return -ZD_EINVAL;
    }
    if (decode_spectrum(b, ic, cd->band_type, cd->sf, c->spec[ch],
                        pulse_present ? pulse : NULL) < 0)
        return -ZD_EINVAL;
    return 0;
}

static int decode_raw(struct zaac_ctx *c, struct abits *b) {
    int id, nch = 0;
    struct chan_dec cd[2];
    struct pulse pulse[2];
    struct tns tns[2];
    int ms_present = 0;
    int common_win = 0;
    int max_sfb_ste = 0;

    memset(cd, 0, sizeof(cd));
    memset(tns, 0, sizeof(tns));
    for (;;) {
        if (b->err) return -ZD_EINVAL;
        if (!ab_more(b)) break;
        id = (int)ab_get(b, 3);
        if (id == 7) break; /* ID_END */
        if (id == 1) { /* CPE */
            if (nch != 0) return -ZD_EINVAL;
            ab_get(b, 4); /* element_instance_tag */
            common_win = (int)ab_get(b, 1);
            if (common_win) {
                if (parse_ics_info(b, &cd[0].ic, 0, c) < 0) return -ZD_EINVAL;
                cd[1].ic = cd[0].ic;
                cd[1].ic.use_kb[1] = c->win_shape[1];
                ms_present = (int)ab_get(b, 2);
                if (ms_present == 3) return -ZD_EINVAL;
                max_sfb_ste = cd[0].ic.max_sfb;
                if (ms_present == 1) {
                    int max_idx = cd[0].ic.num_window_groups * cd[0].ic.max_sfb;
                    int i;
                    if (max_idx > 8 * ZAAC_MAX_SFB) return -ZD_EINVAL;
                    for (i = 0; i < max_idx; ++i)
                        c->ms_mask[i] = (uint8_t)ab_get(b, 1);
                } else if (ms_present == 2) {
                    int max_idx = cd[0].ic.num_window_groups * cd[0].ic.max_sfb;
                    if (max_idx > 8 * ZAAC_MAX_SFB) return -ZD_EINVAL;
                    memset(c->ms_mask, 1, (size_t)max_idx);
                }
            }
            if (decode_ics(c, b, 0, common_win, &cd[0], &pulse[0], &tns[0]) < 0)
                return -ZD_EINVAL;
            if (decode_ics(c, b, 1, common_win, &cd[1], &pulse[1], &tns[1]) < 0)
                return -ZD_EINVAL;
            nch = 2;
        } else if (id == 0) { /* SCE */
            if (nch != 0) return -ZD_EINVAL;
            ab_get(b, 4);
            if (decode_ics(c, b, 0, 0, &cd[0], &pulse[0], &tns[0]) < 0)
                return -ZD_EINVAL;
            nch = 1;
        } else if (id == 3) { /* LFE */
            ab_get(b, 4);
            if (decode_ics(c, b, 0, 0, &cd[0], &pulse[0], &tns[0]) < 0)
                return -ZD_EINVAL;
            nch = 1;
        } else if (id == 6) { /* ID_FIL: fill_element */
            int cnt = (int)ab_get(b, 4);
            int i;
            if (cnt == 15) cnt += (int)ab_get(b, 8) - 1;
            for (i = 0; i < cnt; ++i) ab_get(b, 8);
        } else if (id == 4 || id == 5 || id == 2) { /* DSE / PCE / CCE */
            int cnt, i;
            if (id == 5) { /* PCE */
                ab_align(b);
                ab_get(b, 2); /* element_instance_tag + object_type */
                for (i = 0; i < 2; ++i) ab_get(b, 4);
                cnt = (int)ab_get(b, 4) + 1;
                ab_get(b, 4);
                cnt += 1 + (int)ab_get(b, 4);
                ab_get(b, 2);
                {
                    int ncpe = (int)ab_get(b, 4);
                    int ncc = (int)ab_get(b, 3);
                    ab_get(b, 4);
                    ab_get(b, 2);
                    ab_get(b, 2 + 3 + 4);
                    (void)ncpe; (void)ncc;
                }
                ab_align(b);
                cnt = (int)ab_get(b, 8);
                for (i = 0; i < cnt; ++i) ab_get(b, 8);
            } else if (id == 4) {
                ab_get(b, 4); /* tag */
                cnt = (int)ab_get(b, 8);
                if (cnt == 255) cnt += (int)ab_get(b, 8);
                for (i = 0; i < cnt; ++i) ab_get(b, 8);
                ab_align(b);
            } else {
                ab_get(b, 4); /* tag */
                ab_get(b, 1); /* ind_sw_cce_flag */
                cnt = (int)ab_get(b, 4);
                for (i = 0; i < cnt; ++i) ab_get(b, 4);
                ab_get(b, 2); /* coupling_point */
                ab_get(b, 1);
                cnt = (int)ab_get(b, 4);
                (void)cnt;
                ab_get(b, 1);
            }
        } else {
            b->err = 1;
            return -ZD_EINVAL;
        }
    }
    if (b->err) return -ZD_EINVAL;
    if (nch == 0) return 0;

    /* stereo tools (decode_cpe tail) */
    if (nch == 2) {
        if (common_win && ms_present) {
            int mste = max_sfb_ste ? max_sfb_ste : cd[0].ic.max_sfb;
            apply_mid_side(&cd[0].ic, cd[0].band_type, cd[1].band_type,
                           c->ms_mask, mste, c->spec[0], c->spec[1]);
        }
        apply_intensity(&cd[1].ic, cd[1].band_type, cd[1].sf, c->ms_mask,
                        ms_present, c->spec[0], c->spec[1]);
    }

    /* TNS (after MS/IS) */
    {
        int ch;
        for (ch = 0; ch < nch; ++ch)
            if (tns[ch].present)
                apply_tns(c->spec[ch], &tns[ch], &cd[ch].ic);
    }

    /* imdct + windowing per channel */
    {
        int ch;
        for (ch = 0; ch < nch; ++ch) {
            int prev_seq = c->win_seq[ch], prev_shape = c->win_shape[ch];
            imdct_and_windowing(c, ch, &cd[ch].ic, prev_seq, prev_shape);
            c->win_seq[ch] = (uint8_t)cd[ch].ic.win_seq;
            c->win_shape[ch] = (uint8_t)cd[ch].ic.win_shape;
        }
    }

    /* output: overlap[ch] + 1024 holds the 1024 s16-domain samples */
    {
        int i;
        c->channels = (uint8_t)nch;
        c->pcm_samples = ZAAC_FRAME;
        if (nch == 1) {
            float *o = c->overlap[0] + 1024;
            for (i = 0; i < ZAAC_FRAME; ++i) {
                float v = o[i];
                if (v > 32767.f) v = 32767.f;
                if (v < -32768.f) v = -32768.f;
                c->pcm[i] = (int16_t)(v < 0 ? v - 0.5f : v + 0.5f);
            }
        } else {
            float *o0 = c->overlap[0] + 1024, *o1 = c->overlap[1] + 1024;
            for (i = 0; i < ZAAC_FRAME; ++i) {
                float v;
                v = o0[i];
                if (v > 32767.f) v = 32767.f;
                if (v < -32768.f) v = -32768.f;
                c->pcm[2 * i] = (int16_t)(v < 0 ? v - 0.5f : v + 0.5f);
                v = o1[i];
                if (v > 32767.f) v = 32767.f;
                if (v < -32768.f) v = -32768.f;
                c->pcm[2 * i + 1] = (int16_t)(v < 0 ? v - 0.5f : v + 0.5f);
            }
        }
    }
    return 1;
}

int zaac_decode(struct zaac_ctx *c, const uint8_t *data, uint32_t len) {
    struct abits b;
    uint32_t off = 0;
    if (!c || !data || len < 2) return -ZD_EINVAL;
    if (data[0] == 0xFF && (data[1] & 0xF0) == 0xF0) {
        /* ADTS header (5 or 7 bytes) */
        uint32_t hlen = (data[1] & 0x01) ? 7 : 9;
        uint32_t frame_len;
        int profile, sr_idx, ch;
        if (len < hlen) return -ZD_EINVAL;
        profile = ((data[2] >> 6) & 3) + 1;
        sr_idx = (data[2] >> 2) & 0x0f;
        ch = ((data[2] & 1) << 2) | ((data[3] >> 6) & 3);
        frame_len = ((uint32_t)(data[3] & 3) << 11) | ((uint32_t)data[4] << 3) |
                    ((data[5] >> 5) & 7);
        if (profile != 2) return -ZD_EINVAL; /* ADTS profile 1 = AAC-LC */
        if (frame_len > len) return -ZD_EINVAL;
        if (sr_idx > 12) return -ZD_EINVAL;
        c->sr_idx = (uint8_t)sr_idx;
        c->sample_rate = sr_table[sr_idx];
        if (ch == 0) return -ZD_EINVAL;
        c->channels = (uint8_t)(ch > 2 ? 2 : ch);
        off = hlen;
        ab_init(&b, data + off, frame_len - hlen);
    } else {
        ab_init(&b, data, len);
    }
    return decode_raw(c, &b);
}
