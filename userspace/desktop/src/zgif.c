/* zgif.c — GIF87a/89a decoder: LZW, palettes, transparency, animation.
 *
 * Freestanding.  Static pools for the canvas + previous-frame copy.
 */
#include "zeroos/desktop/zgif.h"
#include <stddef.h>

static uint8_t zg_lzw_stack[4096];
static uint8_t zg_lzw_buf[4096];
static uint16_t zg_lzw_prefix[4096];
static uint8_t zg_lzw_suffix[4096];
/* NOTE: a full 4096x4096 canvas would be 64MB — too big.  The browser
 * caps GIFs at 1024x1024 (4MB canvas) which is what this pool holds. */
#define ZG_CANVAS_PX (1024 * 1024)
static uint32_t zg_frame[ZG_CANVAS_PX];
static uint32_t zg_prev[ZG_CANVAS_PX];

static void zg_memset(void *d, int v, size_t n) {
    uint8_t *p = (uint8_t *)d;
    while (n--)
        *p++ = (uint8_t)v;
}
static void zg_memcpy(void *d, const void *s, size_t n) {
    uint8_t *a = (uint8_t *)d;
    const uint8_t *b = (const uint8_t *)s;
    while (n--)
        *a++ = *b++;
}

struct zg_reader {
    const uint8_t *d;
    uint32_t len;
    uint32_t pos;
};

static int zg_u8(struct zg_reader *r, uint8_t *o) {
    if (r->pos >= r->len)
        return -1;
    *o = r->d[r->pos++];
    return 0;
}
static int zg_u16(struct zg_reader *r, uint16_t *o) {
    if (r->pos + 1 >= r->len)
        return -1;
    *o = (uint16_t)(r->d[r->pos] | (r->d[r->pos + 1] << 8));
    r->pos += 2;
    return 0;
}

int zgif_sniff(const uint8_t *d, uint32_t len) {
    return len >= 6 && d[0] == 'G' && d[1] == 'I' && d[2] == 'F' &&
           d[3] == '8' && (d[4] == '7' || d[4] == '9') && d[5] == 'a';
}

int zgif_probe(const uint8_t *d, uint32_t len, int32_t *w, int32_t *h) {
    if (!zgif_sniff(d, len) || len < 10)
        return -1;
    *w = (int32_t)(d[6] | (d[7] << 8));
    *h = (int32_t)(d[8] | (d[9] << 8));
    if (*w <= 0 || *h <= 0 || *w > ZGIF_MAX_DIM || *h > ZGIF_MAX_DIM)
        return -1;
    return 0;
}

/* ---- LZW decode of one frame's pixel stream --------------------------- */

struct zg_bits {
    const uint8_t *d;
    uint32_t len;
    uint32_t pos;
    uint32_t acc;
    int nbits;
};

static int zg_lzw_frame(struct zg_reader *r, int min_code_size,
                        uint8_t *out, uint32_t out_cap, uint32_t *out_len) {
    /* read sub-blocks into zg_lzw_buf */
    uint32_t blen = 0;
    struct zg_bits b;
    int clear = 1 << min_code_size, eoi = clear + 1;
    int code_size = min_code_size + 1, next_code = eoi + 1;
    int prev = -1, first = 0;
    uint32_t i;

    for (;;) {
        uint8_t sz;
        if (zg_u8(r, &sz) < 0)
            return -1;
        if (sz == 0)
            break;
        if (blen + sz > sizeof(zg_lzw_buf))
            return -1;
        for (i = 0; i < sz; ++i) {
            uint8_t v;
            if (zg_u8(r, &v) < 0)
                return -1;
            zg_lzw_buf[blen++] = v;
        }
    }
    b.d = zg_lzw_buf;
    b.len = blen;
    b.pos = 0;
    b.acc = 0;
    b.nbits = 0;

    for (i = 0; i < (uint32_t)clear; ++i) {
        zg_lzw_prefix[i] = 0xffff;
        zg_lzw_suffix[i] = (uint8_t)i;
    }
    *out_len = 0;

    for (;;) {
        int code = -1;
        while (b.nbits < code_size) {
            if (b.pos >= b.len)
                return -1; /* truncated (missing EOI is tolerated) */
            b.acc |= (uint32_t)b.d[b.pos++] << b.nbits;
            b.nbits += 8;
        }
        code = (int)(b.acc & ((1u << code_size) - 1));
        b.acc >>= code_size;
        b.nbits -= code_size;

        if (code == clear) {
            code_size = min_code_size + 1;
            next_code = eoi + 1;
            prev = -1;
            continue;
        }
        if (code == eoi)
            break;
        if (prev < 0) {
            /* first symbol after clear: must be a literal */
            if (code >= clear || *out_len >= out_cap)
                return -1;
            out[(*out_len)++] = (uint8_t)code;
            prev = code;
            first = code;
            continue;
        }
        {
            int in_code = code;
            int sp = 0;
            if (code >= next_code) {
                /* code == next_code special case: prev + first(prev) */
                if (code > next_code)
                    return -1;
                zg_lzw_stack[sp++] = (uint8_t)first;
                code = prev;
            }
            while (code >= clear) {
                if (sp >= (int)sizeof(zg_lzw_stack) - 1)
                    return -1;
                zg_lzw_stack[sp++] = zg_lzw_suffix[code];
                code = zg_lzw_prefix[code];
                if (code == 0xffff)
                    return -1;
            }
            first = code;
            zg_lzw_stack[sp++] = (uint8_t)code;
            while (sp > 0 && *out_len < out_cap)
                out[(*out_len)++] = zg_lzw_stack[--sp];
            /* add new dictionary entry */
            if (next_code < 4096) {
                zg_lzw_prefix[next_code] = (uint16_t)prev;
                zg_lzw_suffix[next_code] = (uint8_t)first;
                next_code++;
                if (next_code == (1 << code_size) && code_size < 12)
                    code_size++;
            }
            prev = in_code;
        }
    }
    return 0;
}

/* ---- frame walking ---------------------------------------------------- */

struct zg_frame_info {
    uint16_t left, top, w, h;
    uint8_t has_lct, interlaced, has_trans;
    uint8_t trans_idx;
    uint8_t disposal;
    uint16_t delay_cs; /* centiseconds */
    const uint8_t *lct; /* 3*ncolors or 0 */
    uint16_t lct_n;
    uint32_t data_pos;  /* start of LZW min-code-size byte */
};

static int zg_skip_blocks(struct zg_reader *r) {
    for (;;) {
        uint8_t sz;
        if (zg_u8(r, &sz) < 0)
            return -1;
        if (sz == 0)
            return 0;
        r->pos += sz;
        if (r->pos > r->len)
            return -1;
    }
}

/* parse the GIF header + walk to frame `target`; fills fi and advances
 * the reader to the frame's LZW data.  Returns 0 ok, -1 malformed,
 * -2 fewer frames than target. */
static int zg_walk_to_frame(struct zg_reader *r, int target,
                            struct zg_frame_info *fi, uint8_t *gct,
                            int gct_n, int32_t *sw, int32_t *sh,
                            uint8_t *bg_idx) {
    uint8_t flags;
    int cur = 0;
    uint16_t w, h;
    uint8_t bg, aspect;
    struct zg_frame_info cur_fi;
    uint8_t pending_disposal = 0;
    uint16_t pending_delay = 0;
    uint8_t pending_trans = 0, pending_has_trans = 0;

    zg_memset(&cur_fi, 0, sizeof(cur_fi));
    if (!zgif_sniff(r->d, r->len) || r->len < 13)
        return -1;
    r->pos = 6;
    if (zg_u16(r, &w) < 0 || zg_u16(r, &h) < 0)
        return -1;
    if (zg_u8(r, &flags) < 0 || zg_u8(r, &bg) < 0 || zg_u8(r, &aspect) < 0)
        return -1;
    *sw = w;
    *sh = h;
    *bg_idx = bg;
    if (flags & 0x80) {
        int n = 1 << ((flags & 7) + 1);
        int i;
        for (i = 0; i < n && i < 256; ++i) {
            if (r->pos + 3 > r->len)
                return -1;
            if (gct) {
                gct[i * 3] = r->d[r->pos];
                gct[i * 3 + 1] = r->d[r->pos + 1];
                gct[i * 3 + 2] = r->d[r->pos + 2];
            }
            r->pos += 3;
        }
        if (gct_n >= 0 && n > gct_n)
            return -1;
    }
    for (;;) {
        uint8_t intro;
        if (zg_u8(r, &intro) < 0)
            return -2; /* ran out of frames */
        if (intro == 0x3b) /* trailer */
            return -2;
        if (intro == 0x21) {
            uint8_t label;
            if (zg_u8(r, &label) < 0)
                return -1;
            if (label == 0xf9) {
                /* graphic control extension */
                uint8_t sz, p2;
                if (zg_u8(r, &sz) < 0 || sz < 4)
                    return -1;
                if (zg_u8(r, &p2) < 0)
                    return -1;
                pending_disposal = (p2 >> 2) & 7;
                pending_has_trans = p2 & 1;
                if (zg_u16(r, &pending_delay) < 0)
                    return -1;
                if (zg_u8(r, &pending_trans) < 0)
                    return -1;
                /* skip remaining sub-blocks */
                if (r->pos < r->len)
                    r->pos += sz - 4;
                if (zg_skip_blocks(r) < 0)
                    return -1;
            } else {
                if (zg_skip_blocks(r) < 0)
                    return -1;
            }
            continue;
        }
        if (intro == 0x2c) {
            /* image descriptor */
            uint16_t l, t, iw, ih;
            uint8_t f;
            if (zg_u16(r, &l) < 0 || zg_u16(r, &t) < 0 ||
                zg_u16(r, &iw) < 0 || zg_u16(r, &ih) < 0)
                return -1;
            if (zg_u8(r, &f) < 0)
                return -1;
            zg_memset(&cur_fi, 0, sizeof(cur_fi));
            cur_fi.left = l;
            cur_fi.top = t;
            cur_fi.w = iw;
            cur_fi.h = ih;
            cur_fi.has_lct = (f & 0x80) != 0;
            cur_fi.interlaced = (f & 0x40) != 0;
            cur_fi.disposal = pending_disposal;
            cur_fi.delay_cs = pending_delay;
            cur_fi.has_trans = pending_has_trans;
            cur_fi.trans_idx = pending_trans;
            pending_disposal = 0;
            pending_delay = 0;
            pending_has_trans = 0;
            if (cur_fi.has_lct) {
                int n = 1 << ((f & 7) + 1);
                cur_fi.lct_n = (uint16_t)n;
                if (r->pos + (uint32_t)n * 3 > r->len)
                    return -1;
                cur_fi.lct = r->d + r->pos;
                r->pos += (uint32_t)n * 3;
            }
            if (cur == target) {
                fi->left = l;
                fi->top = t;
                fi->w = iw;
                fi->h = ih;
                fi->has_lct = cur_fi.has_lct;
                fi->interlaced = cur_fi.interlaced;
                fi->has_trans = cur_fi.has_trans;
                fi->trans_idx = cur_fi.trans_idx;
                fi->disposal = cur_fi.disposal;
                fi->delay_cs = cur_fi.delay_cs;
                fi->lct = cur_fi.lct;
                fi->lct_n = cur_fi.lct_n;
                fi->data_pos = r->pos;
                return 0;
            }
            /* skip this frame's data */
            {
                uint8_t mcs;
                if (zg_u8(r, &mcs) < 0)
                    return -1;
                if (zg_skip_blocks(r) < 0)
                    return -1;
            }
            ++cur;
            continue;
        }
        return -1; /* unknown block */
    }
}

/* deinterlace rows for GIF pass scheme */
static int zg_row_index(int y, int h) {
    /* pass 1: start 0 step 8; pass 2: start 4 step 8; pass 3: start 2
     * step 4; pass 4: start 1 step 2 — y is the stored (interlaced) row */
    int src = 0, out = 0;
    static const int start[4] = {0, 4, 2, 1};
    static const int step[4] = {8, 8, 4, 2};
    int p;
    (void)src;
    (void)out;
    /* build a mapping: iterate the pass rows in stored order */
    for (p = 0; p < 4; ++p) {
        int yy;
        for (yy = start[p]; yy < h; yy += step[p]) {
            if (y == 0)
                return yy; /* y counts stored rows sequentially */
            --y;
        }
    }
    return -1;
}

int zgif_frame_count(const uint8_t *d, uint32_t len) {
    int n = 0;
    struct zg_reader r;
    uint8_t gct[256 * 3];
    int32_t sw, sh;
    uint8_t bg;
    if (!zgif_sniff(d, len))
        return -1;
    r.d = d;
    r.len = len;
    r.pos = 0;
    for (;;) {
        struct zg_frame_info fi;
        int rc = zg_walk_to_frame(&r, n, &fi, gct, 256, &sw, &sh, &bg);
        if (rc == -2)
            break;
        if (rc < 0)
            return -1;
        ++n;
        if (n > ZGIF_MAX_FRAMES)
            return n;
        /* reset reader for next frame scan */
        r.pos = 0;
    }
    return n > 0 ? n : -1;
}

int zgif_frame_delay(const uint8_t *d, uint32_t len, int idx) {
    struct zg_reader r;
    uint8_t gct[256 * 3];
    int32_t sw, sh;
    uint8_t bg;
    struct zg_frame_info fi;
    int rc;
    if (idx < 0)
        return -1;
    r.d = d;
    r.len = len;
    r.pos = 0;
    rc = zg_walk_to_frame(&r, idx, &fi, gct, 256, &sw, &sh, &bg);
    if (rc < 0)
        return -1;
    if (fi.delay_cs == 0)
        return 100; /* browsers treat 0 as ~100ms */
    return (int)fi.delay_cs * 10;
}

static int zg_decode_frame_into(const uint8_t *d, uint32_t len, int idx,
                                uint32_t *canvas, uint32_t *prev, int first,
                                int apply_disposal) {
    struct zg_reader r;
    uint8_t gct[256 * 3];
    int32_t sw, sh;
    uint8_t bg;
    struct zg_frame_info fi;
    int rc;
    uint8_t mcs;
    const uint8_t *pal;
    int pal_n;
    static uint8_t idxbuf[ZG_CANVAS_PX];
    uint32_t npx = 0;
    int x, y;

    r.d = d;
    r.len = len;
    r.pos = 0;
    rc = zg_walk_to_frame(&r, idx, &fi, gct, 256, &sw, &sh, &bg);
    if (rc < 0)
        return -1;
    if (sw <= 0 || sh <= 0 || sw * (int64_t)sh > ZG_CANVAS_PX)
        return -1;
    r.pos = fi.data_pos;
    if (zg_u8(&r, &mcs) < 0 || mcs < 2 || mcs > 8)
        return -1;
    if (zg_lzw_frame(&r, mcs, idxbuf, sizeof(idxbuf), &npx) < 0)
        return -1;
    if (npx < (uint32_t)fi.w * fi.h)
        return -1;

    pal = fi.has_lct ? fi.lct : gct;
    pal_n = fi.has_lct ? fi.lct_n : 256;
    if (!pal)
        return -1;

    if (first) {
        /* clear canvas to background colour (browsers use white when the
         * background index equals the transparent index) */
        uint32_t bgc = 0xffffff;
        if (!(fi.has_trans && bg == fi.trans_idx)) {
            if (bg < pal_n)
                bgc = ((uint32_t)pal[bg * 3] << 16) |
                      ((uint32_t)pal[bg * 3 + 1] << 8) | pal[bg * 3 + 2];
        }
        for (x = 0; x < sw * sh; ++x)
            canvas[x] = bgc;
        zg_memcpy(prev, canvas, (size_t)sw * (size_t)sh * 4);
    }

    /* save the canvas for disposal=3 (restore to previous) */
    if (fi.disposal == 3)
        zg_memcpy(prev, canvas, (size_t)sw * (size_t)sh * 4);

    for (y = 0; y < fi.h; ++y) {
        int sy = y;
        if (fi.interlaced)
            sy = zg_row_index(y, fi.h);
        if (sy < 0 || fi.top + sy >= sh)
            continue;
        for (x = 0; x < fi.w; ++x) {
            int dx = fi.left + x;
            uint8_t ci;
            if (dx >= sw)
                continue;
            ci = idxbuf[(size_t)y * fi.w + x];
            if (fi.has_trans && ci == fi.trans_idx)
                continue; /* transparent: leave canvas pixel */
            if (ci >= pal_n)
                continue;
            canvas[(size_t)(fi.top + sy) * sw + dx] =
                ((uint32_t)pal[ci * 3] << 16) | ((uint32_t)pal[ci * 3 + 1] << 8) |
                pal[ci * 3 + 2];
        }
    }

    /* disposal applies after the frame's DISPLAY period, i.e. right
     * before the next frame is rendered */
    if (!apply_disposal)
        return 0;
    if (fi.disposal == 2) {
        /* restore frame area to background (transparent -> white) */
        uint32_t bgc = 0xffffff;
        if (bg < pal_n && !(fi.has_trans && bg == fi.trans_idx))
            bgc = ((uint32_t)pal[bg * 3] << 16) |
                  ((uint32_t)pal[bg * 3 + 1] << 8) | pal[bg * 3 + 2];
        for (y = 0; y < fi.h; ++y) {
            int cy = fi.top + y;
            if (cy >= sh)
                break;
            for (x = 0; x < fi.w; ++x) {
                int cx = fi.left + x;
                if (cx >= sw)
                    break;
                canvas[(size_t)cy * sw + cx] = bgc;
            }
        }
    } else if (fi.disposal == 3) {
        zg_memcpy(canvas, prev, (size_t)sw * (size_t)sh * 4);
    }
    return 0;
}

int zgif_decode(const uint8_t *d, uint32_t len, uint32_t *out) {
    int32_t w, h;
    if (zgif_probe(d, len, &w, &h) < 0)
        return -1;
    if (w * (int64_t)h > ZG_CANVAS_PX)
        return -1;
    if (zg_decode_frame_into(d, len, 0, zg_frame, zg_prev, 1, 0) < 0)
        return -1;
    zg_memcpy(out, zg_frame, (size_t)w * (size_t)h * 4);
    return 0;
}

int zgif_decode_frame(const uint8_t *d, uint32_t len, int idx,
                      uint32_t *out) {
    int32_t w, h;
    int i;
    if (idx < 0)
        return -1;
    if (zgif_probe(d, len, &w, &h) < 0)
        return -1;
    if (w * (int64_t)h > ZG_CANVAS_PX)
        return -1;
    if (idx == 0) {
        if (zg_decode_frame_into(d, len, 0, zg_frame, zg_prev, 1, 0) < 0)
            return -1;
        zg_memcpy(out, zg_frame, (size_t)w * (size_t)h * 4);
        return 0;
    }
    /* composite frames 0..idx in order; disposal of frame i is applied
     * right before frame i+1 renders (never after the target frame) */
    for (i = 0; i <= idx; ++i)
        if (zg_decode_frame_into(d, len, i, zg_frame, zg_prev, i == 0,
                                 i < idx) < 0)
            return -1;
    zg_memcpy(out, zg_frame, (size_t)w * (size_t)h * 4);
    return 0;
}
