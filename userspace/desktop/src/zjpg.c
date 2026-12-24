/* zjpg.c — baseline JPEG decoder for ZeroBrowser (freestanding).
 *
 * SOF0 (baseline sequential) only, 8-bit, 1 or 3 components, any chroma
 * subsampling (h/v sampling factors 1..4), restart markers (DRI/RST).
 * Huffman tables, dequantization + zigzag, 8x8 IDCT, YCbCr->RGB.
 * Progressive (SOF2) and arithmetic-coded JPEGs are rejected (-ZD_EINVAL).
 */
#include "zeroos/desktop/zimage.h"
#include "zeroos/desktop/zwebp.h"
#include "zeroos/desktop/zgif.h"
#include "zeroos/desktop/common.h"

static void zj_memset(void *d, int v, size_t n) {
    uint8_t *p = (uint8_t *)d;
    while (n--)
        *p++ = (uint8_t)v;
}
static void zj_memcpy(void *d, const void *s, size_t n) {
    uint8_t *a = (uint8_t *)d;
    const uint8_t *b = (const uint8_t *)s;
    while (n--)
        *a++ = *b++;
}

/* ---- zig-zag order --------------------------------------------------- */

static const uint8_t zj_zigzag[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

/* ---- bit reader (with byte stuffing) ---------------------------------- */

struct zj_br {
    const uint8_t *p;
    uint32_t len, pos;
    uint32_t buf;
    int cnt;
};

static int zj_bit(struct zj_br *b) {
    if (b->cnt == 0) {
        if (b->pos >= b->len)
            return -1;
        b->buf = b->p[b->pos++];
        if (b->buf == 0xff) {
            if (b->pos >= b->len)
                return -1;
            if (b->p[b->pos] == 0x00)
                b->pos++; /* stuffed zero byte */
            else
                return -2; /* marker hit */
        }
        b->cnt = 8;
    }
    b->cnt--;
    return (int)((b->buf >> b->cnt) & 1);
}

static int zj_bits(struct zj_br *b, int n) {
    int v = 0;
    while (n--) {
        int bit = zj_bit(b);
        if (bit < 0)
            return -1;
        v = (v << 1) | bit;
    }
    return v;
}

static void zj_align(struct zj_br *b) {
    b->cnt = 0;
    b->buf = 0;
}

/* ---- Huffman tables --------------------------------------------------- */

struct zj_huff {
    int valid;
    /* real libjpeg tables contain 16-bit codes (up to 65535):
     * these MUST be 32-bit or long codes wrap and decode fails */
    int32_t mincode[17], maxcode[17];
    int32_t valptr[17];
    int nvals;
    uint8_t vals[256];
};

static int zj_huff_build(struct zj_huff *h, const uint8_t *counts,
                         const uint8_t *vals, int nvals) {
    int i, j, k = 0, code = 0;
    h->valid = 1;
    h->nvals = nvals;
    zj_memcpy(h->vals, vals, (size_t)nvals);
    for (i = 1; i <= 16; ++i) {
        h->valptr[i] = k;
        h->mincode[i] = code;
        for (j = 0; j < counts[i - 1]; ++j) {
            if (k >= nvals)
                return -1;
            code++;
            k++;
        }
        h->maxcode[i] = code - 1;
        code <<= 1;
    }
    return 0;
}

static int zj_huff_decode(struct zj_br *b, const struct zj_huff *h) {
    int code = 0, len, first = 1;
    (void)first;
    for (len = 1; len <= 16; ++len) {
        int bit = zj_bit(b);
        if (bit < 0)
            return -1;
        code = (code << 1) | bit;
        if (code <= h->maxcode[len]) {
            int idx = h->valptr[len] + (code - h->mincode[len]);
            if (idx < 0 || idx >= h->nvals)
                return -1;
            return h->vals[idx];
        }
    }
    return -1;
}

/* ---- JPEG state ------------------------------------------------------- */

struct zj_comp {
    int id;
    int hs, vs;         /* sampling factors */
    int qid;            /* quant table id */
    int dcid, acid;     /* huffman table ids */
    int dc_pred;
    int width, height;  /* component size in blocks (padded) */
};

struct zj_state {
    int32_t w, h;
    int ncomp;
    struct zj_comp comp[3];
    int hmax, vmax;
    uint8_t qtab[4][64];
    struct zj_huff dc_huff[4], ac_huff[4];
    int restart_interval;
    /* component plane pointers (into caller buffer? no — into static) */
    uint8_t *plane[3]; /* full-res per-component after upsample? no: raw */
    int plane_w[3], plane_h[3];
};

/* 8x8 IDCT (direct, double precision — simple and correct) */
static double zj_cos(double x) {
    const double pi = 3.14159265358979323846;
    while (x > pi) x -= 2 * pi;
    while (x < -pi) x += 2 * pi;
    x += pi / 2; /* cos = sin(x + pi/2) */
    {
        double t = x, s = x;
        int i;
        for (i = 1; i <= 8; ++i) {
            t = -t * x * x / ((2 * i) * (2 * i + 1));
            s += t;
        }
        return s;
    }
}

static void zj_idct(const int16_t coef[64], uint8_t *out, int stride) {
    static const double pi = 3.14159265358979323846;
    double cosv[8][8];
    int u, v, x, y;
    for (u = 0; u < 8; ++u)
        for (x = 0; x < 8; ++x)
            cosv[u][x] = (u == 0 ? 0.7071067811865476 : 1.0) *
                         zj_cos((2 * x + 1) * u * pi / 16.0);
    for (y = 0; y < 8; ++y) {
        for (x = 0; x < 8; ++x) {
            double s = 0;
            for (v = 0; v < 8; ++v)
                for (u = 0; u < 8; ++u)
                    s += coef[v * 8 + u] * cosv[u][x] * cosv[v][y];
            s = s / 4.0 + 128.0;
            if (s < 0) s = 0;
            if (s > 255) s = 255;
            out[y * stride + x] = (uint8_t)(s + 0.5);
        }
    }
}

/* ---- decode one 8x8 block for a component ----------------------------- */

static int zj_block(struct zj_state *s, struct zj_br *b, struct zj_comp *c,
                    uint8_t *dst, int stride, int16_t coef[64]) {
    int t, diff, k = 1;
    const struct zj_huff *dch = &s->dc_huff[c->dcid];
    const struct zj_huff *ach = &s->ac_huff[c->acid];
    zj_memset(coef, 0, 64 * sizeof(int16_t));
    t = zj_huff_decode(b, dch);
    if (t < 0)
        return -1;
    if (t > 15)
        return -1;
    diff = t ? zj_bits(b, t) : 0;
    if (diff < 0)
        return -1;
    if (t && diff < (1 << (t - 1)))
        diff = diff - (1 << t) + 1;
    c->dc_pred += diff;
    coef[0] = (int16_t)c->dc_pred;
    while (k < 64) {
        int rs = zj_huff_decode(b, ach);
        int r, sz;
        if (rs < 0)
            return -1;
        r = rs >> 4;
        sz = rs & 15;
        if (sz == 0) {
            if (rs == 0)
                break; /* EOB */
            k += 16;  /* ZRL */
            continue;
        }
        k += r;
        if (k >= 64)
            return -1;
        {
            int v = zj_bits(b, sz);
            if (v < 0)
                return -1;
            if (v < (1 << (sz - 1)))
                v = v - (1 << sz) + 1;
            coef[zj_zigzag[k]] = (int16_t)v;
        }
        k++;
    }
    /* dequantize: coef[] is already in natural order (stored through the
     * zigzag map during entropy decode) and qtab[] is natural order too */
    {
        int16_t nat[64];
        int i;
        zj_memset(nat, 0, sizeof(nat));
        for (i = 0; i < 64; ++i)
            nat[i] = (int16_t)(coef[i] * s->qtab[c->qid][i]);
        zj_idct(nat, dst, stride);
    }
    return 0;
}

/* ---- main decode ------------------------------------------------------ */

/* plane storage: component samples at NATIVE (subsampled) resolution.
 * max image 4096x4096; planes live in one static pool sized for
 * 3 planes of 4096x4096 bytes worst case... that's 48MB; cap at
 * 2048x2048 per plane (12MB pool).  Bigger images are rejected. */
#define ZJ_MAX_DIM 4096
static uint8_t zj_pool[3 * 2048 * 2048];

int zjpg_decode(const uint8_t *data, uint32_t len, uint32_t *out,
                int32_t *out_w, int32_t *out_h) {
    struct zj_state st;
    struct zj_br br;
    uint32_t pos;
    int got_sof = 0, got_sos = 0, i, j;
    int16_t coef[64];
    zj_memset(&st, 0, sizeof(st));
    if (len < 4 || data[0] != 0xff || data[1] != 0xd8)
        return -1;
    pos = 2;
    while (pos + 2 <= len) {
        uint8_t m;
        uint32_t mlen;
        if (data[pos] != 0xff) {
            pos++;
            continue;
        }
        m = data[pos + 1];
        pos += 2;
        if (m == 0xd8 || m == 0x01 || (m >= 0xd0 && m <= 0xd7))
            continue;
        if (m == 0xd9)
            break;
        if (pos + 2 > len)
            return -1;
        mlen = ((uint32_t)data[pos] << 8) | data[pos + 1];
        if (mlen < 2 || pos + mlen > len)
            return -1;
        {
            const uint8_t *seg = data + pos + 2;
            uint32_t slen = mlen - 2;
            if (m == 0xdb) { /* DQT */
                uint32_t o = 0;
                while (o < slen) {
                    int pq = seg[o] >> 4, tq = seg[o] & 15, k;
                    if (o + 1 + 64 > slen || pq != 0 || tq > 3)
                        return -1;
                    for (k = 0; k < 64; ++k)
                        st.qtab[tq][zj_zigzag[k]] = seg[o + 1 + k];
                    o += 65;
                }
            } else if (m == 0xc4) { /* DHT */
                uint32_t o = 0;
                while (o + 17 <= slen) {
                    int tc = seg[o] >> 4, th = seg[o] & 15;
                    int nvals = 0, k;
                    const uint8_t *counts = seg + o + 1;
                    for (k = 0; k < 16; ++k)
                        nvals += counts[k];
                    if (th > 3 || o + 17 + (uint32_t)nvals > slen)
                        return -1;
                    if (tc == 0) {
                        if (zj_huff_build(&st.dc_huff[th], counts,
                                          seg + o + 17, nvals) < 0)
                            return -1;
                    } else if (tc == 1) {
                        if (zj_huff_build(&st.ac_huff[th], counts,
                                          seg + o + 17, nvals) < 0)
                            return -1;
                    } else
                        return -1;
                    o += 17 + (uint32_t)nvals;
                }
            } else if (m == 0xdd) { /* DRI */
                if (slen < 2)
                    return -1;
                st.restart_interval = (seg[0] << 8) | seg[1];
            } else if (m == 0xc0) { /* SOF0 baseline */
                int prec;
                if (slen < 6)
                    return -1;
                prec = seg[0];
                st.h = ((int32_t)seg[1] << 8) | seg[2];
                st.w = ((int32_t)seg[3] << 8) | seg[4];
                st.ncomp = seg[5];
                if (prec != 8 || st.w <= 0 || st.h <= 0 ||
                    st.w > ZJ_MAX_DIM || st.h > ZJ_MAX_DIM ||
                    (st.ncomp != 1 && st.ncomp != 3) ||
                    slen < (uint32_t)(6 + st.ncomp * 3))
                    return -1;
                st.hmax = 1;
                st.vmax = 1;
                for (i = 0; i < st.ncomp; ++i) {
                    st.comp[i].id = seg[6 + i * 3];
                    st.comp[i].hs = seg[7 + i * 3] >> 4;
                    st.comp[i].vs = seg[7 + i * 3] & 15;
                    st.comp[i].qid = seg[8 + i * 3];
                    if (st.comp[i].hs < 1 || st.comp[i].hs > 4 ||
                        st.comp[i].vs < 1 || st.comp[i].vs > 4 ||
                        st.comp[i].qid > 3)
                        return -1;
                    if (st.comp[i].hs > st.hmax)
                        st.hmax = st.comp[i].hs;
                    if (st.comp[i].vs > st.vmax)
                        st.vmax = st.comp[i].vs;
                }
                got_sof = 1;
            } else if (m == 0xc2 || m == 0xc1 || m == 0xc3 || m == 0xc5 ||
                       m == 0xc6 || m == 0xc7 || m == 0xc9 || m == 0xca ||
                       m == 0xcb || m == 0xcd || m == 0xce || m == 0xcf) {
                return -1; /* progressive/extended/lossless: not supported */
            } else if (m == 0xda) { /* SOS */
                int ns;
                if (!got_sof || slen < 1)
                    return -1;
                ns = seg[0];
                if (ns != st.ncomp || slen < (uint32_t)(1 + ns * 2))
                    return -1;
                for (i = 0; i < ns; ++i) {
                    int id = seg[1 + i * 2];
                    for (j = 0; j < st.ncomp; ++j)
                        if (st.comp[j].id == id) {
                            st.comp[j].dcid = seg[2 + i * 2] >> 4;
                            st.comp[j].acid = seg[2 + i * 2] & 15;
                            break;
                        }
                    if (j == st.ncomp || st.comp[j].dcid > 3 ||
                        st.comp[j].acid > 3)
                        return -1;
                }
                got_sos = 1;
                pos += mlen;
                break; /* entropy-coded data follows */
            }
        }
        pos += mlen;
    }
    if (!got_sof || !got_sos)
        return -1;
    if (out_w)
        *out_w = st.w;
    if (out_h)
        *out_h = st.h;
    /* allocate component planes from the static pool (padded to MCU) */
    {
        int mcu_w = st.hmax * 8, mcu_h = st.vmax * 8;
        int32_t mcus_x = (st.w + mcu_w - 1) / mcu_w;
        int32_t mcus_y = (st.h + mcu_h - 1) / mcu_h;
        uint32_t pool_off = 0;
        for (i = 0; i < st.ncomp; ++i) {
            struct zj_comp *c = &st.comp[i];
            c->width = mcus_x * c->hs;  /* blocks per row */
            c->height = mcus_y * c->vs;
            st.plane_w[i] = c->width * 8;
            st.plane_h[i] = c->height * 8;
            if ((uint64_t)st.plane_w[i] * (uint64_t)st.plane_h[i] > 2048u * 2048u)
                return -1;
            st.plane[i] = zj_pool + pool_off;
            pool_off += (uint32_t)st.plane_w[i] * (uint32_t)st.plane_h[i];
            if (pool_off > sizeof(zj_pool))
                return -1;
        }
        /* entropy decode MCU by MCU */
        br.p = data + pos;
        br.len = len - pos;
        br.pos = 0;
        br.buf = 0;
        br.cnt = 0;
        {
            int32_t mx, my;
            int restart_cnt = 0;
            for (my = 0; my < mcus_y; ++my) {
                for (mx = 0; mx < mcus_x; ++mx) {
                    if (st.restart_interval &&
                        restart_cnt == st.restart_interval) {
                        zj_align(&br);
                        /* skip RST marker */
                        while (br.pos < br.len &&
                               !(br.p[br.pos] == 0xff &&
                                 br.pos + 1 < br.len &&
                                 br.p[br.pos + 1] >= 0xd0 &&
                                 br.p[br.pos + 1] <= 0xd7))
                            br.pos++;
                        if (br.pos + 2 <= br.len)
                            br.pos += 2;
                        for (i = 0; i < st.ncomp; ++i)
                            st.comp[i].dc_pred = 0;
                        restart_cnt = 0;
                    }
                    for (i = 0; i < st.ncomp; ++i) {
                        struct zj_comp *c = &st.comp[i];
                        int bx, by;
                        for (by = 0; by < c->vs; ++by) {
                            for (bx = 0; bx < c->hs; ++bx) {
                                int px = (mx * c->hs + bx) * 8;
                                int py = (my * c->vs + by) * 8;
                                if (zj_block(&st, &br, c,
                                             st.plane[i] + (size_t)py * st.plane_w[i] + px,
                                             st.plane_w[i], coef) < 0)
                                    return -1;
                            }
                        }
                    }
                    restart_cnt++;
                }
            }
        }
    }
    /* colour convert with chroma upsampling */
    for (i = 0; i < st.h; ++i) {
        for (j = 0; j < st.w; ++j) {
            int yv, cb = 128, cr = 128, r, g, bl;
            if (st.ncomp == 1) {
                yv = st.plane[0][(size_t)i * st.plane_w[0] + j];
            } else {
                struct zj_comp *cy = &st.comp[0];
                int xi = j * cy->hs / st.hmax, yi = i * cy->vs / st.vmax;
                yv = st.plane[0][(size_t)yi * st.plane_w[0] + xi];
                {
                    int ci;
                    for (ci = 1; ci < 3; ++ci) {
                        struct zj_comp *cc = &st.comp[ci];
                        int hs = cc->hs, vs = cc->vs;
                        int v;
                        if (hs == st.hmax && vs == st.vmax) {
                            /* 4:4:4 — direct */
                            int x2 = j * hs / st.hmax, y2 = i * vs / st.vmax;
                            if (x2 >= st.plane_w[ci]) x2 = st.plane_w[ci] - 1;
                            if (y2 >= st.plane_h[ci]) y2 = st.plane_h[ci] - 1;
                            v = st.plane[ci][(size_t)y2 * st.plane_w[ci] + x2];
                        } else if (st.hmax == 2 && st.vmax == 2 && hs == 1 &&
                                   vs == 1) {
                            /* 4:2:0 — libjpeg-style triangle 9/3/3/1 */
                            int cx = j >> 1, cyy = i >> 1;
                            int nx = cx + ((j & 1) ? 1 : -1);
                            int ny = cyy + ((i & 1) ? 1 : -1);
                            int nc = cx + ((j & 1) ? 1 : -1);
                            int ncy = cyy + ((i & 1) ? 1 : -1);
                            const uint8_t *pl = st.plane[ci];
                            int pw = st.plane_w[ci], phh = st.plane_h[ci];
                            int c00, cxx, cyy2, cxy;
                            if (cx >= pw) cx = pw - 1;
                            if (cyy >= phh) cyy = phh - 1;
                            if (nx < 0) nx = 0;
                            if (nx >= pw) nx = pw - 1;
                            if (ny < 0) ny = 0;
                            if (ny >= phh) ny = phh - 1;
                            if (nc < 0) nc = 0;
                            if (nc >= pw) nc = pw - 1;
                            if (ncy < 0) ncy = 0;
                            if (ncy >= phh) ncy = phh - 1;
                            c00 = pl[(size_t)cyy * pw + cx];
                            cxx = pl[(size_t)cyy * pw + nx];
                            cyy2 = pl[(size_t)ny * pw + cx];
                            cxy = pl[(size_t)ncy * pw + nc];
                            v = (9 * c00 + 3 * cxx + 3 * cyy2 + cxy + 8) >> 4;
                        } else if (st.hmax == 2 && st.vmax == 1 && hs == 1 &&
                                   vs == 1) {
                            /* 4:2:2 — horizontal triangle (3/1)/4 */
                            int cx = j >> 1, cyy = i;
                            int nx = cx + ((j & 1) ? 1 : -1);
                            const uint8_t *pl = st.plane[ci];
                            int pw = st.plane_w[ci], phh = st.plane_h[ci];
                            int c00, cxx;
                            if (cx >= pw) cx = pw - 1;
                            if (cyy >= phh) cyy = phh - 1;
                            if (nx < 0) nx = 0;
                            if (nx >= pw) nx = pw - 1;
                            c00 = pl[(size_t)cyy * pw + cx];
                            cxx = pl[(size_t)cyy * pw + nx];
                            v = (3 * c00 + cxx + 2) >> 2;
                        } else {
                            /* generic nearest fallback */
                            int x2 = j * hs / st.hmax, y2 = i * vs / st.vmax;
                            if (x2 >= st.plane_w[ci]) x2 = st.plane_w[ci] - 1;
                            if (y2 >= st.plane_h[ci]) y2 = st.plane_h[ci] - 1;
                            v = st.plane[ci][(size_t)y2 * st.plane_w[ci] + x2];
                        }
                        if (ci == 1)
                            cb = v;
                        else
                            cr = v;
                    }
                }
            }
            /* YCbCr -> RGB (BT.601 full-range JPEG) */
            {
                int c = yv, d = cb - 128, e = cr - 128;
                r = c + (359 * e) / 256;
                g = c - (88 * d + 183 * e) / 256;
                bl = c + (454 * d) / 256;
                if (r < 0) r = 0;
                if (r > 255) r = 255;
                if (g < 0) g = 0;
                if (g > 255) g = 255;
                if (bl < 0) bl = 0;
                if (bl > 255) bl = 255;
                out[(size_t)i * (size_t)st.w + j] =
                    ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
        }
    }
    return 0;
}

/* ---- shared API -------------------------------------------------------- */

int zimage_sniff(const uint8_t *data, uint32_t len) {
    static const uint8_t png[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (len >= 8) {
        int i, ok = 1;
        for (i = 0; i < 8; ++i)
            if (data[i] != png[i])
                ok = 0;
        if (ok)
            return 1;
    }
    if (len >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff)
        return 2;
    if (len >= 6 && data[0] == 'G' && data[1] == 'I' && data[2] == 'F' &&
        data[3] == '8' && (data[4] == '7' || data[4] == '9') && data[5] == 'a')
        return 3;
    if (zwebp_sniff(data, len))
        return 4;
    return 0;
}

int zimage_probe(const uint8_t *data, uint32_t len, int32_t *w, int32_t *h) {
    int kind = zimage_sniff(data, len);
    if (kind == 1) {
        /* IHDR is always the first chunk: w at byte 16, h at byte 20 */
        if (len < 24)
            return -1;
        *w = (int32_t)(((uint32_t)data[16] << 24) | ((uint32_t)data[17] << 16) |
                       ((uint32_t)data[18] << 8) | data[19]);
        *h = (int32_t)(((uint32_t)data[20] << 24) | ((uint32_t)data[21] << 16) |
                       ((uint32_t)data[22] << 8) | data[23]);
        return (*w > 0 && *h > 0) ? 0 : -1;
    }
    if (kind == 2) {
        /* walk markers to SOF0 */
        uint32_t pos = 2;
        while (pos + 4 <= len) {
            uint8_t m;
            uint32_t mlen;
            if (data[pos] != 0xff) {
                pos++;
                continue;
            }
            m = data[pos + 1];
            if (m == 0xd8 || m == 0x01 || (m >= 0xd0 && m <= 0xd7)) {
                pos += 2;
                continue;
            }
            if (m == 0xd9)
                break;
            if (pos + 4 > len)
                return -1;
            mlen = ((uint32_t)data[pos + 2] << 8) | data[pos + 3];
            if (m == 0xc0) {
                if (pos + 9 > len)
                    return -1;
                *h = ((int32_t)data[pos + 5] << 8) | data[pos + 6];
                *w = ((int32_t)data[pos + 7] << 8) | data[pos + 8];
                return (*w > 0 && *h > 0) ? 0 : -1;
            }
            if (mlen < 2)
                return -1;
            pos += 2 + mlen;
        }
        return -1;
    }
    if (kind == 3) {
        return zgif_probe(data, len, w, h);
    }
    if (kind == 4) {
        return zwebp_probe(data, len, w, h);
    }
    return -1;
}

int zimage_decode(const uint8_t *data, uint32_t len, uint32_t *out) {
    int kind = zimage_sniff(data, len);
    int32_t w = 0, h = 0, w2 = 0, h2 = 0;
    if (zimage_probe(data, len, &w, &h) < 0)
        return -1;
    if (kind == 1) {
        if (zpng_decode(data, len, out, &w2, &h2) < 0)
            return -1;
    } else if (kind == 2) {
        if (zjpg_decode(data, len, out, &w2, &h2) < 0)
            return -1;
    } else if (kind == 3) {
        if (zgif_decode(data, len, out) < 0)
            return -1;
        w2 = w;
        h2 = h;
    } else if (kind == 4) {
        if (zwebp_decode(data, len, out) < 0)
            return -1;
        w2 = w;
        h2 = h;
    } else
        return -1;
    return (w2 == w && h2 == h) ? 0 : -1;
}

void zimage_scale_blit(const uint32_t *src, int32_t sw, int32_t sh,
                       int32_t src_stride, uint32_t *dst, int32_t dw,
                       int32_t dh, int32_t dst_stride) {
    int32_t y, x;
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return;
    for (y = 0; y < dh; ++y) {
        int32_t sy = (int32_t)((int64_t)y * sh / dh);
        const uint32_t *srow = src + (size_t)sy * src_stride;
        uint32_t *drow = dst + (size_t)y * dst_stride;
        for (x = 0; x < dw; ++x) {
            int32_t sx = (int32_t)((int64_t)x * sw / dw);
            drow[x] = srow[sx];
        }
    }
}
