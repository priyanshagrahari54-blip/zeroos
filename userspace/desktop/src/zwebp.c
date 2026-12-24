/* zwebp.c — WebP decoder: RIFF container + full VP8L lossless + VP8 lossy
 * + ALPH.
 *
 * Freestanding C11.  Static pools.  The lossless algorithm follows the
 * published WebP lossless bitstream specification (RFC-less, Google's spec
 * doc); the lossy path (zwebp_vp8.c) implements the VP8 keyframe bitstream
 * (RFC 6386).
 */
#include "zeroos/desktop/zwebp.h"
#include <stddef.h>

#define ZW_MAX_DIM 4096
/* 1920x1080 + padding: full-HD images (and 1080p video frames!) decode
 * fine now - was 1024x1024, which rejected every 1080p image */
#define ZW_PIX_CAP (1920 * 1088)
#define ZW_MAX_XFORM 4

static void zw_memset(void *d, int v, size_t n) {
    uint8_t *p = (uint8_t *)d;
    while (n--)
        *p++ = (uint8_t)v;
}
static uint32_t zw_rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
static uint16_t zw_rd16le(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* ---- bit reader (LSB first) ------------------------------------------- */

struct zw_br {
    const uint8_t *d;
    uint32_t len;
    uint32_t pos;     /* byte position */
    uint32_t acc;     /* bit accumulator */
    int nbits;        /* valid bits in acc */
    int eos;
};

static void zw_br_init(struct zw_br *b, const uint8_t *d, uint32_t len) {
    b->d = d;
    b->len = len;
    b->pos = 0;
    b->acc = 0;
    b->nbits = 0;
    b->eos = 0;
}

static int zw_br_bits(struct zw_br *b, int n) {
    uint32_t v;
    if (n == 0)
        return 0;
    while (b->nbits < n) {
        if (b->pos >= b->len) {
            b->eos = 1;
            return 0;
        }
        b->acc |= (uint32_t)b->d[b->pos++] << b->nbits;
        b->nbits += 8;
    }
    v = b->acc & ((1u << n) - 1);
    b->acc >>= n;
    b->nbits -= n;
    return (int)v;
}

/* ---- canonical Huffman (max 15 bits) ---------------------------------- */

#define ZW_HUFF_MAXBITS 15

struct zw_huff {
    int16_t count[ZW_HUFF_MAXBITS + 1];  /* symbols per length */
    int16_t first_code[ZW_HUFF_MAXBITS + 1];
    int16_t first_sym[ZW_HUFF_MAXBITS + 1];
    uint16_t sym[2800];                  /* symbols sorted by (len, value) */
    int nsym;
    int maxbits;
    int trivial;      /* 1 = exactly one symbol, zero bits consumed */
    int trivial_sym;
};

static void zw_huff_build(struct zw_huff *h, const uint8_t *lengths, int n) {
    int i, len, code;
    uint16_t offs[ZW_HUFF_MAXBITS + 1];
    zw_memset(h, 0, sizeof(*h));
    for (i = 0; i < n; ++i)
        if (lengths[i] > 0 && lengths[i] <= ZW_HUFF_MAXBITS)
            h->count[lengths[i]]++;
    h->maxbits = 0;
    {
        int nz = 0, last = -1;
        for (len = 1; len <= ZW_HUFF_MAXBITS; ++len)
            if (h->count[len]) {
                h->maxbits = len;
                nz += h->count[len];
                last = len;
            }
        if (nz == 1) {
            /* single symbol: find it */
            for (i = 0; i < n; ++i)
                if (lengths[i] == last) {
                    h->trivial = 1;
                    h->trivial_sym = i;
                    break;
                }
            return;
        }
    }
    /* canonical first codes */
    code = 0;
    for (len = 1; len <= ZW_HUFF_MAXBITS; ++len) {
        code = (code + h->count[len - 1]) << 1;
        h->first_code[len] = (int16_t)code;
    }
    /* symbols sorted by length then value */
    offs[1] = 0;
    for (len = 2; len <= ZW_HUFF_MAXBITS; ++len)
        offs[len] = (uint16_t)(offs[len - 1] + h->count[len - 1]);
    for (i = 0; i < n; ++i)
        if (lengths[i] > 0 && lengths[i] <= ZW_HUFF_MAXBITS)
            h->sym[offs[lengths[i]]++] = (uint16_t)i;
    /* first_sym[len] = index into sym[] of the first symbol of that len */
    {
        uint16_t acc = 0;
        for (len = 1; len <= ZW_HUFF_MAXBITS; ++len) {
            h->first_sym[len] = (int16_t)acc;
            acc = (uint16_t)(acc + h->count[len]);
        }
    }
    h->nsym = n;
#ifdef ZWDBG
    {
        double sum = 0; int l;
        for (l = 1; l <= h->maxbits; ++l) sum += h->count[l] / (double)(1 << l);
    }
#endif
}

static int zw_huff_decode(struct zw_br *b, const struct zw_huff *h) {
    int len, code;
    if (h->trivial)
        return h->trivial_sym;
    code = 0;
    for (len = 1; len <= h->maxbits; ++len) {
        int bit = zw_br_bits(b, 1);
        if (b->eos)
            return -1;
        code = (code << 1) | bit; /* first bit = MSB (canonical) */
        if (h->count[len] && code >= h->first_code[len] &&
            code - h->first_code[len] < h->count[len]) {
            int idx = h->first_sym[len] + (code - h->first_code[len]);
            if (idx < 0 || idx >= (int)sizeof(h->sym) / 2)
                return -1;
            return h->sym[idx];
        }
    }
    return -1;
}

/* ---- VP8L constants --------------------------------------------------- */

#define ZW_LITERAL_CODES 256
#define ZW_LENGTH_CODES 24
#define ZW_DISTANCE_CODES 40
#define ZW_CODELEN_CODES 19
#define ZW_MAGIC 0x2f
#define ZW_MIN_HUFFMAN_BITS 2
#define ZW_NUM_HUFFMAN_BITS 3
#define ZW_DEFAULT_CODE_LEN 8
#define ZW_MIN_TRANSFORM_BITS 2
#define ZW_NUM_TRANSFORM_BITS 3
#define ZW_MAX_CACHE_BITS 11
#define ZW_HASH_MUL 0x1e35a7bd

static const uint8_t zw_codelen_order[ZW_CODELEN_CODES] = {
    17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
static const uint8_t zw_codelen_extra[3] = {2, 3, 7};
static const uint8_t zw_codelen_repeat_off[3] = {3, 3, 11};

static const uint8_t zw_code_to_plane[120] = {
    0x18, 0x07, 0x17, 0x19, 0x28, 0x06, 0x27, 0x29, 0x16, 0x1a, 0x26, 0x2a,
    0x38, 0x05, 0x37, 0x39, 0x15, 0x1b, 0x36, 0x3a, 0x25, 0x2b, 0x48, 0x04,
    0x47, 0x49, 0x14, 0x1c, 0x35, 0x3b, 0x46, 0x4a, 0x24, 0x2c, 0x58, 0x45,
    0x4b, 0x34, 0x3c, 0x03, 0x57, 0x59, 0x13, 0x1d, 0x56, 0x5a, 0x23, 0x2d,
    0x44, 0x4c, 0x55, 0x5b, 0x33, 0x3d, 0x68, 0x02, 0x67, 0x69, 0x12, 0x1e,
    0x66, 0x6a, 0x22, 0x2e, 0x54, 0x5c, 0x43, 0x4d, 0x65, 0x6b, 0x32, 0x3e,
    0x78, 0x01, 0x77, 0x79, 0x53, 0x5d, 0x11, 0x1f, 0x64, 0x6c, 0x42, 0x4e,
    0x76, 0x7a, 0x21, 0x2f, 0x75, 0x7b, 0x31, 0x3f, 0x63, 0x6d, 0x52, 0x5e,
    0x00, 0x74, 0x7c, 0x41, 0x4f, 0x10, 0x20, 0x62, 0x6e, 0x30, 0x73, 0x7d,
    0x51, 0x5f, 0x40, 0x72, 0x7e, 0x61, 0x6f, 0x50, 0x71, 0x7f, 0x60, 0x70};

/* ---- decoder state (static pools) ------------------------------------- */

struct zw_xform {
    int type; /* 0 predictor, 1 cross-color, 2 subtract-green, 3 color-indexing */
    int bits;
    int xsize, ysize;
    uint32_t *data; /* transform image (predictor modes / multipliers / palette) */
};

struct zw_dec {
    struct zw_br br;
    int width, height;
    /* transforms */
    struct zw_xform xform[ZW_MAX_XFORM];
    int n_xform, xform_seen;
    /* huffman groups */
    int n_groups;
    struct zw_huff *green;  /* per group: 5 trees */
    struct zw_huff *red;
    struct zw_huff *blue;
    struct zw_huff *alpha;
    struct zw_huff *dist;
    int huff_precision;
    uint32_t *huff_image;   /* meta-huffman group indices (or NULL) */
    int huff_xsize, huff_ysize; /* entropy image size (group selection) */
    int img_w;                 /* decode image width (distance mapping) */
    /* color cache */
    int cache_bits, cache_size;
    uint32_t *cache;
};

/* pools */
#define ZW_POOL_PX (ZW_PIX_CAP + 65536) /* image + small transform images */
static uint32_t zw_pool_a[ZW_POOL_PX];  /* main image / scratch */
static uint32_t zw_pool_b[ZW_POOL_PX];  /* transform data */
static int zw_pool_b_used;
static uint32_t zw_cache_pool[2048];
static uint32_t zw_huff_img_pool[65536];
static struct zw_huff zw_trees[8 * 5]; /* 8 groups x 5 trees */

static void zw_reset_pools(void) {
    zw_pool_b_used = 0;
}

static uint32_t *zw_alloc_xform(uint32_t n) {
    uint32_t *p;
    if ((uint32_t)zw_pool_b_used + n > ZW_POOL_PX)
        return 0;
    p = zw_pool_b + zw_pool_b_used;
    zw_pool_b_used += n;
    return p;
}

/* ---- Huffman reading (spec 5.1) --------------------------------------- */

static int zw_read_huff_code(struct zw_dec *d, int alphabet_size,
                             struct zw_huff *out, uint8_t *lengths_buf) {
    int i;
    int simple = zw_br_bits(&d->br, 1);
    zw_memset(lengths_buf, 0, alphabet_size);
    if (simple) {
        int num_symbols = zw_br_bits(&d->br, 1) + 1;
        int first_len_code = zw_br_bits(&d->br, 1);
        int sym = zw_br_bits(&d->br, first_len_code ? 8 : 1);
        if (sym >= alphabet_size)
            return -1;
        lengths_buf[sym] = 1;
        if (num_symbols == 2) {
            sym = zw_br_bits(&d->br, 8);
            if (sym >= alphabet_size)
                return -1;
            lengths_buf[sym] = 1;
        }
    } else {
        uint8_t clc_len[ZW_CODELEN_CODES];
        struct zw_huff clc_huff;
        int num_codes = zw_br_bits(&d->br, 4) + 4;
        int use_len, max_symbol, symbol = 0, prev_len = ZW_DEFAULT_CODE_LEN;
        if (num_codes > ZW_CODELEN_CODES)
            return -1;
        zw_memset(clc_len, 0, sizeof(clc_len));
        for (i = 0; i < num_codes; ++i)
            clc_len[zw_codelen_order[i]] = (uint8_t)zw_br_bits(&d->br, 3);
        /* build the code-length tree (max 7 bits) — rebuild into a
         * standard huff struct by hand with 15-bit support, fine */
        zw_huff_build(&clc_huff, clc_len, ZW_CODELEN_CODES);
        use_len = zw_br_bits(&d->br, 1);
        if (use_len) {
            int length_nbits = 2 + 2 * zw_br_bits(&d->br, 3);
            max_symbol = 2 + zw_br_bits(&d->br, length_nbits);
            if (max_symbol > alphabet_size)
                return -1;
        } else {
            max_symbol = alphabet_size;
        }
        while (symbol < alphabet_size) {
            int cl, repeat;
            if (max_symbol-- == 0)
                break;
            cl = zw_huff_decode(&d->br, &clc_huff);
            if (cl < 0 || d->br.eos)
                return -1;
            if (cl < 16) {
                lengths_buf[symbol++] = (uint8_t)cl;
                if (cl != 0)
                    prev_len = cl;
            } else {
                int slot = cl - 16;
                int extra = zw_codelen_extra[slot];
                int roff = zw_codelen_repeat_off[slot];
                if (slot < 0 || slot > 2)
                    return -1;
                repeat = zw_br_bits(&d->br, extra) + roff;
                if (symbol + repeat > alphabet_size)
                    return -1;
                {
                    int v = (cl == 16) ? prev_len : 0;
                    while (repeat-- > 0)
                        lengths_buf[symbol++] = (uint8_t)v;
                }
            }
        }
    }
    if (d->br.eos)
        return -1;
    zw_huff_build(out, lengths_buf, alphabet_size);
    return 0;
}

/* decode the 5 trees for one group */
static int zw_read_group(struct zw_dec *d, int group, int cache_size) {
    uint8_t *lb = (uint8_t *)zw_pool_a; /* reuse as scratch (big enough) */
    int green_alpha = ZW_LITERAL_CODES + ZW_LENGTH_CODES + cache_size;
    if (zw_read_huff_code(d, green_alpha, &d->green[group], lb) < 0)
        return -1;
    if (zw_read_huff_code(d, ZW_LITERAL_CODES, &d->red[group], lb) < 0)
        return -1;
    if (zw_read_huff_code(d, ZW_LITERAL_CODES, &d->blue[group], lb) < 0)
        return -1;
    if (zw_read_huff_code(d, ZW_LITERAL_CODES, &d->alpha[group], lb) < 0)
        return -1;
    if (zw_read_huff_code(d, ZW_DISTANCE_CODES, &d->dist[group], lb) < 0)
        return -1;
    return 0;
}

/* ---- LZ77 helpers (spec 5.2) ------------------------------------------ */

static int zw_copy_distance(struct zw_dec *d, int symbol) {
    /* symbol = prefix code 0..39 -> plane code */
    int plane;
    if (symbol < 4)
        plane = symbol + 1;
    else {
        int extra = (symbol - 2) >> 1;
        int offset = (2 + (symbol & 1)) << extra;
        int bits = zw_br_bits(&d->br, extra);
        if (d->br.eos)
            return -1;
        plane = offset + bits + 1;
    }
    if (plane > 120)
        return plane - 120;
    {
        int dist_code = zw_code_to_plane[plane - 1];
        int yoff = dist_code >> 4;
        int xoff = 8 - (dist_code & 0xf);
        int dist = yoff * d->img_w + xoff;
        return dist >= 1 ? dist : 1;
    }
}

static int zw_copy_length(struct zw_dec *d, int symbol) {
    if (symbol < 4)
        return symbol + 1;
    {
        int extra = (symbol - 2) >> 1;
        int offset = (2 + (symbol & 1)) << extra;
        int bits = zw_br_bits(&d->br, extra);
        if (d->br.eos)
            return -1;
        return offset + bits + 1;
    }
}

/* ---- image data decode ------------------------------------------------- */

static int zw_decode_image_data(struct zw_dec *d, uint32_t *out, int w,
                                int h) {
    int npix = w * h;
    int pos = 0;
    int green_limit = ZW_LITERAL_CODES + ZW_LENGTH_CODES;
    int cache_limit = green_limit + d->cache_size;
    while (pos < npix) {
        int group = 0;
        int col, row;
        if (d->huff_image) {
            int hx, hy, gi;
            col = pos % w;
            row = pos / w;
            hx = col >> d->huff_precision;
            hy = row >> d->huff_precision;
            if (hx >= d->huff_xsize)
                hx = d->huff_xsize - 1;
            if (hy >= d->huff_ysize)
                hy = d->huff_ysize - 1;
            gi = hy * d->huff_xsize + hx;
            group = d->huff_image[gi];
            if (group < 0 || group >= d->n_groups)
                group = 0;
        }
        {
            int code = zw_huff_decode(&d->br, &d->green[group]);
            if (code < 0 || d->br.eos)
                return -1;
            if (code < ZW_LITERAL_CODES) {
                int r = zw_huff_decode(&d->br, &d->red[group]);
                int b = zw_huff_decode(&d->br, &d->blue[group]);
                int a = zw_huff_decode(&d->br, &d->alpha[group]);
                uint32_t argb;
                if (r < 0 || b < 0 || a < 0 || d->br.eos) { return -1; }
                argb = ((uint32_t)a << 24) | ((uint32_t)r << 16) |
                       ((uint32_t)code << 8) | (uint32_t)b;
                out[pos++] = argb;
                if (d->cache_size) {
                    uint32_t key = (argb * ZW_HASH_MUL) >>
                                   (32 - d->cache_bits);
                    d->cache[key] = argb;
                }
            } else if (code < green_limit) {
                /* LZ77 backward reference: codes 256..279 */
                int len_sym = code - ZW_LITERAL_CODES;
                int length, distance, i;
                int dist_sym;
                if (len_sym >= ZW_LENGTH_CODES) { return -1; }
                length = zw_copy_length(d, len_sym);
                if (length < 0) { return -1; }
                dist_sym = zw_huff_decode(&d->br, &d->dist[group]);
                if (dist_sym < 0 || d->br.eos) { return -1; }
                distance = zw_copy_distance(d, dist_sym);
                if (pos < 30)
                if (distance < 1 || distance > pos || pos + length > npix) { return -1; }
                for (i = 0; i < length; ++i) {
                    out[pos] = out[pos - distance];
                    pos++;
                }
                if (d->cache_size) {
                    for (i = pos - length; i < pos; ++i) {
                        uint32_t argb = out[i];
                        uint32_t key = (argb * ZW_HASH_MUL) >>
                                       (32 - d->cache_bits);
                        d->cache[key] = argb;
                    }
                }
            } else if (code < cache_limit) {
                /* color cache lookup: codes 280..280+cache_size-1 */
                if (d->cache_size == 0) { return -1; }
                {
                    uint32_t argb = d->cache[code - green_limit];
                    out[pos++] = argb;
                }
            } else {
                return -1;
            }
        }
    }
    if (d->br.eos) { return -1; }
    return 0;
}

/* ---- transforms -------------------------------------------------------- */

static uint32_t zw_avg2(uint32_t a, uint32_t b) {
    return (((a ^ b) & 0xfefefefeu) >> 1) + (a & b);
}
static uint32_t zw_clip255(int a) {
    if ((uint32_t)a < 256)
        return (uint32_t)a;
    return (a < 0) ? 0u : 255u;
}
static uint32_t zw_add_sub_full(uint32_t c0, uint32_t c1, uint32_t c2) {
    int a = (int)((c0 >> 24) + (c1 >> 24) - (c2 >> 24));
    int r = (int)(((c0 >> 16) & 0xff) + ((c1 >> 16) & 0xff) - ((c2 >> 16) & 0xff));
    int g = (int)(((c0 >> 8) & 0xff) + ((c1 >> 8) & 0xff) - ((c2 >> 8) & 0xff));
    int b = (int)((c0 & 0xff) + (c1 & 0xff) - (c2 & 0xff));
    return (zw_clip255(a) << 24) | (zw_clip255(r) << 16) | (zw_clip255(g) << 8) |
           zw_clip255(b);
}
static uint32_t zw_add_sub_half(uint32_t c0, uint32_t c1, uint32_t c2) {
    uint32_t ave = zw_avg2(c0, c1);
    int a = (int)((ave >> 24) + (int)((ave >> 24) - (c2 >> 24)) / 2);
    int r = (int)(((ave >> 16) & 0xff) + (int)(((ave >> 16) & 0xff) - ((c2 >> 16) & 0xff)) / 2);
    int g = (int)(((ave >> 8) & 0xff) + (int)(((ave >> 8) & 0xff) - ((c2 >> 8) & 0xff)) / 2);
    int b = (int)((ave & 0xff) + (int)((ave & 0xff) - (c2 & 0xff)) / 2);
    return (zw_clip255(a) << 24) | (zw_clip255(r) << 16) | (zw_clip255(g) << 8) |
           zw_clip255(b);
}
static int zw_sub3(int a, int b, int c) {
    int pb = b - c, pa = a - c;
    if (pb < 0)
        pb = -pb;
    if (pa < 0)
        pa = -pa;
    return pb - pa;
}
static uint32_t zw_select(uint32_t a, uint32_t b, uint32_t c) {
    int d = zw_sub3((int)(a >> 24), (int)(b >> 24), (int)(c >> 24)) +
            zw_sub3((int)((a >> 16) & 0xff), (int)((b >> 16) & 0xff),
                    (int)((c >> 16) & 0xff)) +
            zw_sub3((int)((a >> 8) & 0xff), (int)((b >> 8) & 0xff),
                    (int)((c >> 8) & 0xff)) +
            zw_sub3((int)(a & 0xff), (int)(b & 0xff), (int)(c & 0xff));
    return d <= 0 ? a : b;
}

/* predictor p applied at (x,y): left = L, top = T, topleft = TL, topright = TR */
static uint32_t zw_predict(int p, uint32_t L, uint32_t T, uint32_t TL,
                           uint32_t TR) {
    switch (p) {
    case 0:
        return 0xff000000u; /* ARGB_BLACK */
    case 1:
        return L;
    case 2:
        return T;
    case 3:
        return TR;
    case 4:
        return TL;
    case 5:
        return zw_avg2(zw_avg2(L, TR), T);
    case 6:
        return zw_avg2(L, TL);
    case 7:
        return zw_avg2(L, T);
    case 8:
        return zw_avg2(TL, T);
    case 9:
        return zw_avg2(T, TR);
    case 10:
        return zw_avg2(zw_avg2(L, TL), zw_avg2(T, TR));
    case 11:
        return zw_select(T, L, TL);
    case 12:
        return zw_add_sub_full(L, T, TL);
    case 13:
        return zw_add_sub_half(L, T, TL);
    }
    return 0xff000000u;
}

/* per-channel add mod 256 */
static uint32_t zw_add_pix(uint32_t a, uint32_t b) {
    uint32_t ag = (a & 0xff00ff00u) + (b & 0xff00ff00u);
    uint32_t rb = (a & 0x00ff00ffu) + (b & 0x00ff00ffu);
    return (ag & 0xff00ff00u) | (rb & 0x00ff00ffu);
}

static void zw_inverse_predictor(struct zw_xform *t, uint32_t *img) {
    int w = t->xsize, h = t->ysize;
    int tile_w = 1 << t->bits;
    int mask = tile_w - 1;
    int tiles_per_row = (w + tile_w - 1) >> t->bits;
    uint32_t *modes = t->data;
    int x, y;
    uint32_t *row;
    /* first row */
    img[0] = zw_add_pix(img[0], 0xff000000u); /* predictor 0 = BLACK */
    for (x = 1; x < w; ++x)
        img[x] = zw_add_pix(img[x], img[x - 1]); /* predictor 1 = left */
    /* other rows */
    for (y = 1; y < h; ++y) {
        uint32_t *cur = img + (size_t)y * w;
        uint32_t *up = cur - w;
        uint32_t *up2 = (y >= 2) ? cur - 2 * w : 0;
        uint32_t *mode_row = modes + (size_t)(y >> t->bits) * tiles_per_row;
        /* first pixel: predictor 2 (top) */
        cur[0] = zw_add_pix(cur[0], up[0]);
        x = 1;
        while (x < w) {
            int mode, x_end, k;
            uint32_t L, T, TL, TR;
            mode = (int)((mode_row[x >> t->bits] >> 8) & 0xf);
            x_end = (x & ~mask) + tile_w;
            if (x_end > w)
                x_end = w;
            for (k = x; k < x_end; ++k) {
                L = cur[k - 1];
                T = up[k];
                TL = up[k - 1];
                /* libwebp: at the right edge, top-right wraps to the
                 * first pixel of the CURRENT row (cur[0]) */
                TR = (k + 1 < w) ? up[k + 1] : cur[0];
                cur[k] = zw_add_pix(cur[k], zw_predict(mode, L, T, TL, TR));
            }
            x = x_end;
        }
        (void)up2;
    }
}

static int zw_ct_delta(int8_t pred, int8_t c) {
    return ((int)pred * c) >> 5;
}

static void zw_inverse_cross_color(struct zw_xform *t, uint32_t *img) {
    int w = t->xsize, h = t->ysize;
    int tile_w = 1 << t->bits;
    int tiles_per_row = (w + tile_w - 1) >> t->bits;
    uint32_t *mult = t->data;
    int x, y;
    for (y = 0; y < h; ++y) {
        uint32_t *cur = img + (size_t)y * w;
        uint32_t *mrow = mult + (size_t)(y >> t->bits) * tiles_per_row;
        for (x = 0; x < w; ++x) {
            uint32_t code = mrow[x >> t->bits];
            int8_t g2r = (int8_t)(code & 0xff);
            int8_t g2b = (int8_t)((code >> 8) & 0xff);
            int8_t r2b = (int8_t)((code >> 16) & 0xff);
            uint32_t argb = cur[x];
            int8_t green = (int8_t)(argb >> 8);
            int nr = (int)((argb >> 16) & 0xff);
            int nb = (int)(argb & 0xff);
            nr += zw_ct_delta(g2r, green);
            nr &= 0xff;
            nb += zw_ct_delta(g2b, green);
            nb += zw_ct_delta(r2b, (int8_t)nr);
            nb &= 0xff;
            cur[x] = (argb & 0xff00ff00u) | ((uint32_t)nr << 16) | (uint32_t)nb;
        }
    }
}

static void zw_inverse_subtract_green(int w, int h, uint32_t *img) {
    int i, n = w * h;
    for (i = 0; i < n; ++i) {
        uint32_t argb = img[i];
        uint32_t green = (argb >> 8) & 0xff;
        uint32_t rb = (argb & 0x00ff00ffu) + ((green << 16) | green);
        rb &= 0x00ff00ffu;
        img[i] = (argb & 0xff00ff00u) | rb;
    }
}

static void zw_inverse_color_index(struct zw_xform *t, uint32_t *img,
                                    int final_w) {
    /* img currently holds the packed image (orig_w = t->xsize wide, h
     * tall); unpack it in place to final_w wide using the palette.
     * Rows are processed back-to-front so the expansion is safe. */
    int bits = t->bits;         /* 0=8bpp, 1=4bpp, 2=2bpp, 3=1bpp */
    int bpp = 8 >> bits;        /* bits per index */
    int ppb = 1 << bits;        /* pixels per packed ARGB pixel */
    uint32_t *pal = t->data;
    int orig_w = t->xsize;      /* packed width */
    int h = t->ysize;
    int x, y;
    if (bpp == 8) {
        for (y = 0; y < h; ++y) {
            uint32_t *src = img + (size_t)y * orig_w;
            uint32_t *dst = img + (size_t)y * final_w;
            for (x = orig_w - 1; x >= 0; --x) {
                int idx = (int)((src[x] >> 8) & 0xff);
                dst[x] = pal[idx];
            }
        }
    } else {
        for (y = h - 1; y >= 0; --y) {
            uint32_t *src = img + (size_t)y * orig_w;
            uint32_t *dst = img + (size_t)y * final_w;
            for (x = final_w - 1; x >= 0; --x) {
                int pi = x / ppb;
                int shift = (x % ppb) * bpp;
                uint32_t p = (pi < orig_w) ? src[pi] : 0;
                int idx = (int)((p >> (8 + shift)) & ((1 << bpp) - 1));
                /* indices live in the green channel, packed LSB-first
                 * within the green byte */
                dst[x] = pal[idx];
            }
        }
    }
}

/* ---- stream decode (level 0) ------------------------------------------- */

/* decode an image stream of size (w x h) with is_level0; result into out
 * (caller-allocated w*h for level0-main is done by zw_decode below).
 * Returns 0 ok.  Transform data allocated from pool B. */
static int zw_decode_stream(struct zw_dec *d, int w, int h, int is_level0,
                            uint32_t *out);

static int zw_read_transform(struct zw_dec *d, int *xsize, int ysize) {
    struct zw_xform *t = &d->xform[d->n_xform];
    int type = zw_br_bits(&d->br, 2);
    if (d->xform_seen & (1 << type))
        return -1; /* each transform only once */
    d->xform_seen |= 1 << type;
    t->type = type;
    t->xsize = *xsize;
    t->ysize = ysize;
    t->data = 0;
    d->n_xform++;
    switch (type) {
    case 0: /* PREDICTOR */
    case 1: { /* CROSS_COLOR */
        int bits = ZW_MIN_TRANSFORM_BITS + zw_br_bits(&d->br, ZW_NUM_TRANSFORM_BITS);
        int tx = (*xsize + (1 << bits) - 1) >> bits;
        int ty = (ysize + (1 << bits) - 1) >> bits;
        uint32_t *data;
        t->bits = bits;
        data = zw_alloc_xform((uint32_t)tx * ty);
        if (!data)
            return -1;
        if (zw_decode_stream(d, tx, ty, 0, data) < 0)
            return -1;
        t->data = data;
        break;
    }
    case 3: { /* COLOR_INDEXING */
        int num_colors = zw_br_bits(&d->br, 8) + 1;
        int bits = num_colors > 16 ? 0 : num_colors > 4 ? 1
                                 : num_colors > 2 ? 2 : 3;
        uint32_t *pal;
        int i;
        *xsize = (*xsize + (1 << bits) - 1) >> bits;
        t->bits = bits;
        pal = zw_alloc_xform((uint32_t)num_colors);
        if (!pal)
            return -1;
        if (zw_decode_stream(d, num_colors, 1, 0, pal) < 0)
            return -1;
        /* ExpandColorMap: stored entries are byte-wise deltas */
        for (i = 4; i < num_colors * 4; ++i) {
            uint8_t *bytes = (uint8_t *)pal;
            bytes[i] = (uint8_t)((bytes[i] + bytes[i - 4]) & 0xff);
        }
        t->data = pal;
        break;
    }
    case 2: /* SUBTRACT_GREEN: no data */
        break;
    default:
        return -1;
    }
    return 0;
}

static int zw_decode_stream(struct zw_dec *d, int w, int h, int is_level0,
                            uint32_t *out) {
    int tx = w, ty = h;
    int cache_bits = 0;
    int i;
    if (is_level0) {
        d->n_xform = 0;
        d->xform_seen = 0;
        while (!d->br.eos && zw_br_bits(&d->br, 1)) {
            if (zw_read_transform(d, &tx, ty) < 0) { return -1; }
            if (d->n_xform >= ZW_MAX_XFORM)
                break;
        }
    }
    /* color cache */
    if (zw_br_bits(&d->br, 1)) {
        cache_bits = zw_br_bits(&d->br, 4);
        if (cache_bits < 1 || cache_bits > ZW_MAX_CACHE_BITS)
            return -1;
    }
    d->cache_bits = cache_bits;
    d->cache_size = cache_bits ? (1 << cache_bits) : 0;
    if (d->cache_size)
        d->cache = zw_cache_pool;
    else
        d->cache = 0;
    /* huffman codes */
    d->huff_image = 0;
    d->huff_precision = 0;
    d->n_groups = 1;
    d->green = zw_trees;
    d->red = zw_trees + 8;
    d->blue = zw_trees + 16;
    d->alpha = zw_trees + 24;
    d->dist = zw_trees + 32;
    if (is_level0 && zw_br_bits(&d->br, 1)) {
        /* meta-huffman: decode the group-index image */
        int prec = ZW_MIN_HUFFMAN_BITS + zw_br_bits(&d->br, ZW_NUM_HUFFMAN_BITS);
        int hx = (tx + (1 << prec) - 1) >> prec;
        int hy = (ty + (1 << prec) - 1) >> prec;
        uint32_t *img;
        int nmax = 1;
        if ((uint32_t)hx * hy > sizeof(zw_huff_img_pool) / 2)
            return -1;
        d->huff_precision = prec;
        d->huff_xsize = hx;
        d->huff_ysize = hy;
        img = zw_pool_a; /* temp for the entropy image */
        /* recursion: the entropy image is itself a VP8L image stream */
        {
            struct zw_dec sub = *d; /* share bit reader */
            sub.huff_image = 0;
            sub.n_groups = 1;
            sub.cache_size = 0;
            sub.cache_bits = 0;
            sub.cache = 0;
            if (zw_decode_stream(&sub, hx, hy, 0, img) < 0)
                return -1;
            d->br = sub.br; /* only the bit reader advances; the main
                               stream's cache/huffman state must survive */
        }
        for (i = 0; i < hx * hy; ++i) {
            int g = (int)((img[i] >> 8) & 0xffff);
            if (g + 1 > nmax)
                nmax = g + 1;
            if (nmax > 8)
                return -1;
            zw_huff_img_pool[i] = (uint32_t)g;
        }
        d->huff_image = zw_huff_img_pool;
        d->n_groups = nmax;
    } else {
        d->huff_xsize = tx;
        d->huff_ysize = ty;
    }
    for (i = 0; i < d->n_groups; ++i)
        if (zw_read_group(d, i, d->cache_size) < 0) { return -1; }
    if (is_level0)
        return 0; /* level0 done: caller decodes the main image data */
    d->img_w = tx;
    if (zw_decode_image_data(d, out, tx, ty) < 0) { return -1; }
    /* apply inverse transforms (reverse order) — but only for sub-images
     * this does not happen (transforms only exist at level 0) */
    return 0;
}

/* ---- top-level --------------------------------------------------------- */

static int zw_vp8l_decode_image(const uint8_t *d, uint32_t len, uint32_t *out,
                                int *ow, int *oh) {
    struct zw_dec dec;
    int w, h, alpha_hint, version;
    int tx, ty, i;
    zw_memset(&dec, 0, sizeof(dec));
    zw_reset_pools();
    zw_br_init(&dec.br, d, len);
    if (zw_br_bits(&dec.br, 8) != ZW_MAGIC)
        return -1;
    w = zw_br_bits(&dec.br, 14) + 1;
    h = zw_br_bits(&dec.br, 14) + 1;
    alpha_hint = zw_br_bits(&dec.br, 1);
    version = zw_br_bits(&dec.br, 3);
    (void)alpha_hint;
    if (version != 0 || dec.br.eos)
        return -1;
    if (w <= 0 || h <= 0 || w > ZW_MAX_DIM || h > ZW_MAX_DIM ||
        (int64_t)w * h > ZW_PIX_CAP)
        return -1;
    dec.width = w;
    dec.height = h;
    if (zw_decode_stream(&dec, w, h, 1, 0) < 0) { return -1; }
    tx = w;
    ty = h;
    /* the main image data is decoded at the (possibly reduced) transform
     * size into zw_pool_a, then transforms are inverted in reverse order */
    {
        uint32_t *main_img = zw_pool_a;
        /* effective size after color-indexing shrink */
        struct zw_dec *dd = &dec;
        (void)dd;
        /* transform_xsize was tracked during stream decode: recompute */
        tx = w;
        ty = h;
        for (i = 0; i < dec.n_xform; ++i) {
            if (dec.xform[i].type == 3) {
                int bits = dec.xform[i].bits;
                tx = (w + (1 << bits) - 1) >> bits;
            }
        }
        dec.img_w = tx;
        if (zw_decode_image_data(&dec, main_img, tx, ty) < 0) { return -1; }
        /* invert transforms in reverse order */
        for (i = dec.n_xform - 1; i >= 0; --i) {
            struct zw_xform *t = &dec.xform[i];
            switch (t->type) {
            case 2: /* subtract green: operates on current effective size */
                zw_inverse_subtract_green(tx, ty, main_img);
                break;
            case 0: /* predictor: stored xsize/ysize are full size */
                zw_inverse_predictor(t, main_img);
                break;
            case 1: /* cross color */
                zw_inverse_cross_color(t, main_img);
                break;
            case 3: { /* color indexing: unpacks to full width */
                int bits = t->bits;
                int bpp = 8 >> bits;
                int new_w = w; /* final width */
                (void)new_w;
                /* expand: after unpacking, effective width becomes w */
                {
                    /* in-place unpack handles width growth */
                    int orig_w = tx;
                    t->xsize = orig_w;
                    zw_inverse_color_index(t, main_img, w);
                    tx = w;
                    (void)bpp;
                }
                break;
            }
            }
        }
        /* now main_img holds w*h ARGB */
        for (i = 0; i < w * h; ++i) {
            uint32_t argb = main_img[i];
            uint32_t a = (argb >> 24) & 0xff;
            uint32_t r = (argb >> 16) & 0xff;
            uint32_t g = (argb >> 8) & 0xff;
            uint32_t b = argb & 0xff;
            /* composite over white */
            r = (r * a + 255 * (255 - a) + 127) / 255;
            g = (g * a + 255 * (255 - a) + 127) / 255;
            b = (b * a + 255 * (255 - a) + 127) / 255;
            out[i] = (r << 16) | (g << 8) | b;
        }
    }
    *ow = w;
    *oh = h;
    return 0;
}

/* ---- RIFF container ---------------------------------------------------- */

struct zw_chunk {
    const uint8_t *data;
    uint32_t len;
};

static int zw_find_chunk(const uint8_t *d, uint32_t len, uint32_t start,
                         const char *cc, struct zw_chunk *out) {
    uint32_t i = start;
    while (i + 8 <= len) {
        uint32_t sz = zw_rd32le(d + i + 4);
        if (d[i] == (uint8_t)cc[0] && d[i + 1] == (uint8_t)cc[1] &&
            d[i + 2] == (uint8_t)cc[2] && d[i + 3] == (uint8_t)cc[3]) {
            if (i + 8 + sz > len)
                sz = len - i - 8;
            out->data = d + i + 8;
            out->len = sz;
            return 0;
        }
        i += 8 + sz + (sz & 1);
    }
    return -1;
}

int zwebp_sniff(const uint8_t *d, uint32_t len) {
    return len >= 12 && d[0] == 'R' && d[1] == 'I' && d[2] == 'F' &&
           d[3] == 'F' && d[8] == 'W' && d[9] == 'E' && d[10] == 'B' &&
           d[11] == 'P';
}

int zwebp_kind(const uint8_t *d, uint32_t len) {
    /* the FIRST chunk after "WEBP" decides the format (WebP container
     * spec): "VP8 " simple lossy, "VP8L" simple lossless, "VP8X" extended.
     * Scanning for "VP8 " anywhere would misclassify VP8X files that carry
     * a lossy "VP8 " image chunk. */
    if (!zwebp_sniff(d, len) || len < 16)
        return 0;
    if (d[12] == 'V' && d[13] == 'P' && d[14] == '8') {
        if (d[15] == 'L')
            return 1;
        if (d[15] == ' ')
            return 2;
        if (d[15] == 'X')
            return 3;
    }
    return 0;
}

int zwebp_probe(const uint8_t *d, uint32_t len, int32_t *w, int32_t *h) {
    struct zw_chunk c;
    int kind = zwebp_kind(d, len);
    if (kind == 1) {
        if (zw_find_chunk(d, len, 12, "VP8L", &c) < 0 || c.len < 5)
            return -1;
        if (c.data[0] != ZW_MAGIC)
            return -1;
        {
            uint32_t bits = zw_rd32le(c.data + 1);
            /* 14 bits width-1, 14 bits height-1, LSB-first in the bytes
             * after the signature byte */
            int w1 = (int)(bits & 0x3fff) + 1;
            int h1 = (int)((bits >> 14) & 0x3fff) + 1;
            *w = w1;
            *h = h1;
            return 0;
        }
    }
    if (kind == 3) {
        if (zw_find_chunk(d, len, 12, "VP8X", &c) < 0 || c.len < 10)
            return -1;
        /* canvas size: 24-bit width-1 at offset 4, height-1 at 7 */
        {
            int w1 = (int)((uint32_t)c.data[4] | ((uint32_t)c.data[5] << 8) |
                           ((uint32_t)c.data[6] << 16)) + 1;
            int h1 = (int)((uint32_t)c.data[7] | ((uint32_t)c.data[8] << 8) |
                           ((uint32_t)c.data[9] << 16)) + 1;
            *w = w1;
            *h = h1;
            return 0;
        }
    }
    if (kind == 2) {
        /* lossy VP8: keyframe header carries the size */
        if (zw_find_chunk(d, len, 12, "VP8 ", &c) < 0 || c.len < 10)
            return -1;
        if (c.data[3] == 0x9d && c.data[4] == 0x01 && c.data[5] == 0x2a) {
            *w = (int)(zw_rd16le(c.data + 6) & 0x3fff);
            *h = (int)(zw_rd16le(c.data + 8) & 0x3fff);
            return (*w > 0 && *h > 0) ? 0 : -1;
        }
        return -1;
    }
    return -1;
}

/* ALPH chunk: 1 header byte then the alpha plane.  Per the WebP container
 * spec: bits 0-1 = compression method (0 = raw deltas, 1 = VP8L lossless),
 * bits 2-3 = spatial filter (0 none, 1 horizontal, 2 vertical, 3 gradient),
 * bits 4-5 = preprocessing (level dithering, skipped), bits 6-7 reserved.
 * The spatial filter is applied to the extracted alpha bytes for BOTH
 * methods (libwebp AlphaApplyFilter / WebPUnfilters). */
static void zw_alpha_unfilter_row(int filter, uint8_t *row,
                                  const uint8_t *prev, int w) {
    /* in-place unfilter; prev = row above (NULL for the first row).
     * Matches libwebp src/dsp/filters.c: the first row of vertical and
     * gradient filters falls back to the horizontal filter. */
    int x;
    if (filter == 1) { /* horizontal */
        uint8_t pred = prev ? prev[0] : 0;
        for (x = 0; x < w; ++x) {
            row[x] = (uint8_t)(pred + row[x]);
            pred = row[x];
        }
    } else if (filter == 2) { /* vertical */
        if (!prev) {
            uint8_t pred = 0;
            for (x = 0; x < w; ++x) {
                row[x] = (uint8_t)(pred + row[x]);
                pred = row[x];
            }
        } else {
            for (x = 0; x < w; ++x)
                row[x] = (uint8_t)(prev[x] + row[x]);
        }
    } else if (filter == 3) { /* gradient */
        if (!prev) {
            uint8_t pred = 0;
            for (x = 0; x < w; ++x) {
                row[x] = (uint8_t)(pred + row[x]);
                pred = row[x];
            }
        } else {
            uint8_t top = prev[0], top_left = top, left = top;
            for (x = 0; x < w; ++x) {
                int g, pred;
                top = prev[x];
                g = left + top - top_left;
                pred = ((g & ~0xff) == 0) ? g : (g < 0) ? 0 : 255;
                left = (uint8_t)(row[x] + pred);
                top_left = top;
                row[x] = left;
            }
        }
    }
}

static int zw_decode_alpha(const uint8_t *ad, uint32_t alen, uint32_t *out,
                           int w, int h, int has_alpha_plane) {
    struct zw_dec dec;
    int method, filter;
    int i, x, y;
    uint32_t *alpha_img;
    uint8_t alpha_plane[1024 * 1024]; /* w*h bytes, capped like ZW_PIX_CAP */
    uint8_t *prev_row = 0;
    if (alen < 2 || w <= 0 || h <= 0 || (int64_t)w * h > 1024 * 1024)
        return -1;
    method = ad[0] & 3;
    filter = (ad[0] >> 2) & 3;
    (void)has_alpha_plane;
    if (method == 0) { /* raw: w*h delta bytes */
        const uint8_t *deltas = ad + 1;
        if (alen - 1 < (uint32_t)w * (uint32_t)h)
            return -1;
        for (y = 0; y < h; ++y)
            for (x = 0; x < w; ++x)
                alpha_plane[(size_t)y * w + x] = deltas[(size_t)y * w + x];
    } else if (method == 1) {
        /* VP8L-compressed alpha.  Per VP8LDecodeAlphaHeader the stream starts
         * DIRECTLY at the transform bits: NO 0x2f signature, NO width /
         * height / version header (the image dimensions are the known ones).
         * The alpha value lives in the GREEN channel of each decoded pixel
         * (libwebp ExtractGreen_C: alpha[i] = argb[i] >> 8). */
        zw_memset(&dec, 0, sizeof(dec));
        zw_reset_pools();
        zw_br_init(&dec.br, ad + 1, alen - 1);
        dec.width = w;
        dec.height = h;
        if (zw_decode_stream(&dec, w, h, 1, 0) < 0)
            return -1;
        alpha_img = zw_pool_a;
        {
            int tx = w, ty = h;
            for (i = 0; i < dec.n_xform; ++i)
                if (dec.xform[i].type == 3) {
                    int bits = dec.xform[i].bits;
                    tx = (w + (1 << bits) - 1) >> bits;
                }
            dec.img_w = tx;
            if (zw_decode_image_data(&dec, alpha_img, tx, ty) < 0)
                return -1;
            for (i = dec.n_xform - 1; i >= 0; --i) {
                struct zw_xform *t = &dec.xform[i];
                switch (t->type) {
                case 2:
                    zw_inverse_subtract_green(tx, ty, alpha_img);
                    break;
                case 0:
                    zw_inverse_predictor(t, alpha_img);
                    break;
                case 1:
                    zw_inverse_cross_color(t, alpha_img);
                    break;
                case 3:
                    t->xsize = tx;
                    zw_inverse_color_index(t, alpha_img, w);
                    tx = w;
                    break;
                }
            }
        }
        for (y = 0; y < h; ++y)
            for (x = 0; x < w; ++x)
                alpha_plane[(size_t)y * w + x] =
                    (uint8_t)(alpha_img[(size_t)y * w + x] >> 8);
    } else {
        return -1;
    }
    /* spatial unfilter on the extracted alpha bytes (both methods) */
    for (y = 0; y < h; ++y) {
        uint8_t *row = alpha_plane + (size_t)y * w;
        zw_alpha_unfilter_row(filter, row, prev_row, w);
        prev_row = row;
    }
    /* composite over white like the rest of the image decoders */
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            uint32_t px = out[(size_t)y * w + x];
            uint32_t a = alpha_plane[(size_t)y * w + x];
            uint32_t r = (px >> 16) & 0xff;
            uint32_t g = (px >> 8) & 0xff;
            uint32_t b = px & 0xff;
            r = (r * a + 255 * (255 - a) + 127) / 255;
            g = (g * a + 255 * (255 - a) + 127) / 255;
            b = (b * a + 255 * (255 - a) + 127) / 255;
            out[(size_t)y * w + x] = (r << 16) | (g << 8) | b;
        }
    }
    return 0;
}

int zwebp_decode(const uint8_t *d, uint32_t len, uint32_t *out) {
    struct zw_chunk c, alph;
    int kind = zwebp_kind(d, len);
    int32_t w = 0, h = 0;
    if (zwebp_probe(d, len, &w, &h) < 0)
        return -1;
    if (w <= 0 || h <= 0 || w > ZW_MAX_DIM || h > ZW_MAX_DIM ||
        (int64_t)w * h > ZW_PIX_CAP)
        return -1;
    if (kind == 2) {
        int32_t aw = 0, ah = 0;
        if (zw_find_chunk(d, len, 12, "VP8 ", &c) < 0)
            return -1;
        if (zwebp_vp8_decode(c.data, c.len, out, &aw, &ah) < 0)
            return -1;
        if (aw != w || ah != h)
            return -1;
        return 0;
    }
    if (kind == 1) {
        int aw = 0, ah = 0;
        if (zw_find_chunk(d, len, 12, "VP8L", &c) < 0)
            return -1;
        return zw_vp8l_decode_image(c.data, c.len, out, &aw, &ah);
    }
    if (kind == 3) {
        /* VP8X: optional ALPH + VP8L (lossless) or "VP8 " (lossy) image */
        int r;
        int32_t aw = 0, ah = 0;
        if (zw_find_chunk(d, len, 12, "VP8L", &c) == 0) {
            r = zw_vp8l_decode_image(c.data, c.len, out, &aw, &ah);
        } else if (zw_find_chunk(d, len, 12, "VP8 ", &c) == 0) {
            r = zwebp_vp8_decode(c.data, c.len, out, &aw, &ah);
        } else {
            return -1;
        }
        if (r < 0)
            return r;
        if (aw != w || ah != h)
            return -1;
        if (zw_find_chunk(d, len, 12, "ALPH", &alph) == 0)
            zw_decode_alpha(alph.data, alph.len, out, w, h, 1);
        return 0;
    }
    return -1;
}
