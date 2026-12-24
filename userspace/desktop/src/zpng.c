/* zpng.c — PNG decoder for ZeroBrowser (freestanding, no libc).
 *
 * Full pipeline: signature -> IHDR/PLTE/IDAT/IEND -> zlib/DEFLATE inflate
 * (stored + fixed + dynamic Huffman) -> per-scanline unfilter (None/Sub/
 * Up/Average/Paeth) -> Adam7 de-interlace -> colour conversion to 0x00RRGGBB
 * (alpha blended against white).
 *
 * Supports colour types 0 (gray), 2 (RGB), 3 (palette), 4 (gray+alpha),
 * 6 (RGBA); bit depths 1/2/4/8/16.  Interlaced (Adam7) PNGs supported.
 */
#include "zeroos/desktop/zimage.h"
#include "zeroos/desktop/common.h"

/* ---- little/big helpers -------------------------------------------- */

static uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void zi_memcpy(void *d, const void *s, size_t n) {
    uint8_t *a = (uint8_t *)d;
    const uint8_t *b = (const uint8_t *)s;
    while (n--)
        *a++ = *b++;
}

/* ---- DEFLATE (RFC 1951) inflate ------------------------------------- */

#define ZI_MAXBITS 15
#define ZI_MAXSYM 288

struct zi_huff {
    /* fast lookup: 9-bit table, then canonical decode fallback */
    int16_t count[ZI_MAXBITS + 1];
    int16_t symbol[ZI_MAXSYM];
    int16_t first_code[ZI_MAXBITS + 1]; /* canonical first code per len */
    int16_t first_sym[ZI_MAXBITS + 1];  /* first symbol index per len */
    int16_t sym_of[ZI_MAXSYM];          /* symbol list by code order */
};

struct zi_bit {
    const uint8_t *p;
    uint32_t len, pos; /* byte pos */
    uint32_t bitbuf;
    int bitcnt;
};

static int zi_bits(struct zi_bit *b, int n) {
    while (b->bitcnt < n) {
        if (b->pos >= b->len)
            return -1;
        b->bitbuf |= (uint32_t)b->p[b->pos++] << b->bitcnt;
        b->bitcnt += 8;
    }
    {
        int v = (int)(b->bitbuf & ((1u << n) - 1));
        b->bitbuf >>= n;
        b->bitcnt -= n;
        return v;
    }
}

static int zi_huff_build(struct zi_huff *h, const uint8_t *lengths, int n) {
    int i, code, len, sym_idx[ZI_MAXBITS + 1];
    for (i = 0; i <= ZI_MAXBITS; ++i) {
        h->count[i] = 0;
        h->first_code[i] = 0;
        h->first_sym[i] = 0;
    }
    for (i = 0; i < n; ++i)
        h->count[lengths[i]]++;
    h->count[0] = 0;
    code = 0;
    h->count[0] = 0;
    {
        int bl_count[ZI_MAXBITS + 1];
        for (i = 0; i <= ZI_MAXBITS; ++i)
            bl_count[i] = h->count[i];
        for (len = 1; len <= ZI_MAXBITS; ++len) {
            code = (code + bl_count[len - 1]) << 1;
            sym_idx[len] = (int)(h->first_sym[len - 1] + h->count[len - 1]);
            h->first_code[len] = (int16_t)code;
            h->first_sym[len] = (int16_t)sym_idx[len];
        }
        for (i = 0; i < n; ++i) {
            if (lengths[i]) {
                int l = lengths[i];
                h->sym_of[sym_idx[l]++] = (int16_t)i;
            }
        }
    }
    (void)code;
    return 0;
}

static int zi_huff_decode(struct zi_bit *b, const struct zi_huff *h) {
    int code = 0, len, first, cnt;
    for (len = 1; len <= ZI_MAXBITS; ++len) {
        int bit = zi_bits(b, 1);
        if (bit < 0)
            return -1;
        code = (code << 1) | bit;
        cnt = h->count[len];
        first = h->first_code[len];
        if (code - first < cnt && code >= first)
            return h->sym_of[h->first_sym[len] + (code - first)];
    }
    return -1;
}

static int zi_inflate_raw(struct zi_bit *b, uint8_t *out, uint32_t cap,
                          uint32_t *out_len);

static int zi_stored(struct zi_bit *b, uint8_t *out, uint32_t cap,
                     uint32_t *out_len) {
    uint32_t n, i;
    /* align to byte */
    b->bitbuf = 0;
    b->bitcnt = 0;
    if (b->pos + 4 > b->len)
        return -1;
    n = (uint32_t)b->p[b->pos] | ((uint32_t)b->p[b->pos + 1] << 8);
    b->pos += 4;
    if (b->pos + n > b->len || *out_len + n > cap)
        return -1;
    for (i = 0; i < n; ++i)
        out[(*out_len)++] = b->p[b->pos++];
    return 0;
}

static const uint16_t zi_len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t zi_len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t zi_dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
    8193, 12289, 16385, 24577};
static const uint8_t zi_dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static void zi_build_fixed(struct zi_huff *lit, struct zi_huff *dist) {
    uint8_t lens[288];
    int i;
    for (i = 0; i < 144; ++i) lens[i] = 8;
    for (; i < 256; ++i) lens[i] = 9;
    for (; i < 280; ++i) lens[i] = 7;
    for (; i < 288; ++i) lens[i] = 8;
    zi_huff_build(lit, lens, 288);
    for (i = 0; i < 30; ++i) lens[i] = 5;
    zi_huff_build(dist, lens, 30);
}

static int zi_codes(struct zi_bit *b, const struct zi_huff *lit,
                    const struct zi_huff *dist, uint8_t *out, uint32_t cap,
                    uint32_t *out_len) {
    for (;;) {
        int sym = zi_huff_decode(b, lit);
        if (sym < 0)
            return -1;
        if (sym < 256) {
            if (*out_len >= cap)
                return -1;
            out[(*out_len)++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            int li = sym - 257, len, d, dsym;
            uint32_t distv, i;
            if (li >= 29)
                return -1;
            len = zi_len_base[li] + zi_bits(b, zi_len_extra[li]);
            if (len < 0)
                return -1;
            dsym = zi_huff_decode(b, dist);
            if (dsym < 0 || dsym >= 30)
                return -1;
            d = zi_bits(b, zi_dist_extra[dsym]);
            if (d < 0)
                return -1;
            distv = (uint32_t)zi_dist_base[dsym] + (uint32_t)d;
            if (distv > *out_len || *out_len + (uint32_t)len > cap)
                return -1;
            for (i = 0; i < (uint32_t)len; ++i) {
                out[*out_len] = out[*out_len - distv];
                (*out_len)++;
            }
        }
    }
}

static int zi_dynamic(struct zi_bit *b, uint8_t *out, uint32_t cap,
                      uint32_t *out_len) {
    static const int clen_order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5,
                                       11, 4, 12, 3, 13, 2, 14, 1, 15};
    struct zi_huff clen_h, lit_h, dist_h;
    uint8_t clen_lens[19], lens[288 + 32];
    int hlit, hdist, hclen, i, n = 0, sym, rep;
    hlit = zi_bits(b, 5) + 257;
    hdist = zi_bits(b, 5) + 1;
    hclen = zi_bits(b, 4) + 4;
    if (hlit > 286 || hdist > 30 || hlit < 0 || hdist < 0 || hclen < 4)
        return -1;
    for (i = 0; i < 19; ++i)
        clen_lens[i] = 0;
    for (i = 0; i < hclen; ++i) {
        int v = zi_bits(b, 3);
        if (v < 0)
            return -1;
        clen_lens[clen_order[i]] = (uint8_t)v;
    }
    zi_huff_build(&clen_h, clen_lens, 19);
    while (n < hlit + hdist) {
        sym = zi_huff_decode(b, &clen_h);
        if (sym < 0)
            return -1;
        if (sym < 16) {
            lens[n++] = (uint8_t)sym;
        } else {
            uint8_t v = 0;
            if (sym == 16) {
                if (n == 0)
                    return -1;
                v = lens[n - 1];
                rep = zi_bits(b, 2) + 3;
            } else if (sym == 17) {
                rep = zi_bits(b, 3) + 3;
            } else {
                rep = zi_bits(b, 7) + 11;
            }
            if (rep < 0 || n + rep > hlit + hdist)
                return -1;
            while (rep--)
                lens[n++] = v;
        }
    }
    zi_huff_build(&lit_h, lens, hlit);
    zi_huff_build(&dist_h, lens + hlit, hdist);
    return zi_codes(b, &lit_h, &dist_h, out, cap, out_len);
}

static int zi_inflate_raw(struct zi_bit *b, uint8_t *out, uint32_t cap,
                          uint32_t *out_len) {
    int last;
    *out_len = 0;
    do {
        int type;
        last = zi_bits(b, 1);
        type = zi_bits(b, 2);
        if (last < 0 || type < 0)
            return -1;
        if (type == 0) {
            if (zi_stored(b, out, cap, out_len) < 0)
                return -1;
        } else if (type == 1) {
            struct zi_huff lit, dist;
            zi_build_fixed(&lit, &dist);
            if (zi_codes(b, &lit, &dist, out, cap, out_len) < 0)
                return -1;
        } else if (type == 2) {
            if (zi_dynamic(b, out, cap, out_len) < 0)
                return -1;
        } else {
            return -1;
        }
    } while (!last);
    return 0;
}

/* zlib wrapper: 2-byte header + deflate + 4-byte adler32 (skipped) */
static int zi_inflate(const uint8_t *src, uint32_t len, uint8_t *out,
                      uint32_t cap, uint32_t *out_len) {
    struct zi_bit b;
    if (len < 6)
        return -1;
    if ((src[0] & 0x0f) != 8 || ((src[0] * 256 + src[1]) % 31) != 0)
        return -1;
    b.p = src + 2;
    b.len = len - 6;
    b.pos = 0;
    b.bitbuf = 0;
    b.bitcnt = 0;
    return zi_inflate_raw(&b, out, cap, out_len);
}

/* ---- PNG ------------------------------------------------------------- */

#define PNG_MAX_DIM 8192

struct png_info {
    int32_t w, h;
    int bit_depth, color_type, interlace;
    uint8_t palette[256 * 3];
    int palette_n;
    const uint8_t *idat[64];
    uint32_t idat_len[64];
    int idat_n;
};

static int png_parse(struct png_info *pi, const uint8_t *d, uint32_t len) {
    uint32_t pos = 8;
    int got_ihdr = 0;
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (len < 8)
        return -1;
    for (int i = 0; i < 8; ++i)
        if (d[i] != sig[i])
            return -1;
    pi->palette_n = 0;
    pi->idat_n = 0;
    while (pos + 8 <= len) {
        uint32_t clen = rd_be32(d + pos);
        const uint8_t *type = d + pos + 4;
        const uint8_t *data = d + pos + 8;
        if (clen > len || pos + 12 + clen > len)
            return -1;
        if (type[0] == 'I' && type[1] == 'H' && type[2] == 'D' &&
            type[3] == 'R') {
            if (clen != 13)
                return -1;
            pi->w = (int32_t)rd_be32(data);
            pi->h = (int32_t)rd_be32(data + 4);
            pi->bit_depth = data[8];
            pi->color_type = data[9];
            pi->interlace = data[12];
            if (pi->w <= 0 || pi->h <= 0 || pi->w > PNG_MAX_DIM ||
                pi->h > PNG_MAX_DIM)
                return -1;
            if (data[10] != 0 || data[11] != 0)
                return -1; /* compression/filter method */
            if (pi->interlace != 0 && pi->interlace != 1)
                return -1;
            got_ihdr = 1;
        } else if (type[0] == 'P' && type[1] == 'L' && type[2] == 'T' &&
                   type[3] == 'E') {
            uint32_t n = clen / 3, i;
            if (n > 256)
                return -1;
            for (i = 0; i < n * 3; ++i)
                pi->palette[i] = data[i];
            pi->palette_n = (int)n;
        } else if (type[0] == 'I' && type[1] == 'D' && type[2] == 'A' &&
                   type[3] == 'T') {
            if (pi->idat_n >= 64)
                return -1;
            pi->idat[pi->idat_n] = data;
            pi->idat_len[pi->idat_n] = clen;
            pi->idat_n++;
        } else if (type[0] == 'I' && type[1] == 'E' && type[2] == 'N' &&
                   type[3] == 'D') {
            break;
        }
        pos += 12 + clen;
    }
    return got_ihdr && pi->idat_n > 0 ? 0 : -1;
}

static int png_channels(int color_type) {
    switch (color_type) {
    case 0: return 1; /* gray */
    case 2: return 3; /* rgb */
    case 3: return 1; /* palette */
    case 4: return 2; /* gray+alpha */
    case 6: return 4; /* rgba */
    default: return 0;
    }
}

/* bits per pixel (for scanline byte length) */
static int png_bpp_bits(const struct png_info *pi) {
    return png_channels(pi->color_type) * pi->bit_depth;
}

static int png_scanline_bytes(int32_t w, const struct png_info *pi) {
    int bits = png_bpp_bits(pi);
    return (int)(((int64_t)w * bits + 7) / 8);
}

static uint8_t paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc)
        return (uint8_t)a;
    if (pb <= pc)
        return (uint8_t)b;
    return (uint8_t)c;
}

/* unfilter one scanline in place; `cur` includes the filter byte at [0] */
static void png_unfilter(uint8_t *cur, const uint8_t *prev, int32_t len,
                         int bpp) {
    int filter = cur[0];
    int32_t i;
    uint8_t *p = cur + 1;
    switch (filter) {
    case 0:
        break;
    case 1:
        for (i = bpp; i < len; ++i)
            p[i] = (uint8_t)(p[i] + p[i - bpp]);
        break;
    case 2:
        if (prev)
            for (i = 0; i < len; ++i)
                p[i] = (uint8_t)(p[i] + prev[1 + i]);
        break;
    case 3:
        for (i = 0; i < len; ++i) {
            int a = i >= bpp ? p[i - bpp] : 0;
            int b = prev ? prev[1 + i] : 0;
            p[i] = (uint8_t)(p[i] + (a + b) / 2);
        }
        break;
    case 4:
        for (i = 0; i < len; ++i) {
            int a = i >= bpp ? p[i - bpp] : 0;
            int b = prev ? prev[1 + i] : 0;
            int c = (prev && i >= bpp) ? prev[1 + i - bpp] : 0;
            p[i] = (uint8_t)(p[i] + paeth(a, b, c));
        }
        break;
    default:
        break;
    }
}

/* sample `bit_depth`-bit sample #n from a packed scanline */
static int png_sample(const uint8_t *line, int n, int bit_depth) {
    switch (bit_depth) {
    case 1: return (line[n >> 3] >> (7 - (n & 7))) & 1;
    case 2: return (line[n >> 2] >> (6 - 2 * (n & 3))) & 3;
    case 4: return (line[n >> 1] >> (4 - 4 * (n & 1))) & 15;
    case 8: return line[n];
    case 16: return line[n * 2]; /* high byte */
    default: return 0;
    }
}

static uint32_t png_blend_white(uint32_t rgb, int alpha) {
    /* alpha 0..255, blend rgb over white */
    int r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
    r = (r * alpha + 255 * (255 - alpha)) / 255;
    g = (g * alpha + 255 * (255 - alpha)) / 255;
    b = (b * alpha + 255 * (255 - alpha)) / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static uint32_t png_pixel(const struct png_info *pi, const uint8_t *line,
                          int32_t x) {
    int bd = pi->bit_depth;
    int ch = png_channels(pi->color_type);
    if (pi->color_type == 3) { /* palette */
        int idx = png_sample(line, x, bd);
        if (idx >= pi->palette_n)
            return 0;
        return ((uint32_t)pi->palette[idx * 3] << 16) |
               ((uint32_t)pi->palette[idx * 3 + 1] << 8) |
               (uint32_t)pi->palette[idx * 3 + 2];
    }
    if (pi->color_type == 0) { /* gray */
        int v = png_sample(line, x, bd);
        if (bd < 8)
            v = v * 255 / ((1 << bd) - 1);
        return ((uint32_t)v << 16) | ((uint32_t)v << 8) | (uint32_t)v;
    }
    if (pi->color_type == 4) { /* gray+alpha */
        int stride = bd == 16 ? 2 : 1;
        int g = png_sample(line, x * 2, bd);
        int a = bd == 16 ? line[(x * 2 + 1) * 2] : line[x * 2 + 1];
        (void)stride;
        if (bd < 8)
            g = g * 255 / ((1 << bd) - 1);
        {
            uint32_t rgb = ((uint32_t)g << 16) | ((uint32_t)g << 8) | (uint32_t)g;
            return png_blend_white(rgb, a);
        }
    }
    /* 2 = rgb, 6 = rgba */
    {
        int bytes_per_sample = bd == 16 ? 2 : 1;
        int idx = x * ch;
        int r = line[idx * bytes_per_sample];
        int g = line[(idx + 1) * bytes_per_sample];
        int b = line[(idx + 2) * bytes_per_sample];
        uint32_t rgb = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        if (pi->color_type == 6) {
            int a = line[(idx + 3) * bytes_per_sample];
            return png_blend_white(rgb, a);
        }
        return rgb;
    }
}

/* decode one non-interlaced pass (or Adam7 pass) into the image */
static int png_decode_pass(const struct png_info *pi, const uint8_t *raw,
                           uint32_t raw_len, uint32_t *raw_pos, uint32_t *out,
                           int32_t x0, int32_t y0, int32_t dx, int32_t dy,
                           int32_t pw, int32_t ph, uint8_t *linebuf,
                           uint8_t *prevbuf) {
    int32_t y, x;
    int sl = png_scanline_bytes(pw, pi);
    int bpp = png_bpp_bits(pi) / 8;
    if (bpp < 1)
        bpp = 1;
    for (y = 0; y < ph; ++y) {
        uint8_t *cur = linebuf;
        if (*raw_pos + (uint32_t)sl + 1 > raw_len)
            return -1;
        zi_memcpy(cur, raw + *raw_pos, (size_t)sl + 1);
        *raw_pos += (uint32_t)sl + 1;
        png_unfilter(cur, y ? prevbuf : 0, sl, bpp);
        zi_memcpy(prevbuf, cur, (size_t)sl + 1);
        for (x = 0; x < pw; ++x) {
            int32_t px = x0 + x * dx, py = y0 + y * dy;
            if (px < pi->w && py < pi->h)
                out[(int32_t)py * pi->w + px] = png_pixel(pi, cur + 1, x);
        }
    }
    return 0;
}

int zpng_decode(const uint8_t *data, uint32_t len, uint32_t *out,
                int32_t *out_w, int32_t *out_h) {
    struct png_info pi;
    uint8_t *idat = 0;
    uint32_t idat_len = 0, idat_cap = 0, i, raw_len = 0;
    uint8_t *raw = 0;
    uint8_t *linebuf = 0, *prevbuf = 0;
    int rc = -1;
    if (png_parse(&pi, data, len) < 0)
        return -1;
    if (out_w)
        *out_w = pi.w;
    if (out_h)
        *out_h = pi.h;
    /* concat IDAT chunks */
    for (i = 0; i < (uint32_t)pi.idat_n; ++i)
        idat_len += pi.idat_len[i];
    if (idat_len == 0 || idat_len > 64u * 1024 * 1024)
        return -1;
    /* static caps: browser provides `out`; idat scratch via small stack
     * buffers is unsafe for big images, so we inflate per concatenated
     * stream into a fixed scratch when it fits, else fail honestly */
    {
        /* worst case raw size: (scanline_bytes+1) * h (+adam7 same total) */
        int32_t sl = png_scanline_bytes(pi.w, &pi);
        uint64_t worst = (uint64_t)(sl + 1) * (uint64_t)pi.h;
        if (worst > 256u * 1024 * 1024)
            return -1;
        raw = (uint8_t *)0; /* filled below via caller-independent pool */
        /* use a fixed static scratch for inflate output */
        static uint8_t raw_pool[32u * 1024 * 1024];
        if (worst > sizeof(raw_pool))
            return -1;
        raw = raw_pool;
        /* concatenated idat also needs a buffer */
        static uint8_t idat_pool[16u * 1024 * 1024];
        if (idat_len > sizeof(idat_pool))
            return -1;
        idat = idat_pool;
        idat_cap = idat_len;
        (void)idat_cap;
    }
    {
        uint32_t o = 0;
        for (i = 0; i < (uint32_t)pi.idat_n; ++i) {
            zi_memcpy(idat + o, pi.idat[i], pi.idat_len[i]);
            o += pi.idat_len[i];
        }
    }
    if (zi_inflate(idat, idat_len, raw, 32u * 1024 * 1024, &raw_len) < 0)
        return -1;
    /* line buffers: max scanline = (w * bpp + 7)/8 + 1 <= w*8 + 8 */
    {
        static uint8_t lb_pool[16u * 1024 * 1024];
        int32_t sl = png_scanline_bytes(pi.w, &pi);
        uint64_t need = (uint64_t)(sl + 1) * 2;
        if (need > sizeof(lb_pool))
            return -1;
        linebuf = lb_pool;
        prevbuf = lb_pool + (sl + 1);
    }
    {
        uint32_t pos = 0;
        static const int32_t adam_x0[7] = {0, 4, 0, 2, 0, 1, 0};
        static const int32_t adam_y0[7] = {0, 0, 4, 0, 2, 0, 1};
        static const int32_t adam_dx[7] = {8, 8, 4, 4, 2, 2, 1};
        static const int32_t adam_dy[7] = {8, 8, 8, 4, 4, 2, 2};
        if (!pi.interlace) {
            rc = png_decode_pass(&pi, raw, raw_len, &pos, out, 0, 0, 1, 1,
                                 pi.w, pi.h, linebuf, prevbuf);
        } else {
            int p;
            rc = 0;
            for (p = 0; p < 7 && rc == 0; ++p) {
                int32_t pw = (pi.w - adam_x0[p] + adam_dx[p] - 1) / adam_dx[p];
                int32_t ph = (pi.h - adam_y0[p] + adam_dy[p] - 1) / adam_dy[p];
                if (pw <= 0 || ph <= 0)
                    continue;
                rc = png_decode_pass(&pi, raw, raw_len, &pos, out,
                                     adam_x0[p], adam_y0[p], adam_dx[p],
                                     adam_dy[p], pw, ph, linebuf, prevbuf);
            }
        }
    }
    return rc;
}
