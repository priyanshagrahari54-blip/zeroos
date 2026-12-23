/* zavc - H.264/AVC Baseline (+ High CAVLC parts) decoder, fixed capacity.
 * Spec refs: ITU-T H.264 04/2017 sections 7.x / 8.x / 9.2. */
#include <zeroos/desktop/zavc.h>

/* ---------------- bit reader ---------------- */
struct zbits {
    const uint8_t *buf;
    uint32_t nbits;   /* total bits */
    uint32_t pos;     /* bit position */
    int err;
};

static void bz_init(struct zbits *b, const uint8_t *buf, uint32_t len) {
    b->buf = buf;
    b->nbits = len * 8;
    b->pos = 0;
    b->err = 0;
}

static uint32_t bget(struct zbits *b, uint32_t n) {
    uint32_t v = 0, i;
    if (b->pos + n > b->nbits) {
        b->err = 1;
        b->pos = b->nbits;
        return 0;
    }
    for (i = 0; i < n; ++i) {
        v = (v << 1) | ((b->buf[b->pos >> 3] >> (7 - (b->pos & 7))) & 1);
        b->pos++;
    }
    return v;
}

static int bmore(struct zbits *b) {
    /* more_rbsp_data: at least one bit remains before trailing stop bit.
     * The RBSP trailing pattern is a single 1-bit followed by 0..7 zero
     * alignment bits, so the stop bit is the lowest set bit of the last
     * non-zero byte (ffmpeg: `pos < last_bit_pos`). */
    if (b->err || b->pos >= b->nbits)
        return 0;
    {
        uint32_t last = b->nbits / 8;
        uint32_t off = 0;
        uint8_t v;
        while (last > 0 && b->buf[last - 1] == 0)
            --last;
        if (last == 0)
            return 0;
        v = b->buf[last - 1];
        while (!(v & 1)) {
            v = (uint8_t)(v >> 1);
            ++off;
        }
        return b->pos < (last - 1) * 8 + 7 - off;
    }
}

static int32_t bue(struct zbits *b) {
    uint32_t z = 0;
    while (!b->err && b->pos < b->nbits && bget(b, 1) == 0) {
        ++z;
        if (z > 31) {
            b->err = 1;
            return 0;
        }
    }
    if (b->err)
        return 0;
    return (int32_t)(((1u << z) - 1) + (z ? bget(b, z) : 0));
}

static int32_t bse(struct zbits *b) {
    int32_t v = bue(b);
    return (v & 1) ? (v + 1) / 2 : -(v / 2);
}




/* ---------------- NAL / RBSP ---------------- */
static uint32_t nal_unescape(uint8_t *dst, const uint8_t *src, uint32_t len) {
    uint32_t i = 0, o = 0;
    uint32_t zeros = 0;
    while (i < len) {
        if (zeros >= 2 && src[i] == 3 && i + 1 < len && src[i + 1] <= 3) {
            zeros = 0;
            ++i;
            continue;
        }
        if (src[i] == 0)
            ++zeros;
        else
            zeros = 0;
        dst[o++] = src[i++];
    }
    return o;
}

/* ---------------- scaling lists (High) ---------------- */
static void parse_scaling_list(struct zbits *b, int8_t *sl, int size) {
    int last = 8, next = 8, i;
    int use_default = 0;
    for (i = 0; i < size; ++i) {
        if (next) {
            int32_t delta = bse(b);
            next = (last + delta + 256) % 256;
            use_default = i == 0 && next == 0;
        }
        sl[i] = (int8_t)(next ? next : last);
        last = sl[i];
    }
    (void)use_default;
}

/* ---------------- SPS / PPS ---------------- */
static int parse_sps(struct zavc_ctx *c, struct zbits *b) {
    uint32_t profile;
    uint32_t i;

    profile = bget(b, 8);
    (void)bget(b, 8); /* constraint flags */
    c->level_idc = (uint8_t)bget(b, 8);
    (void)bue(b); /* sps id - single-sps decoder */
    c->profile_idc = (uint8_t)profile;
    c->chroma_format_idc = 1;
    if (profile == 100 || profile == 110 || profile == 122 ||
        profile == 244 || profile == 44 || profile == 83 || profile == 86 ||
        profile == 118 || profile == 128 || profile == 138 ||
        profile == 139 || profile == 134 || profile == 135) {
        uint32_t cf = (uint32_t)bue(b);
        if (cf != 1)
            return -ZD_ESTATE; /* 4:2:0 only */
        c->chroma_format_idc = (uint8_t)cf;
        if (bget(b, 1)) /* separate_colour_plane */
            return -ZD_ESTATE;
        if (bue(b) != 0 || bue(b) != 0) /* bit depths 8 only */
            return -ZD_ESTATE;
        if (bget(b, 1)) /* qpprime bypass */
            return -ZD_ESTATE;
        if (bget(b, 1)) { /* seq scaling matrix */
            int n = 8;
            for (i = 0; i < (uint32_t)n; ++i) {
                if (bget(b, 1)) {
                    int8_t sl[64];
                    if (i < 6)
                        parse_scaling_list(b, sl, 16);
                    else
                        parse_scaling_list(b, sl, 64);
                }
            }
        }
    }
    c->log2_max_frame_num = (uint8_t)(bue(b) + 4);
    if (c->log2_max_frame_num > 16)
        return -ZD_EINVAL;
    c->poc_type = (uint8_t)bue(b);
    if (c->poc_type == 0) {
        c->log2_max_poc_lsb = (uint8_t)(bue(b) + 4);
        if (c->log2_max_poc_lsb > 16)
            return -ZD_EINVAL;
    } else if (c->poc_type == 1) {
        if (bget(b, 1)) /* delta always zero */
            c->log2_max_poc_lsb = 0;
        (void)bse(b); /* offset for non-ref */
        (void)bse(b); /* offset top to bottom */
        {
            int32_t n = bue(b);
            if (n < 0 || n > 255)
                return -ZD_EINVAL;
            for (i = 0; i < (uint32_t)n; ++i)
                (void)bse(b);
        }
    } else if (c->poc_type > 2) {
        return -ZD_ESTATE;
    }
    c->max_num_ref_frames = (uint8_t)bue(b);
    if (c->max_num_ref_frames > ZAVC_DPB - 1)
        c->max_num_ref_frames = ZAVC_DPB - 1;
    c->gaps_allowed = (uint8_t)bget(b, 1);
    c->width_mbs = (uint16_t)(bue(b) + 1);
    c->height_mbs = (uint16_t)(bue(b) + 1);
    c->frame_mbs_only = (uint8_t)bget(b, 1);
    if (!c->frame_mbs_only)
        c->mb_adaptive = (uint8_t)bget(b, 1);
    else
        c->mb_adaptive = 0;
    c->direct_8x8 = (uint8_t)bget(b, 1);
    c->crop = (uint8_t)bget(b, 1);
    c->crop_l = c->crop_r = c->crop_t = c->crop_b = 0;
    if (c->crop) {
        c->crop_l = (uint16_t)bue(b);
        c->crop_r = (uint16_t)bue(b);
        c->crop_t = (uint16_t)bue(b);
        c->crop_b = (uint16_t)bue(b);
    }
    if (b->err)
        return -ZD_EINVAL;
    if (!c->frame_mbs_only)
        return -ZD_ESTATE; /* interlaced not supported */
    if (c->width_mbs > ZAVC_MAX_W / 16 || c->height_mbs > ZAVC_MAX_H / 16)
        return -ZD_EOVERFLOW;
    {
        uint32_t w = c->width_mbs * 16;
        uint32_t h = c->height_mbs * 16;
        uint32_t cw = (c->chroma_format_idc == 1) ? 2 : 1;
        if ((c->crop_l + c->crop_r) * cw >= w ||
            (c->crop_t + c->crop_b) * cw >= h)
            return -ZD_EINVAL;
        c->width = (uint16_t)(w - (c->crop_l + c->crop_r) * cw);
        c->height = (uint16_t)(h - (c->crop_t + c->crop_b) * cw);
    }
    c->sps_valid = 1;
    return 0;
}

static int parse_pps(struct zavc_ctx *c, struct zbits *b) {
    (void)bue(b); /* pps id */
    (void)bue(b); /* sps id */
    c->entropy_coding_mode = (uint8_t)bget(b, 1);
    if (c->entropy_coding_mode)
        return -ZD_ESTATE; /* CABAC not in this decoder */
    c->bottom_field_poc = (uint8_t)bget(b, 1);
    if (bue(b) != 0)
        return -ZD_ESTATE; /* slice groups (FMO) unsupported */
    c->num_ref_idx_l0 = (uint8_t)(bue(b) + 1);
    c->num_ref_idx_l1 = (uint8_t)(bue(b) + 1);
    c->weighted_pred = (uint8_t)bget(b, 1);
    c->weighted_bipred = (uint8_t)bget(b, 2);
    c->pic_init_qp = (int8_t)(bse(b) + 26);
    (void)bse(b); /* qs */
    {
        int32_t off = bse(b);
        if (b->err || off < -12 || off > 12)
            return -ZD_EINVAL;
        c->chroma_qp_off[0] = (int8_t)off;
        c->chroma_qp_off[1] = (int8_t)off;
    }
    c->deblock_ctrl = (uint8_t)bget(b, 1);
    c->constrained_intra = (uint8_t)bget(b, 1);
    c->redundant_pic = (uint8_t)bget(b, 1);
    c->transform_8x8 = 0;
    if (bmore(b)) {
        c->transform_8x8 = (uint8_t)bget(b, 1);
        if (bget(b, 1)) { /* pic scaling matrix */
            int i;
            for (i = 0; i < 8; ++i) {
                if (bget(b, 1)) {
                    int8_t sl[64];
                    if (i < 6)
                        parse_scaling_list(b, sl, 16);
                    else
                        parse_scaling_list(b, sl, 64);
                }
            }
        }
        {
            int32_t off2 = bse(b); /* second chroma qp offset */
            if (b->err || off2 < -12 || off2 > 12)
                return -ZD_EINVAL;
            c->chroma_qp_off[1] = (int8_t)off2;
        }
    }
    if (b->err)
        return -ZD_EINVAL;
    c->pps_valid = 1;
    return 0;
}

/* ---------------- CAVLC (H.264 9.2) ----------------
 * Table data verified against FFmpeg libavcodec/h264_cavlc.c
 * (coeff_token / total_zeros / run_before / chroma DC variants). */

static const uint8_t ct_len[4][4 * 17] = {
{ 1, 0, 0, 0,
  6, 2, 0, 0, 8, 6, 3, 0, 9, 8, 7, 5, 10, 9, 8, 6,
  11, 10, 9, 7, 13, 11, 10, 8, 13, 13, 11, 9, 13, 13, 13, 10,
  14, 14, 13, 11, 14, 14, 14, 13, 15, 15, 14, 14, 15, 15, 15, 14,
  16, 15, 15, 15, 16, 16, 16, 15, 16, 16, 16, 16, 16, 16, 16, 16 },
{ 2, 0, 0, 0,
  6, 2, 0, 0, 6, 5, 3, 0, 7, 6, 6, 4, 8, 6, 6, 4,
  8, 7, 7, 5, 9, 8, 8, 6, 11, 9, 9, 6, 11, 11, 11, 7,
  12, 11, 11, 9, 12, 12, 12, 11, 12, 12, 12, 11, 13, 13, 13, 12,
  13, 13, 13, 13, 13, 14, 13, 13, 14, 14, 14, 13, 14, 14, 14, 14 },
{ 4, 0, 0, 0,
  6, 4, 0, 0, 6, 5, 4, 0, 6, 5, 5, 4, 7, 5, 5, 4,
  7, 5, 5, 4, 7, 6, 6, 4, 7, 6, 6, 4, 8, 7, 7, 5,
  8, 8, 7, 6, 9, 8, 8, 7, 9, 9, 8, 8, 9, 9, 9, 8,
  10, 9, 9, 9, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10 },
{ 6, 0, 0, 0,
  6, 6, 0, 0, 6, 6, 6, 0, 6, 6, 6, 6, 6, 6, 6, 6,
  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
  6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6 }
};

static const uint8_t ct_bits[4][4 * 17] = {
{ 1, 0, 0, 0,
  5, 1, 0, 0, 7, 4, 1, 0, 7, 6, 5, 3, 7, 6, 5, 3,
  7, 6, 5, 4, 15, 6, 5, 4, 11, 14, 5, 4, 8, 10, 13, 4,
  15, 14, 9, 4, 11, 10, 13, 12, 15, 14, 9, 12, 11, 10, 13, 8,
  15, 1, 9, 12, 11, 14, 13, 8, 7, 10, 9, 12, 4, 6, 5, 8 },
{ 3, 0, 0, 0,
  11, 2, 0, 0, 7, 7, 3, 0, 7, 10, 9, 5, 7, 6, 5, 4,
  4, 6, 5, 6, 7, 6, 5, 8, 15, 6, 5, 4, 11, 14, 13, 4,
  15, 10, 9, 4, 11, 14, 13, 12, 8, 10, 9, 8, 15, 14, 13, 12,
  11, 10, 9, 12, 7, 11, 6, 8, 9, 8, 10, 1, 7, 6, 5, 4 },
{ 15, 0, 0, 0,
  15, 14, 0, 0, 11, 15, 13, 0, 8, 12, 14, 12, 15, 10, 11, 11,
  11, 8, 9, 10, 9, 14, 13, 9, 8, 10, 9, 8, 15, 14, 13, 13,
  11, 14, 10, 12, 15, 10, 13, 12, 11, 14, 9, 12, 8, 10, 13, 8,
  13, 7, 9, 12, 9, 12, 11, 10, 5, 8, 7, 6, 1, 4, 3, 2 },
{ 3, 0, 0, 0,
  0, 1, 0, 0, 4, 5, 6, 0, 8, 9, 10, 11, 12, 13, 14, 15,
  16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
  32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47,
  48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63 }
};

static const uint8_t cdc_len[4 * 5] = {
    2, 0, 0, 0,
    6, 1, 0, 0,
    6, 6, 3, 0,
    6, 7, 7, 6,
    6, 8, 8, 7
};
static const uint8_t cdc_bits[4 * 5] = {
    1, 0, 0, 0,
    7, 1, 0, 0,
    4, 6, 1, 0,
    3, 3, 2, 5,
    2, 3, 2, 0
};

static const uint8_t tz_len[16][16] = {
    {1, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 9},
    {3, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 6, 6, 6, 6},
    {4, 3, 3, 3, 4, 4, 3, 3, 4, 5, 5, 6, 5, 6},
    {5, 3, 4, 4, 3, 3, 3, 4, 3, 4, 5, 5, 5},
    {4, 4, 4, 3, 3, 3, 3, 3, 4, 5, 4, 5},
    {6, 5, 3, 3, 3, 3, 3, 3, 4, 3, 6},
    {6, 5, 3, 3, 3, 2, 3, 4, 3, 6},
    {6, 4, 5, 3, 2, 2, 3, 3, 6},
    {6, 6, 4, 2, 2, 3, 2, 5},
    {5, 5, 3, 2, 2, 2, 4},
    {4, 4, 3, 3, 1, 3},
    {4, 4, 2, 1, 3},
    {3, 3, 1, 2},
    {2, 2, 1},
    {1, 1}
};
static const uint8_t tz_bits[16][16] = {
    {1, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 1},
    {7, 6, 5, 4, 3, 5, 4, 3, 2, 3, 2, 3, 2, 1, 0},
    {5, 7, 6, 5, 4, 3, 4, 3, 2, 3, 2, 1, 1, 0},
    {3, 7, 5, 4, 6, 5, 4, 3, 3, 2, 2, 1, 0},
    {5, 4, 3, 7, 6, 5, 4, 3, 2, 1, 1, 0},
    {1, 1, 7, 6, 5, 4, 3, 2, 1, 1, 0},
    {1, 1, 5, 4, 3, 3, 2, 1, 1, 0},
    {1, 1, 1, 3, 3, 2, 2, 1, 0},
    {1, 0, 1, 3, 2, 1, 1, 1},
    {1, 0, 1, 3, 2, 1, 1},
    {0, 1, 1, 2, 1, 3},
    {0, 1, 1, 1, 1},
    {0, 1, 1, 1},
    {0, 1, 1},
    {0, 1}
};
static const uint8_t cdctz_len[3][4] = {
    { 1, 2, 3, 3 },
    { 1, 2, 2, 0 },
    { 1, 1, 0, 0 }
};
static const uint8_t cdctz_bits[3][4] = {
    { 1, 1, 1, 0 },
    { 1, 1, 0, 0 },
    { 1, 0, 0, 0 }
};
static const uint8_t run_len[7][16] = {
    {1, 1},
    {1, 2, 2},
    {2, 2, 2, 2},
    {2, 2, 2, 3, 3},
    {2, 2, 3, 3, 3, 3},
    {2, 3, 3, 3, 3, 3, 3},
    {3, 3, 3, 3, 3, 3, 3, 4, 5, 6, 7, 8, 9, 10, 11}
};
static const uint8_t run_bits[7][16] = {
    {1, 0},
    {1, 1, 0},
    {3, 2, 1, 0},
    {3, 2, 1, 1, 0},
    {3, 2, 3, 2, 1, 0},
    {3, 0, 1, 3, 2, 5, 4},
    {7, 6, 5, 4, 3, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1}
};

/* match a (len, bits) VLC by bit-by-bit walk */
static int vlc_match(struct zbits *b, const uint8_t *lens, const uint8_t *bits,
                     int n, int *out) {
    uint32_t code = 0;
    int len = 0, i;
    while (len < 16) {
        code = (code << 1) | bget(b, 1);
        if (b->err)
            return -1;
        ++len;
        for (i = 0; i < n; ++i) {
            if (lens[i] == len && bits[i] == (int)code) {
                *out = i;
                return 0;
            }
        }
    }
    return -1;
}

static int32_t cavlc_level(struct zbits *b, int *suffix_len, int first) {
    int32_t prefix = 0, suf = 0, code, level;
    int suf_size;
    while (!b->err && bget(b, 1) == 0) {
        ++prefix;
        if (prefix > 31) {
            b->err = 1;
            return 0;
        }
    }
    if (b->err)
        return 0;
    if (*suffix_len == 0 && prefix == 14)
        suf_size = 4;
    else if (prefix >= 15)
        suf_size = prefix - 3;
    else
        suf_size = *suffix_len;
    if (suf_size > 24)
        suf_size = 24;
    suf = (int32_t)bget(b, (uint32_t)suf_size);
    code = (prefix < 15 ? prefix : 15) * (1 << *suffix_len) + suf;
    if (prefix >= 15 && *suffix_len == 0)
        code += 15;
    if (prefix >= 16)
        code += (1 << (prefix - 3)) - 4096;
    if (first)
        code += 2;
    /* code -> level: even code positive (0->+1, 1->-1, 2->+2, 3->-2) */
    level = (code & 1) ? -((code + 1) >> 1) : ((code + 2) >> 1);
    {
        int32_t a = level < 0 ? -level : level;
        if (*suffix_len == 0)
            *suffix_len = 1 + (a > 3);
        else if (a > (3 << (*suffix_len - 1)) && *suffix_len < 6)
            (*suffix_len)++;
    }
    return level;
}

/* zig-zag scan positions for 4x4 (frame scan, Table 8-13/8-16) */
static const uint8_t zz4[16] = {
    0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15
};

/* Decode one CAVLC block.
 * block: output coefficients in natural 4x4 order (or 8x8).
 * max_coeff: 16 (4x4), 15 (AC), 4 (chroma DC 2x2), 64 (8x8).
 * nC: context (>=0), or -1 for chroma DC.
 * scan: position table (zz4 / zz8). */
static int cavlc_block(struct zbits *b, int16_t *block, int nC, int max_coeff,
                       const uint8_t *scan) {
    int tc_idx, total_coeff, t1s, i, idx;
    int32_t level[64];
    int32_t run[64];
    int zeros_left, suffix_len;
    int zero_after_last;

    for (i = 0; i < max_coeff; ++i)
        block[i] = 0;

    if (nC < 0) {
        if (vlc_match(b, cdc_len, cdc_bits, 4 * 5, &tc_idx))
            return -1;
    } else {
        int tbl = nC >= 8 ? 3 : nC >= 4 ? 2 : nC >= 2 ? 1 : 0;
        if (vlc_match(b, ct_len[tbl], ct_bits[tbl], 4 * 17, &tc_idx))
            return -1;
    }
    total_coeff = tc_idx >> 2;
    t1s = tc_idx & 3;
    if (total_coeff > max_coeff)
        return -1;
    if (total_coeff == 0)
        return 0;

    for (i = 0; i < t1s; ++i)
        level[i] = bget(b, 1) ? -1 : 1;
    suffix_len = (total_coeff > 10 && t1s < 3) ? 1 : 0;
    for (i = t1s; i < total_coeff; ++i)
        level[i] = cavlc_level(b, &suffix_len, i == t1s && t1s < 3);
    if (b->err)
        return -1;

    zeros_left = 0;
    if (total_coeff < max_coeff) {
        if (nC == -1) {
            if (vlc_match(b, cdctz_len[total_coeff - 1], cdctz_bits[total_coeff - 1],
                          4, &idx))
                return -1;
        } else {
            int row = total_coeff - 1;
            if (vlc_match(b, tz_len[row], tz_bits[row], 16 - row, &idx))
                return -1;
        }
        zeros_left = idx;
    }
    zero_after_last = zeros_left;
    /* run_before: bitstream order r[0..tc-2], r[j] = zeros between
     * level[j] and level[j+1] when walking from high to low frequency. */
    for (i = 0; i < total_coeff - 1; ++i) {
        if (zeros_left > 0) {
            int row = zeros_left > 7 ? 6 : zeros_left - 1;
            int nent = row == 6 ? 15 : zeros_left + 1;
            if (vlc_match(b, run_len[row], run_bits[row], nent, &idx))
                return -1;
            run[i] = idx;
            zeros_left -= idx;
        } else {
            run[i] = 0;
        }
    }

    /* place coefficients in forward scan order: level[0] = highest frequency
     * (first decoded), level[tc-1] = lowest frequency (last decoded). */
    {
        int pos = (total_coeff - 1) + zero_after_last;
        if (pos >= max_coeff)
            return -1;
        block[scan[pos]] = (int16_t)level[0];
        for (i = 1; i < total_coeff; ++i) {
            pos = pos - (int)run[i - 1] - 1;
            if (pos < 0 || pos >= max_coeff)
                return -1;
            block[scan[pos]] = (int16_t)level[i];
        }
    }
    return total_coeff;
}

/* ---------------- dequant (JM dequant_coef / spec 8.5.12) ---------------- */
static const int8_t vtab[6][3] = {
    { 10, 16, 13 }, { 11, 18, 14 }, { 13, 20, 16 },
    { 14, 23, 18 }, { 16, 25, 20 }, { 18, 29, 23 }
};

static int vclass(int i, int j) {
    if (i & 1)
        return (j & 1) ? 1 : 2;
    return (j & 1) ? 2 : 0;
}

static void dequant4(int16_t *blk, int qp) {
    int i, j;
    int shift = qp / 6;
    int q = qp % 6;
    for (j = 0; j < 4; ++j)
        for (i = 0; i < 4; ++i)
            blk[j * 4 + i] =
                (int16_t)(blk[j * 4 + i] * (vtab[q][vclass(i, j)] << shift));
}

/* chroma QP (spec 8.5.6 / Table 8-15 plateau map) */
static int chroma_qpc(struct zavc_ctx *c, int qp, int comp) {
    static const uint8_t plateau[22] = {
        29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36,
        36, 37, 37, 37, 38, 38, 38, 39, 39, 39, 39
    };
    int qpi = qp + c->chroma_qp_off[comp];
    if (qpi < 0)
        qpi = 0;
    if (qpi > 51)
        qpi = 51;
    return qpi <= 29 ? qpi : plateau[qpi - 30];
}

/* luma DC 4x4: inverse Hadamard + dequant (ffmpeg h264_luma_dc_dequant_idct).
 * blk: 16 DC coeffs in; writes 16 scaled DCs (zz4 order unused: natural). */
static void luma_dc_dequant(int16_t *blk, int qp) {
    int temp[16], i;
    /* ffmpeg: qmul = dequant4_coeff[0][qp][0] = V*16<<(qp/6+2) = V<<(qp/6+6);
     * output = (z*qmul + 128) >> 8. */
    int qmul = vtab[qp % 6][0] << (qp / 6 + 6);
    for (i = 0; i < 4; ++i) {
        int z0 = blk[4 * i + 0] + blk[4 * i + 1];
        int z1 = blk[4 * i + 0] - blk[4 * i + 1];
        int z2 = blk[4 * i + 2] - blk[4 * i + 3];
        int z3 = blk[4 * i + 2] + blk[4 * i + 3];
        temp[4 * i + 0] = z0 + z3;
        temp[4 * i + 1] = z0 - z3;
        temp[4 * i + 2] = z1 - z2;
        temp[4 * i + 3] = z1 + z2;
    }
    for (i = 0; i < 4; ++i) {
        int z0 = temp[4 * 0 + i] + temp[4 * 2 + i];
        int z1 = temp[4 * 0 + i] - temp[4 * 2 + i];
        int z2 = temp[4 * 1 + i] - temp[4 * 3 + i];
        int z3 = temp[4 * 1 + i] + temp[4 * 3 + i];
        blk[4 * 0 + i] = (int16_t)(((z0 + z3) * qmul + 128) >> 8);
        blk[4 * 1 + i] = (int16_t)(((z1 + z2) * qmul + 128) >> 8);
        blk[4 * 2 + i] = (int16_t)(((z1 - z2) * qmul + 128) >> 8);
        blk[4 * 3 + i] = (int16_t)(((z0 - z3) * qmul + 128) >> 8);
    }
}

/* chroma DC 2x2: butterfly + dequant (ffmpeg h264_chroma_dc_dequant_idct).
 * layout: blk[0]=c00 blk[1]=c01 blk[2]=c10 blk[3]=c11 (row-major). */
static void chroma_dc_dequant(int16_t *blk, int qp) {
    /* ffmpeg: qmul = dequant4_coeff[4][qp][0] = V*16<<(qp/6+2) = V<<(qp/6+6);
     * output = (z*qmul) >> 7. */
    int qmul = vtab[qp % 6][0] << (qp / 6 + 6);
    int a = blk[0], b = blk[1], c = blk[2], d = blk[3];
    int e = a - b;
    a = a + b;
    b = c - d;
    c = c + d;
    blk[0] = (int16_t)(((a + c) * qmul) >> 7);
    blk[1] = (int16_t)(((a - c) * qmul) >> 7);
    blk[2] = (int16_t)(((e + b) * qmul) >> 7);
    blk[3] = (int16_t)(((e - b) * qmul) >> 7);
}

/* ---------------- IDCT (ffmpeg h264idct_template verbatim) ---------------- */
static uint8_t clip255(int v) {
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static void idct4_add(uint8_t *dst, int stride, int16_t *block) {
    int i;
    block[0] += 1 << 5;
    for (i = 0; i < 4; ++i) {
        int z0 = block[i + 4 * 0] + block[i + 4 * 2];
        int z1 = block[i + 4 * 0] - block[i + 4 * 2];
        int z2 = (block[i + 4 * 1] >> 1) - block[i + 4 * 3];
        int z3 = block[i + 4 * 1] + (block[i + 4 * 3] >> 1);
        block[i + 4 * 0] = (int16_t)(z0 + z3);
        block[i + 4 * 1] = (int16_t)(z1 + z2);
        block[i + 4 * 2] = (int16_t)(z1 - z2);
        block[i + 4 * 3] = (int16_t)(z0 - z3);
    }
    for (i = 0; i < 4; ++i) {
        int z0 = block[0 + 4 * i] + block[2 + 4 * i];
        int z1 = block[0 + 4 * i] - block[2 + 4 * i];
        int z2 = (block[1 + 4 * i] >> 1) - block[3 + 4 * i];
        int z3 = block[1 + 4 * i] + (block[3 + 4 * i] >> 1);
        dst[0 + i * stride] = clip255(dst[0 + i * stride] + ((z0 + z3) >> 6));
        dst[1 + i * stride] = clip255(dst[1 + i * stride] + ((z1 + z2) >> 6));
        dst[2 + i * stride] = clip255(dst[2 + i * stride] + ((z1 - z2) >> 6));
        dst[3 + i * stride] = clip255(dst[3 + i * stride] + ((z0 - z3) >> 6));
    }
}
/* Intra4x4 mode prediction (8.3.1.2, ffmpeg h264_mvpred.h pred_intra_mode +
 * fill_decode_caches mode-cache semantics): an I_NxN neighbour contributes
 * its real mode; any other existing macroblock (I16, I_PCM, inter) contributes
 * 2 (DC); an unavailable neighbour (off frame, other slice, or inter under
 * constrained_intra_pred) contributes -1. Prediction is min(left, top); a
 * negative min predicts 2 (DC). */
static int i4_nbr(struct zavc_ctx *c, int nx, int ny, int cmbx, int cmby) {
    int nmbx, nmby;
    if (nx < 0 || ny < 0)
        return -1;
    nmbx = nx / 4;
    nmby = ny / 4;
    if (nmbx != cmbx || nmby != cmby) {
        if (c->slice_map[nmbx][nmby] != (uint8_t)c->slice_cnt)
            return -1;
        if (c->mb_type_map[nmbx][nmby] == 255)
            return -1;
        if (c->constrained_intra && c->mb_type_map[nmbx][nmby] == 0)
            return -1;
    }
    if (c->i4_mode[nx][ny] != 255)
        return (int)c->i4_mode[nx][ny];
    return 2;
}
static int i4_pred_mode(struct zavc_ctx *c, int bx, int by) {
    int cmbx = bx / 4, cmby = by / 4;
    int l = i4_nbr(c, bx - 1, by, cmbx, cmby);
    int a = i4_nbr(c, bx, by - 1, cmbx, cmby);
    int m = l < a ? l : a;
    return m < 0 ? 2 : m;
}
/* ---------------- intra prediction (8.4.2, ffmpeg-verbatim) ---------------- */
struct ipred_ctx {
    uint8_t top[20];   /* top[0..15] = above; top[16..19] = topright (or copy) */
    uint8_t left[20];  /* left[0..15] */
    uint8_t topleft;
    uint8_t top_ok, left_ok;
};

#define IR(i, j) pred[(j) * 4 + (i)]

static void ipred4(uint8_t *dst, int stride, int mode,
                   const struct ipred_ctx *x) {
    const uint8_t *t = x->top;      /* t0..t3, t4..t7 = topright */
    const uint8_t *l = x->left;     /* l0..l3 */
    uint8_t lt = x->topleft;
    uint8_t pred[16];
    int i;

    switch (mode) {
    case 0: /* vertical */
        for (i = 0; i < 4; ++i) {
            IR(i, 0) = IR(i, 1) = IR(i, 2) = IR(i, 3) = t[i];
        }
        break;
    case 1: /* horizontal */
        for (i = 0; i < 4; ++i) {
            IR(0, i) = IR(1, i) = IR(2, i) = IR(3, i) = l[i];
        }
        break;
    case 2: /* DC (context-sensitive) */
        {
            int dc;
            if (x->top_ok && x->left_ok)
                dc = (t[0] + t[1] + t[2] + t[3] + l[0] + l[1] + l[2] + l[3] + 4) >> 3;
            else if (x->top_ok)
                dc = (t[0] + t[1] + t[2] + t[3] + 2) >> 2;
            else if (x->left_ok)
                dc = (l[0] + l[1] + l[2] + l[3] + 2) >> 2;
            else
                dc = 128;
            for (i = 0; i < 16; ++i)
                pred[i] = (uint8_t)dc;
        }
        break;
    case 3: /* diagonal down-left */
        IR(0, 0) = (uint8_t)((t[0] + t[2] + 2 * t[1] + 2) >> 2);
        IR(1, 0) = IR(0, 1) = (uint8_t)((t[1] + t[3] + 2 * t[2] + 2) >> 2);
        IR(2, 0) = IR(1, 1) = IR(0, 2) = (uint8_t)((t[2] + t[4] + 2 * t[3] + 2) >> 2);
        IR(3, 0) = IR(2, 1) = IR(1, 2) = IR(0, 3) =
            (uint8_t)((t[3] + t[5] + 2 * t[4] + 2) >> 2);
        IR(3, 1) = IR(2, 2) = IR(1, 3) = (uint8_t)((t[4] + t[6] + 2 * t[5] + 2) >> 2);
        IR(3, 2) = IR(2, 3) = (uint8_t)((t[5] + t[7] + 2 * t[6] + 2) >> 2);
        IR(3, 3) = (uint8_t)((t[6] + 3 * t[7] + 2) >> 2);
        break;
    case 4: /* diagonal down-right */
        IR(0, 3) = (uint8_t)((l[3] + 2 * l[2] + l[1] + 2) >> 2);
        IR(0, 2) = IR(1, 3) = (uint8_t)((l[2] + 2 * l[1] + l[0] + 2) >> 2);
        IR(0, 1) = IR(1, 2) = IR(2, 3) = (uint8_t)((l[1] + 2 * l[0] + lt + 2) >> 2);
        IR(0, 0) = IR(1, 1) = IR(2, 2) = IR(3, 3) = (uint8_t)((l[0] + 2 * lt + t[0] + 2) >> 2);
        IR(1, 0) = IR(2, 1) = IR(3, 2) = (uint8_t)((lt + 2 * t[0] + t[1] + 2) >> 2);
        IR(2, 0) = IR(3, 1) = (uint8_t)((t[0] + 2 * t[1] + t[2] + 2) >> 2);
        IR(3, 0) = (uint8_t)((t[1] + 2 * t[2] + t[3] + 2) >> 2);
        break;
    case 5: /* vertical-right */
        IR(0, 0) = IR(1, 2) = (uint8_t)((lt + t[0] + 1) >> 1);
        IR(1, 0) = IR(2, 2) = (uint8_t)((t[0] + t[1] + 1) >> 1);
        IR(2, 0) = IR(3, 2) = (uint8_t)((t[1] + t[2] + 1) >> 1);
        IR(3, 0) = (uint8_t)((t[2] + t[3] + 1) >> 1);
        IR(0, 1) = IR(1, 3) = (uint8_t)((l[0] + 2 * lt + t[0] + 2) >> 2);
        IR(1, 1) = IR(2, 3) = (uint8_t)((lt + 2 * t[0] + t[1] + 2) >> 2);
        IR(2, 1) = IR(3, 3) = (uint8_t)((t[0] + 2 * t[1] + t[2] + 2) >> 2);
        IR(3, 1) = (uint8_t)((t[1] + 2 * t[2] + t[3] + 2) >> 2);
        IR(0, 2) = (uint8_t)((lt + 2 * l[0] + l[1] + 2) >> 2);
        IR(0, 3) = (uint8_t)((l[0] + 2 * l[1] + l[2] + 2) >> 2);
        break;
    case 6: /* horizontal-down */
        IR(0, 0) = IR(2, 1) = (uint8_t)((lt + l[0] + 1) >> 1);
        IR(1, 0) = IR(3, 1) = (uint8_t)((l[0] + 2 * lt + t[0] + 2) >> 2);
        IR(2, 0) = (uint8_t)((lt + 2 * t[0] + t[1] + 2) >> 2);
        IR(3, 0) = (uint8_t)((t[0] + 2 * t[1] + t[2] + 2) >> 2);
        IR(0, 1) = IR(2, 2) = (uint8_t)((l[0] + l[1] + 1) >> 1);
        IR(1, 1) = IR(3, 2) = (uint8_t)((lt + 2 * l[0] + l[1] + 2) >> 2);
        IR(0, 2) = IR(2, 3) = (uint8_t)((l[1] + l[2] + 1) >> 1);
        IR(1, 2) = IR(3, 3) = (uint8_t)((l[0] + 2 * l[1] + l[2] + 2) >> 2);
        IR(0, 3) = (uint8_t)((l[2] + l[3] + 1) >> 1);
        IR(1, 3) = (uint8_t)((l[1] + 2 * l[2] + l[3] + 2) >> 2);
        break;
    case 7: /* vertical-left */
        IR(0, 0) = (uint8_t)((t[0] + t[1] + 1) >> 1);
        IR(1, 0) = IR(0, 2) = (uint8_t)((t[1] + t[2] + 1) >> 1);
        IR(2, 0) = IR(1, 2) = (uint8_t)((t[2] + t[3] + 1) >> 1);
        IR(3, 0) = IR(2, 2) = (uint8_t)((t[3] + t[4] + 1) >> 1);
        IR(3, 2) = (uint8_t)((t[4] + t[5] + 1) >> 1);
        IR(0, 1) = (uint8_t)((t[0] + 2 * t[1] + t[2] + 2) >> 2);
        IR(1, 1) = IR(0, 3) = (uint8_t)((t[1] + 2 * t[2] + t[3] + 2) >> 2);
        IR(2, 1) = IR(1, 3) = (uint8_t)((t[2] + 2 * t[3] + t[4] + 2) >> 2);
        IR(3, 1) = IR(2, 3) = (uint8_t)((t[3] + 2 * t[4] + t[5] + 2) >> 2);
        IR(3, 3) = (uint8_t)((t[4] + 2 * t[5] + t[6] + 2) >> 2);
        break;
    default: /* 8: horizontal-up */
        IR(0, 0) = (uint8_t)((l[0] + l[1] + 1) >> 1);
        IR(1, 0) = (uint8_t)((l[0] + 2 * l[1] + l[2] + 2) >> 2);
        IR(2, 0) = IR(0, 1) = (uint8_t)((l[1] + l[2] + 1) >> 1);
        IR(3, 0) = IR(1, 1) = (uint8_t)((l[1] + 2 * l[2] + l[3] + 2) >> 2);
        IR(2, 1) = IR(0, 2) = (uint8_t)((l[2] + l[3] + 1) >> 1);
        IR(3, 1) = IR(1, 2) = (uint8_t)((l[2] + 2 * l[3] + l[3] + 2) >> 2);
        IR(3, 2) = IR(1, 3) = IR(0, 3) = IR(2, 2) = IR(2, 3) = IR(3, 3) = l[3];
        break;
    }
    for (i = 0; i < 16; ++i)
        dst[(i >> 2) * stride + (i & 3)] = pred[i];
}
#undef IR

static void ipred16(uint8_t *dst, int stride, int mode,
                    const struct ipred_ctx *x) {
    int i, j;
    switch (mode) {
    case 0: /* vertical */
        for (j = 0; j < 16; ++j)
            for (i = 0; i < 16; ++i)
                dst[j * stride + i] = x->top[i];
        break;
    case 1: /* horizontal */
        for (j = 0; j < 16; ++j)
            for (i = 0; i < 16; ++i)
                dst[j * stride + i] = x->left[j];
        break;
    case 2: { /* DC */
        int dc = 0;
        if (x->top_ok && x->left_ok) {
            for (i = 0; i < 16; ++i)
                dc += x->top[i] + x->left[i];
            dc = (dc + 16) >> 5;
        } else if (x->top_ok) {
            for (i = 0; i < 16; ++i)
                dc += x->top[i];
            dc = (dc + 8) >> 4;
        } else if (x->left_ok) {
            for (i = 0; i < 16; ++i)
                dc += x->left[i];
            dc = (dc + 8) >> 4;
        } else {
            dc = 128;
        }
        for (j = 0; j < 16; ++j)
            for (i = 0; i < 16; ++i)
                dst[j * stride + i] = (uint8_t)dc;
        break;
    }
    default: { /* plane (ffmpeg pred16x16_plane_compat) */
        int h, v, a, b2, k;
        h = x->top[8] - x->top[6];
        v = x->left[8] - x->left[6];
        for (k = 2; k <= 8; ++k) {
            h += k * (x->top[7 + k] - (k == 8 ? x->topleft : x->top[7 - k]));
            v += k * (x->left[7 + k] - (k == 8 ? x->topleft : x->left[7 - k]));
        }
        h = (5 * h + 32) >> 6;
        v = (5 * v + 32) >> 6;
        a = 16 * (x->left[15] + x->top[15] + 1) - 7 * (v + h);
        for (j = 0; j < 16; ++j) {
            b2 = a;
            for (i = 0; i < 16; ++i) {
                dst[j * stride + i] = clip255(b2 >> 5);
                b2 += h;
            }
            a += v;
        }
        break;
    }
    }
}

static void ipred_chroma(uint8_t *dst, int stride, int mode,
                         const struct ipred_ctx *x) {
    int i, j;
    switch (mode) {
    case 1: /* horizontal */
        for (j = 0; j < 8; ++j)
            for (i = 0; i < 8; ++i)
                dst[j * stride + i] = x->left[j];
        break;
    case 2: /* vertical */
        for (j = 0; j < 8; ++j)
            for (i = 0; i < 8; ++i)
                dst[j * stride + i] = x->top[i];
        break;
    case 3: { /* plane */
        int h = x->top[4] - x->top[2];
        int v = x->left[4] - x->left[2];
        int a, b2, k;
        for (k = 2; k <= 4; ++k) {
            h += k * (x->top[3 + k] - (k == 4 ? x->topleft : x->top[3 - k]));
            v += k * (x->left[3 + k] - (k == 4 ? x->topleft : x->left[3 - k]));
        }
        h = (17 * h + 16) >> 5;
        v = (17 * v + 16) >> 5;
        a = 16 * (x->left[7] + x->top[7] + 1) - 3 * (v + h);
        for (j = 0; j < 8; ++j) {
            b2 = a;
            for (i = 0; i < 8; ++i) {
                dst[j * stride + i] = clip255(b2 >> 5);
                b2 += h;
            }
            a += v;
        }
        break;
    }
    default: { /* DC: ffmpeg pred8x8_dc / top_dc / left_dc / 128 (4 quadrant DCs) */
        if (x->top_ok && x->left_ok) {
            int s0 = 0, s1 = 0, s2 = 0;
            for (i = 0; i < 4; ++i) {
                s0 += x->top[i] + x->left[i];
                s1 += x->top[4 + i];
                s2 += x->left[4 + i];
            }
            int d0 = (s0 + 4) >> 3, d1 = (s1 + 2) >> 2, d2 = (s2 + 2) >> 2,
                d3 = (s1 + s2 + 4) >> 3;
            for (j = 0; j < 8; ++j)
                for (i = 0; i < 8; ++i)
                    dst[j * stride + i] = (uint8_t)(i < 4 ? (j < 4 ? d0 : d2)
                                                          : (j < 4 ? d1 : d3));
        } else if (x->top_ok) {
            int d0 = 0, d1 = 0;
            for (i = 0; i < 4; ++i) {
                d0 += x->top[i];
                d1 += x->top[4 + i];
            }
            d0 = (d0 + 2) >> 2;
            d1 = (d1 + 2) >> 2;
            for (j = 0; j < 8; ++j)
                for (i = 0; i < 8; ++i)
                    dst[j * stride + i] = (uint8_t)(i < 4 ? d0 : d1);
        } else if (x->left_ok) {
            int d0 = 0, d2 = 0;
            for (i = 0; i < 4; ++i) {
                d0 += x->left[i];
                d2 += x->left[4 + i];
            }
            d0 = (d0 + 2) >> 2;
            d2 = (d2 + 2) >> 2;
            for (j = 0; j < 8; ++j)
                for (i = 0; i < 8; ++i)
                    dst[j * stride + i] = (uint8_t)(j < 4 ? d0 : d2);
        } else {
            for (j = 0; j < 8; ++j)
                for (i = 0; i < 8; ++i)
                    dst[j * stride + i] = 128;
        }
        break;
    }
    }
}

/* ---------------- motion compensation (8.4.1) ---------------- */
/* ---------------- CBP + neighbor state ---------------- */

/* nC context: nnz of left/above 4x4 blocks, per spec 9.2.1 */
static int nnz_ctx(struct zavc_ctx *c, int bx, int by, int blk /* raster4x4 */) {
    int nA = -1, nB = -1, nC;
    int x4 = blk & 3, y4 = blk >> 2;
    int mbx = c->mb_x, mby = c->mb_y;
    if (x4 > 0)
        nA = c->nnz[mbx][mby][blk - 1];
    else if (mbx > 0 && c->slice_map[mbx - 1][mby] == (uint8_t)c->slice_cnt &&
             c->mb_type_map[mbx - 1][mby] != 255)
        nA = c->nnz[mbx - 1][mby][(y4 << 2) | 3];
    if (y4 > 0)
        nB = c->nnz[mbx][mby][blk - 4];
    else if (mby > 0 && c->slice_map[mbx][mby - 1] == (uint8_t)c->slice_cnt &&
             c->mb_type_map[mbx][mby - 1] != 255)
        nB = c->nnz[mbx][mby - 1][12 + x4];
    if (nA >= 0 && nB >= 0)
        nC = (nA + nB + 1) >> 1;
    else if (nA >= 0)
        nC = nA;
    else if (nB >= 0)
        nC = nB;
    else
        nC = 0;
    (void)bx;
    (void)by;
    return nC;
}

static int nnz_ctx_c(struct zavc_ctx *c, int comp, int blk /* 0..3 */) {
    /* chroma AC 4x4: neighbors among the same component's 4 blocks */
    int base = 16 + comp * 4;
    int nA = -1, nB = -1;
    int x4 = blk & 1, y4 = blk >> 1;
    if (x4 > 0)
        nA = c->nnz[c->mb_x][c->mb_y][base + blk - 1];
    else if (c->mb_x > 0 && c->slice_map[c->mb_x - 1][c->mb_y] == (uint8_t)c->slice_cnt &&
             c->mb_type_map[c->mb_x - 1][c->mb_y] != 255)
        nA = c->nnz[c->mb_x - 1][c->mb_y][base + (y4 << 1) + 1];
    if (y4 > 0)
        nB = c->nnz[c->mb_x][c->mb_y][base + blk - 2];
    else if (c->mb_y > 0 && c->slice_map[c->mb_x][c->mb_y - 1] == (uint8_t)c->slice_cnt &&
             c->mb_type_map[c->mb_x][c->mb_y - 1] != 255)
        nB = c->nnz[c->mb_x][c->mb_y - 1][base + 2 + x4];
    if (nA >= 0 && nB >= 0)
        return (nA + nB + 1) >> 1;
    return nA >= 0 ? nA : nB >= 0 ? nB : 0;
}

/* ---------------- intra prediction context ---------------- */
/* Neighbor MB availability (spec 6.4.1): decoded, same slice, and (when
 * constrained_intra_pred is set) itself intra. */
static int mb_navail(struct zavc_ctx *c, int mbx, int mby) {
    if (mbx < 0 || mby < 0 || mbx >= (int)c->width_mbs || mby >= (int)c->height_mbs)
        return 0;
    if (c->slice_map[mbx][mby] != (uint8_t)c->slice_cnt)
        return 0;
    if (c->mb_type_map[mbx][mby] == 255)
        return 0;
    if (c->constrained_intra && c->mb_type_map[mbx][mby] == 0)
        return 0;
    return 1;
}

static void build_ipred_ctx(struct zavc_ctx *c, struct ipred_ctx *x,
                            int px, int py, int pw, int ph, int comp) {
    /* comp: 0 = luma (16x16), 1/2 = chroma (8x8) */
    const uint8_t *frame;
    int stride, fs;
    int i;
    int mx = 0, my = 0; /* px/py are absolute in-plane coordinates */
    int top_edge_ok, left_edge_ok, diag_ok;
    zd_memset(x, 0, sizeof(*x));
    if (comp == 0) {
        frame = c->dpb[c->dpb_cur].y;
        stride = ZAVC_MAX_W;
        fs = (int)c->height_mbs * 16;
    } else {
        frame = comp == 1 ? c->dpb[c->dpb_cur].u : c->dpb[c->dpb_cur].v;
        stride = ZAVC_MAX_W / 2;
        fs = (int)c->height_mbs * 8;
        mx >>= 1;
        my >>= 1;
    }
    {
        int gx = mx + px, gy = my + py;
        int x4 = 0, y4 = 0;
        if (pw == 4) {
            x4 = (gx - (int)c->mb_x * 16) >> 2;
            y4 = (gy - (int)c->mb_y * 16) >> 2;
        }
        /* Top/left edge availability: within-MB neighbours are always
         * decoded first; MB-level edges require the neighbor MB (spec
         * 6.4.1 + ffmpeg fill_decode_caches). */
        top_edge_ok = (gy > 0) &&
                      ((pw == 4 && y4 > 0) || mb_navail(c, (int)c->mb_x, (int)c->mb_y - 1));
        left_edge_ok = (gx > 0) &&
                       ((pw == 4 && x4 > 0) || mb_navail(c, (int)c->mb_x - 1, (int)c->mb_y));
        if (pw == 4 && x4 == 0 && y4 == 0)
            diag_ok = mb_navail(c, (int)c->mb_x - 1, (int)c->mb_y - 1);
        else if (pw == 4 && y4 == 0)
            diag_ok = top_edge_ok;
        else if (pw == 4 && x4 == 0)
            diag_ok = left_edge_ok;
        else if (pw != 4)
            diag_ok = (gx > 0 && gy > 0) &&
                      mb_navail(c, (int)c->mb_x - 1, (int)c->mb_y - 1);
        else
            diag_ok = 1; /* within-MB corner: both blocks decoded */
        /* top row */
        if (top_edge_ok) {
            for (i = 0; i < pw; ++i) {
                int xx = gx + i;
                int lim = comp == 0 ? (int)c->width_mbs * 16 : (int)c->width_mbs * 8;
                x->top[i] = frame[(gy - 1) * stride + (xx < lim ? xx : lim - 1)];
            }
            /* topright p[pw..pw+3][gy-1] (used by I4 modes 3/7 only).
             * Unavailable -> repeat p[pw-1][-1] (spec 8.3.1.2).  The
             * source block must also precede the current block in the
             * 8x8-grouped z-scan order (ffmpeg 0xEEEA/0x26EA masks). */
            {
                int tr_unavail;
                if (pw == 4) {
                    if (x4 == 3) {
                        /* past MB right edge: row 0 -> upper-right MB;
                         * rows 1-3 -> right MB, not yet decoded */
                        tr_unavail = y4 != 0 ||
                            !mb_navail(c, (int)c->mb_x + 1, (int)c->mb_y - 1);
                    } else if (y4 == 0) {
                        tr_unavail = 0; /* top_edge_ok here */
                    } else {
                        static const uint8_t zrank[16] = {
                            0, 1, 4, 5, 2, 3, 6, 7,
                            8, 9, 12, 13, 10, 11, 14, 15
                        };
                        tr_unavail =
                            zrank[(y4 - 1) * 4 + (x4 + 1)] >= zrank[y4 * 4 + x4];
                    }
                } else {
                    int mb_right = (comp == 0 ? (int)(c->mb_x + 1) * 16
                                              : (int)(c->mb_x + 1) * 8);
                    tr_unavail = (gx + pw) >= mb_right;
                }
                for (i = 0; i < 4; ++i) {
                    if (tr_unavail) {
                        x->top[pw + i] = x->top[pw - 1];
                    } else {
                        int xx = gx + pw + i;
                        int lim = comp == 0 ? (int)c->width_mbs * 16 : (int)c->width_mbs * 8;
                        x->top[pw + i] = frame[(gy - 1) * stride + (xx < lim ? xx : lim - 1)];
                    }
                }
            }
            x->top_ok = 1;
        } else {
            for (i = 0; i < pw + 4; ++i)
                x->top[i] = 128;
        }
        if (left_edge_ok) {
            for (i = 0; i < ph; ++i) {
                int yy = gy + i;
                x->left[i] = frame[(yy < fs ? yy : fs - 1) * stride + gx - 1];
            }
            x->left_ok = 1;
        } else {
            for (i = 0; i < ph; ++i)
                x->left[i] = 128;
        }
        x->topleft = (top_edge_ok && left_edge_ok && diag_ok)
                         ? frame[(gy - 1) * stride + gx - 1]
                         : 128;
    }
}

/* ---------------- MV prediction (8.4.1.3) ---------------- */
static int median3(int a, int b, int cc) {
    int mn = a < b ? a : b;
    int mx = a > b ? a : b;
    if (cc < mn)
        return mn;
    if (cc > mx)
        return mx;
    return cc;
}

/* Predict MV + ref for 4x4/8x8 sub-partition at luma pixel (x,y) within MB. */
/* MV prediction (ffmpeg h264_mvpred.h pred_motion / fetch_diagonal_mv
 * verbatim).  Neighbor cell refs: 0 = inter, -1 = intra (LIST_NOT_USED),
 * -2 = unavailable (PART_NOT_AVAILABLE).  A cell inside the current MB is
 * available only if it precedes the partition in the 8x8-grouped z-scan
 * order ("partitions not yet reached in scan order are unavailable"). */
static const uint8_t zrank4[16] = {
    0, 1, 4, 5, 2, 3, 6, 7,
    8, 9, 12, 13, 10, 11, 14, 15
};

static int mv_cell(struct zavc_ctx *c, int cx, int cy, int rank_first,
                   int32_t m[2]) {
    int mbx, mby;
    m[0] = m[1] = 0;
    if (cx < 0 || cy < 0)
        return -2;
    mbx = cx >> 2;
    mby = cy >> 2;
    if (mbx >= (int)c->width_mbs || mby >= (int)c->height_mbs)
        return -2;
    if (mbx == (int)c->mb_x && mby == (int)c->mb_y) {
        int bi = (cy & 3) * 4 + (cx & 3);
        if (zrank4[bi] >= rank_first)
            return -2;
        m[0] = c->mv_x[cx][cy];
        m[1] = c->mv_y[cx][cy];
        return 0;
    }
    if (c->slice_map[mbx][mby] != (uint8_t)c->slice_cnt)
        return -2;
    if (c->mb_type_map[mbx][mby] != 0)
        return -1;
    m[0] = c->mv_x[cx][cy];
    m[1] = c->mv_y[cx][cy];
    return 0;
}

/* special: 0 generic, 1 = P_16x8 top (B first), 2 = P_16x8 bottom (A),
 * 3 = P_8x16 left (A), 4 = P_8x16 right (C = diagonal). */
static void mv_pred(struct zavc_ctx *c, int x4, int y4, int part_w,
                    int32_t *mx, int32_t *my, int special) {
    int rank_first = zrank4[(y4 & 3) * 4 + (x4 & 3)];
    int32_t ma[2], mvb[2], mvc[2];
    int ra, rb, rc;
    ra = mv_cell(c, x4 - 1, y4, rank_first, ma);
    rb = mv_cell(c, x4, y4 - 1, rank_first, mvb);
    rc = mv_cell(c, x4 + part_w, y4 - 1, rank_first, mvc);
    if (rc == -2)
        rc = mv_cell(c, x4 - 1, y4 - 1, rank_first, mvc); /* C -> D */
    if (special == 1 && rb == 0) {
        *mx = mvb[0]; *my = mvb[1];
        return;
    }
    if ((special == 2 || special == 3) && ra == 0) {
        *mx = ma[0]; *my = ma[1];
        return;
    }
    if (special == 4 && rc == 0) {
        *mx = mvc[0]; *my = mvc[1];
        return;
    }
    {
        int n = (ra == 0) + (rb == 0) + (rc == 0);
        if (n > 1) {
            *mx = median3(ma[0], mvb[0], mvc[0]);
            *my = median3(ma[1], mvb[1], mvc[1]);
        } else if (n == 1) {
            int32_t *s = ra == 0 ? ma : rb == 0 ? mvb : mvc;
            *mx = s[0];
            *my = s[1];
        } else if (rb == -2 && rc == -2 && ra != -2) {
            *mx = ma[0];
            *my = ma[1];
        } else {
            *mx = median3(ma[0], mvb[0], mvc[0]);
            *my = median3(ma[1], mvb[1], mvc[1]);
        }
    }
}


/* ---------------- deblocking filter (8.7, ffmpeg-template filters) ---- */
static const uint8_t alpha_tab[52] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    4, 4, 5, 6, 7, 8, 9, 10, 12, 13, 15, 17, 20, 22, 25, 28,
    32, 36, 40, 45, 50, 56, 63, 71, 80, 90, 101, 113, 127, 144,
    162, 182, 203, 226, 255, 255
};
static const uint8_t beta_tab[52] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 6, 6, 7, 7, 8, 8,
    9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15,
    16, 16, 17, 17, 18, 18
};
static const uint8_t tc0_tab[52][4] = {
    { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 },
    { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 },
    { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 },
    { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 },
    { 0, 0, 1, 1 }, { 0, 0, 1, 1 }, { 0, 0, 1, 1 }, { 0, 0, 1, 1 },
    { 0, 0, 1, 1 }, { 0, 0, 1, 1 }, { 0, 1, 1, 1 }, { 0, 1, 1, 1 },
    { 0, 1, 1, 1 }, { 0, 1, 1, 1 }, { 0, 1, 1, 2 }, { 0, 1, 1, 2 },
    { 0, 1, 2, 2 }, { 0, 1, 2, 2 }, { 0, 1, 2, 3 }, { 0, 1, 2, 3 },
    { 0, 1, 2, 3 }, { 0, 1, 2, 4 }, { 0, 1, 2, 4 }, { 0, 1, 3, 4 },
    { 0, 1, 3, 4 }, { 0, 2, 3, 5 }, { 0, 2, 3, 5 }, { 0, 2, 4, 6 },
    { 0, 2, 4, 6 }, { 0, 2, 4, 7 }, { 0, 2, 5, 8 }, { 0, 2, 5, 8 },
    { 0, 3, 6, 9 }, { 0, 3, 6, 9 }, { 0, 3, 7, 10 }, { 0, 3, 7, 10 },
    { 0, 4, 8, 11 }, { 0, 4, 8, 11 }, { 0, 4, 9, 12 }, { 0, 4, 9, 12 }
};

static int iabs(int v) { return v < 0 ? -v : v; }

static int clip3(int v, int lo, int hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

/* luma edge filter (inter, tc-limited) - h264_loop_filter_luma verbatim */
static void df_luma(uint8_t *p, int step, int stride, int alpha, int beta,
                    int tc) {
    int d;
    for (d = 0; d < 4; ++d) {
        int p0 = p[-step], p1 = p[-2 * step], p2 = p[-3 * step];
        int q0 = p[0], q1 = p[step], q2 = p[2 * step];
        if (iabs(p0 - q0) < alpha && iabs(p1 - p0) < beta &&
            iabs(q1 - q0) < beta) {
            int t = tc;
            if (iabs(p2 - p0) < beta) {
                p[-2 * step] = (uint8_t)clip3(
                    p1 + clip3(((p2 + ((p0 + q0 + 1) >> 1)) >> 1) - p1,
                               -tc, tc), 0, 255);
                t++;
            }
            if (iabs(q2 - q0) < beta) {
                p[step] = (uint8_t)clip3(
                    q1 + clip3(((q2 + ((p0 + q0 + 1) >> 1)) >> 1) - q1,
                               -tc, tc), 0, 255);
                t++;
            }
            {
                int delta = clip3((((q0 - p0) * 4) + (p1 - q1) + 4) >> 3,
                                  -t, t);
                p[-step] = (uint8_t)clip3(p0 + delta, 0, 255);
                p[0] = (uint8_t)clip3(q0 - delta, 0, 255);
            }
        }
        p += stride;
    }
}

/* luma intra edge filter verbatim */
static void df_luma_intra(uint8_t *p, int step, int stride, int alpha,
                          int beta) {
    int d;
    for (d = 0; d < 4; ++d) {
        int p2 = p[-3 * step], p1 = p[-2 * step], p0 = p[-step];
        int q0 = p[0], q1 = p[step], q2 = p[2 * step];
        if (iabs(p0 - q0) < alpha && iabs(p1 - p0) < beta &&
            iabs(q1 - q0) < beta) {
            if (iabs(p0 - q0) < ((alpha >> 2) + 2)) {
                if (iabs(p2 - p0) < beta) {
                    int p3 = p[-4 * step];
                    p[-step] = (uint8_t)((p2 + 2 * p1 + 2 * p0 + 2 * q0 +
                                          q1 + 4) >> 3);
                    p[-2 * step] = (uint8_t)((p2 + p1 + p0 + q0 + 2) >> 2);
                    p[-3 * step] = (uint8_t)((2 * p3 + 3 * p2 + p1 + p0 +
                                              q0 + 4) >> 3);
                } else {
                    p[-step] = (uint8_t)((2 * p1 + p0 + q1 + 2) >> 2);
                }
                if (iabs(q2 - q0) < beta) {
                    int q3 = p[3 * step];
                    p[0] = (uint8_t)((p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 +
                                      4) >> 3);
                    p[step] = (uint8_t)((p0 + q0 + q1 + q2 + 2) >> 2);
                    p[2 * step] = (uint8_t)((2 * q3 + 3 * q2 + q1 + q0 +
                                             p0 + 4) >> 3);
                } else {
                    p[0] = (uint8_t)((2 * q1 + q0 + p1 + 2) >> 2);
                }
            } else {
                p[-step] = (uint8_t)((2 * p1 + p0 + q1 + 2) >> 2);
                p[0] = (uint8_t)((2 * q1 + q0 + p1 + 2) >> 2);
            }
        }
        p += stride;
    }
}

static void df_chroma(uint8_t *p, int step, int stride, int alpha, int beta,
                      int tc) {
    int d;
    if (tc <= 0)
        return;
    for (d = 0; d < 2; ++d) {
        int p0 = p[-step], p1 = p[-2 * step];
        int q0 = p[0], q1 = p[step];
        if (iabs(p0 - q0) < alpha && iabs(p1 - p0) < beta &&
            iabs(q1 - q0) < beta) {
            int delta = clip3(((q0 - p0) * 4 + (p1 - q1) + 4) >> 3, -tc, tc);
            p[-step] = (uint8_t)clip3(p0 + delta, 0, 255);
            p[0] = (uint8_t)clip3(q0 - delta, 0, 255);
        }
        p += stride;
    }
}

static void df_chroma_intra(uint8_t *p, int step, int stride, int alpha,
                            int beta) {
    int d;
    for (d = 0; d < 2; ++d) {
        int p0 = p[-step], p1 = p[-2 * step];
        int q0 = p[0], q1 = p[step];
        if (iabs(p0 - q0) < alpha && iabs(p1 - p0) < beta &&
            iabs(q1 - q0) < beta) {
            p[-step] = (uint8_t)((2 * p1 + p0 + q1 + 2) >> 2);
            p[0] = (uint8_t)((2 * q1 + q0 + p1 + 2) >> 2);
        }
        p += stride;
    }
}

static void deblock_frame(struct zavc_ctx *c) {
    int mbw = c->width_mbs, mbh = c->height_mbs;
    int mbx, mby, k;
    uint8_t *y = c->dpb[c->dpb_cur].y;
    uint8_t *u = c->dpb[c->dpb_cur].u;
    uint8_t *v = c->dpb[c->dpb_cur].v;

    if (c->disable_deblock == 1)
        return;

    for (mby = 0; mby < mbh; ++mby) {
        for (mbx = 0; mbx < mbw; ++mbx) {
            int qp = c->qp_map[mbx][mby];
            int is_intra = c->mb_type_map[mbx][mby] >= 1;
            /* ---- vertical edges (filter columns), incl MB left edge ---- */
            for (k = 0; k < 4; ++k) { /* edges at x = 0, 4, 8, 12 */
                int ex = mbx * 16 + k * 4;
                int is_mb_edge = (k == 0);
                int py, bs;
                int qp_r = qp, qp_l = qp;
                int alpha, beta, tc, idxa;
                int intra;

                if (is_mb_edge && mbx == 0)
                    continue;
                if (is_mb_edge && c->disable_deblock == 2 &&
                    c->slice_map[mbx][mby] != c->slice_map[mbx - 1][mby])
                    continue;
                /* bs */
                intra = is_intra;
                if (is_mb_edge && mbx > 0)
                    intra = intra || c->mb_type_map[mbx - 1][mby] >= 1;
                bs = 0;
                if (is_mb_edge) {
                    bs = intra ? 4 : 2;
                    if (!intra) {
                        /* nonzero coeffs either side? */
                        int t;
                        for (t = 0; t < 4; ++t) {
                            if (c->nnz[mbx][mby][t * 4] ||
                                c->nnz[mbx - 1][mby][t * 4 + 3])
                                bs = 3;
                        }
                    }
                } else {
                    int t;
                    bs = 0;
                    for (t = 0; t < 4; ++t) {
                        int bl = t * 4 + (k - 1);
                        int br = t * 4 + k;
                        if (c->nnz[mbx][mby][bl] || c->nnz[mbx][mby][br])
                            bs = 1;
                    }
                    if (is_intra)
                        bs = 2;
                }
                if (bs == 0)
                    continue;
                /* qp of the two sides */
                if (is_mb_edge && mbx > 0) {
                    qp_l = c->qp_map[mbx - 1][mby];
                    qp_r = qp;
                } else {
                    qp_l = qp_r = qp;
                }
                idxa = clip3(((qp_l + qp_r + 1) >> 1) + c->alpha_c0 * 2, 0, 51);
                alpha = alpha_tab[idxa];
                beta = beta_tab[clip3(((qp_l + qp_r + 1) >> 1) + c->beta * 2,
                                      0, 51)];
                if (bs == 4) {
                    tc = 0;
                } else {
                    tc = tc0_tab[idxa][bs - 1] + 1 +
                         (is_mb_edge ? 0 : 1);
                }
                for (py = 0; py < 16; ++py) {
                    uint8_t *row = y + (mby * 16 + py) * ZAVC_MAX_W + ex;
                    if (bs == 4)
                        df_luma_intra(row, 1, ZAVC_MAX_W, alpha, beta);
                    else
                        df_luma(row, 1, ZAVC_MAX_W, alpha, beta, tc);
                }
                /* chroma: only MB edges */
                if (is_mb_edge) {
                    int cqp = clip3((qp_l + qp_r + 1) >> 1, 0, 51);
                    int cidx = clip3(cqp, 0, 51);
                    int calpha = alpha_tab[cidx];
                    int cbeta = beta_tab[cidx];
                    int ctc = bs == 4 ? 0 : tc0_tab[cidx][bs - 1] + 1;
                    for (py = 0; py < 8; ++py) {
                        uint8_t *ru = u + (mby * 8 + py) * (ZAVC_MAX_W / 2) +
                                      (ex >> 1);
                        uint8_t *rv = v + (mby * 8 + py) * (ZAVC_MAX_W / 2) +
                                      (ex >> 1);
                        if (bs == 4) {
                            df_chroma_intra(ru, 1, ZAVC_MAX_W / 2, calpha,
                                            cbeta);
                            df_chroma_intra(rv, 1, ZAVC_MAX_W / 2, calpha,
                                            cbeta);
                        } else {
                            df_chroma(ru, 1, ZAVC_MAX_W / 2, calpha, cbeta,
                                      ctc);
                            df_chroma(rv, 1, ZAVC_MAX_W / 2, calpha, cbeta,
                                      ctc);
                        }
                    }
                }
            }
            /* ---- horizontal edges (rows) incl MB top edge ---- */
            for (k = 0; k < 4; ++k) {
                int ey = mby * 16 + k * 4;
                int is_mb_edge = (k == 0);
                int bs, intra, t;
                int qp_u, qp_d, alpha, beta, tc, idxa;
                if (is_mb_edge && mby == 0)
                    continue;
                if (is_mb_edge && c->disable_deblock == 2 &&
                    c->slice_map[mbx][mby] != c->slice_map[mbx][mby - 1])
                    continue;
                intra = is_intra;
                if (is_mb_edge && mby > 0)
                    intra = intra || c->mb_type_map[mbx][mby - 1] >= 1;
                bs = 0;
                if (is_mb_edge) {
                    bs = intra ? 4 : 2;
                    if (!intra) {
                        for (t = 0; t < 4; ++t) {
                            if (c->nnz[mbx][mby][t] ||
                                c->nnz[mbx][mby - 1][12 + t])
                                bs = 3;
                        }
                    }
                } else {
                    bs = 0;
                    for (t = 0; t < 4; ++t) {
                        int bt = (k - 1) * 4 + t;
                        int bb = k * 4 + t;
                        if (c->nnz[mbx][mby][bt] || c->nnz[mbx][mby][bb])
                            bs = 1;
                    }
                    if (is_intra)
                        bs = 2;
                }
                if (bs == 0)
                    continue;
                qp_u = (is_mb_edge && mby > 0) ? c->qp_map[mbx][mby - 1] : qp;
                qp_d = qp;
                idxa = clip3(((qp_u + qp_d + 1) >> 1) + c->alpha_c0 * 2, 0, 51);
                alpha = alpha_tab[idxa];
                beta = beta_tab[clip3(((qp_u + qp_d + 1) >> 1) + c->beta * 2,
                                      0, 51)];
                tc = bs == 4 ? 0 : tc0_tab[idxa][bs - 1] + 1 +
                                   (is_mb_edge ? 0 : 1);
                for (t = 0; t < 16; ++t) {
                    uint8_t *row = y + ey * ZAVC_MAX_W + mbx * 16 + t;
                    if (bs == 4)
                        df_luma_intra(row, ZAVC_MAX_W, 1, alpha, beta);
                    else
                        df_luma(row, ZAVC_MAX_W, 1, alpha, beta, tc);
                }
                if (is_mb_edge) {
                    int cidx = clip3((qp_u + qp_d + 1) >> 1, 0, 51);
                    int calpha = alpha_tab[cidx];
                    int cbeta = beta_tab[cidx];
                    int ctc = bs == 4 ? 0 : tc0_tab[cidx][bs - 1] + 1;
                    for (t = 0; t < 8; ++t) {
                        uint8_t *ru = u + (ey >> 1) * (ZAVC_MAX_W / 2) +
                                      mbx * 8 + t;
                        uint8_t *rv = v + (ey >> 1) * (ZAVC_MAX_W / 2) +
                                      mbx * 8 + t;
                        if (bs == 4) {
                            df_chroma_intra(ru, ZAVC_MAX_W / 2, 1, calpha,
                                            cbeta);
                            df_chroma_intra(rv, ZAVC_MAX_W / 2, 1, calpha,
                                            cbeta);
                        } else {
                            df_chroma(ru, ZAVC_MAX_W / 2, 1, calpha, cbeta,
                                      ctc);
                            df_chroma(rv, ZAVC_MAX_W / 2, 1, calpha, cbeta,
                                      ctc);
                        }
                    }
                }
            }
        }
    }
}

/* ---------------- MB decode + slice driver ---------------------------- */
static int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static int clampi(int v, int lo, int hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

/* ff_h264_golomb_to_intra4x4_cbp / ff_h264_golomb_to_inter_cbp (h264data.c) */
static const uint8_t cbp_intra48[48] = {
    47, 31, 15, 0, 23, 27, 29, 30, 7, 11, 13, 14, 39, 43, 45, 46,
    16, 3, 5, 10, 12, 19, 21, 26, 28, 35, 37, 42, 44, 1, 2, 4,
    8, 17, 18, 20, 24, 6, 9, 22, 25, 32, 33, 34, 36, 40, 38, 41
};
static const uint8_t cbp_inter48[48] = {
    0, 16, 1, 2, 4, 8, 32, 3, 5, 10, 12, 15, 47, 7, 11, 13,
    14, 6, 9, 31, 35, 37, 42, 44, 33, 34, 36, 40, 39, 43, 45, 46,
    17, 18, 20, 24, 19, 21, 26, 28, 23, 27, 29, 30, 22, 25, 38, 41
};

/* me(v): mapped exp-golomb for coded_block_pattern */
static int me_cavlc(struct zavc_ctx *c, struct zbits *b, int intra,
                    int chroma_fmt) {
    int32_t cn = bue(b);
    (void)c;
    (void)chroma_fmt;
    if (b->err || cn < 0 || cn >= 48)
        return -ZD_EINVAL;
    return intra ? cbp_intra48[cn] : cbp_inter48[cn];
}

static int te_val(struct zbits *b, int range) {
    if (range <= 1)
        return 0;
    if (range == 2)
        return bget(b, 1);
    return (int)bue(b);
}

/* Generic luma qpel MC for w x h at (x0,y0); ref stride ZAVC_MAX_W.
 * 8.4.2.2.2 composition (ffmpeg h264qpel_template.c): taps {1,-5,20,20,-5,1};
 * b = half-h at (x,y), i = half-v at (x,y), j = center (2D).  Quarters =
 * pairwise (A+B+1)>>1: mc10=(G,b) mc20=b mc30=(G(x+1),b) mc01=(G,i)
 * mc11=(b,i) mc21=(b,j) mc31=(b,i(x+1)) mc02=i mc12=(i,j) mc22=j
 * mc32=(i(x+1),j) mc03=(G(y+1),i) mc13=(b(y+1),i) mc23=(b(y+1),j)
 * mc33=(b(y+1),i(x+1)).  Row-buffered: 6-tap runs per output row, not per
 * pixel. */
static void mc_luma_blk(struct zavc_ctx *c, uint8_t *dst, int dstride,
                        const uint8_t *ref, int x0, int y0, int w, int h,
                        int mx, int my) {
    int fw = c->width_mbs * 16, fh = c->height_mbs * 16;
    int fx = mx & 3, fy = my & 3, ix = (mx >> 2) + x0, iy = (my >> 2) + y0;
    int j, x;

    if (fx == 0 && fy == 0) { /* integer copy */
        for (j = 0; j < h; ++j) {
            int ccy = clampi(iy + j, 0, fh - 1);
            for (x = 0; x < w; ++x) {
                int ccx = clampi(ix + x, 0, fw - 1);
                dst[j * dstride + x] = ref[ccy * ZAVC_MAX_W + ccx];
            }
        }
        return;
    }
    for (j = 0; j < h; ++j) {
        /* ffmpeg h264qpel_template.c verbatim: h/v half-pel values are
         * CLIP((sum + 16) >> 5); the diagonal j is ONE rounding over
         * unrounded row sums: CLIP((vsum + 512) >> 10). */
        int16_t vv[6][16]; /* clipped half-h at row (j-2+k), col x */
        int16_t rr[6][16]; /* raw h sums (x32) for the diagonal */
        int16_t iv[17];    /* clipped half-v at col x (0..w incl.) */
        int k;
        for (k = -2; k <= 3; ++k) {
            int ccy = clampi(iy + j + k, 0, fh - 1);
            const uint8_t *row = ref + (int64_t)ccy * ZAVC_MAX_W;
            int m;
            for (m = 0; m < w; ++m) {
                int ccx = clampi(ix + m, 0, fw - 1);
                int a0 = row[clampi(ix + m - 2, 0, fw - 1)];
                int a1 = row[clampi(ix + m - 1, 0, fw - 1)];
                int a2 = row[ccx];
                int a3 = row[clampi(ix + m + 1, 0, fw - 1)];
                int a4 = row[clampi(ix + m + 2, 0, fw - 1)];
                int a5 = row[clampi(ix + m + 3, 0, fw - 1)];
                int hs = a0 + a5 - 5 * (a1 + a4) + 20 * (a2 + a3);
                rr[k + 2][m] = (int16_t)hs;
                vv[k + 2][m] = (int16_t)clamp255((hs + 16) >> 5);
            }
        }
        for (x = 0; x <= w; ++x) {
            int ccy0 = clampi(iy + j - 2, 0, fh - 1);
            int ccx = clampi(ix + x, 0, fw - 1);
            int g0 = ref[ccy0 * ZAVC_MAX_W + ccx];
            int g1 = ref[clampi(iy + j - 1, 0, fh - 1) * ZAVC_MAX_W + ccx];
            int g2 = ref[clampi(iy + j + 0, 0, fh - 1) * ZAVC_MAX_W + ccx];
            int g3 = ref[clampi(iy + j + 1, 0, fh - 1) * ZAVC_MAX_W + ccx];
            int g4 = ref[clampi(iy + j + 2, 0, fh - 1) * ZAVC_MAX_W + ccx];
            int g5 = ref[clampi(iy + j + 3, 0, fh - 1) * ZAVC_MAX_W + ccx];
            iv[x] = (int16_t)clamp255((g0 + g5 - 5 * (g1 + g4) +
                                       20 * (g2 + g3) + 16) >> 5);
        }
        for (x = 0; x < w; ++x) {
            int b = vv[2][x], by1 = vv[3][x], iv0 = iv[x], iv1 = iv[x + 1];
            int jv = clamp255((rr[0][x] + rr[5][x] -
                               5 * (rr[1][x] + rr[4][x]) +
                               20 * (rr[2][x] + rr[3][x]) + 512) >> 10);
            int gp = ref[clampi(iy + j, 0, fh - 1) * ZAVC_MAX_W +
                          clampi(ix + x, 0, fw - 1)];
            int gr = ref[clampi(iy + j, 0, fh - 1) * ZAVC_MAX_W +
                          clampi(ix + x + 1, 0, fw - 1)];
            int gd = ref[clampi(iy + j + 1, 0, fh - 1) * ZAVC_MAX_W +
                          clampi(ix + x, 0, fw - 1)];
            int px;
            if (fy == 0) {
                px = fx == 1 ? (gp + b + 1) >> 1
                             : fx == 2 ? b
                                       : fx == 3 ? (gr + b + 1) >> 1 : gp;
            } else if (fy == 1) {
                px = fx == 0 ? (gp + iv0 + 1) >> 1
                             : fx == 1 ? (b + iv0 + 1) >> 1
                             : fx == 2 ? (b + jv + 1) >> 1
                                       : (b + iv1 + 1) >> 1;
            } else if (fy == 2) {
                px = fx == 0 ? iv0
                             : fx == 1 ? (iv0 + jv + 1) >> 1
                             : fx == 2 ? jv
                                       : (iv1 + jv + 1) >> 1;
            } else {
                px = fx == 0 ? (gd + iv0 + 1) >> 1
                             : fx == 1 ? (by1 + iv0 + 1) >> 1
                             : fx == 2 ? (by1 + jv + 1) >> 1
                                       : (by1 + iv1 + 1) >> 1;
            }
            dst[j * dstride + x] = (uint8_t)clamp255(px);
        }
    }
}

static void mc_chroma_blk(struct zavc_ctx *c, uint8_t *du, uint8_t *dv,
                          const uint8_t *ru, const uint8_t *rv, int x0, int y0,
                          int w, int h, int mx, int my) {
    int cw = c->width_mbs * 8, ch = c->height_mbs * 8;
    int x, y, yy;
    (void)yy;
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            int sx = x0 + x, sy = y0 + y;
            int x8 = (mx >> 3) + sx, y8 = (my >> 3) + sy;
            int fx = ((mx & 1) << 2) | ((mx + 8) & 0 ? 0 : 0), fy = 0;
            (void)fx;
            (void)fy;
            {
                int fxv = mx & 7, fyv = my & 7;
                int ix = x8, iy = y8;
                int x1 = clampi(ix, 0, cw - 1), y1 = clampi(iy, 0, ch - 1);
                int x2 = clampi(ix + 1, 0, cw - 1), y2 = clampi(iy + 1, 0, ch - 1);
                int a = ru[y1 * (ZAVC_MAX_W / 2) + x1];
                int b = ru[y1 * (ZAVC_MAX_W / 2) + x2];
                int cc = ru[y2 * (ZAVC_MAX_W / 2) + x1];
                int d = ru[y2 * (ZAVC_MAX_W / 2) + x2];
                int r = ((8 - fxv) * (8 - fyv) * a + fxv * (8 - fyv) * b +
                         (8 - fxv) * fyv * cc + fxv * fyv * d + 32) >> 6;
                du[y * (ZAVC_MAX_W / 2) + x] = (uint8_t)clamp255(r);
                a = rv[y1 * (ZAVC_MAX_W / 2) + x1];
                b = rv[y1 * (ZAVC_MAX_W / 2) + x2];
                cc = rv[y2 * (ZAVC_MAX_W / 2) + x1];
                d = rv[y2 * (ZAVC_MAX_W / 2) + x2];
                r = ((8 - fxv) * (8 - fyv) * a + fxv * (8 - fyv) * b +
                     (8 - fxv) * fyv * cc + fxv * fyv * d + 32) >> 6;
                dv[y * (ZAVC_MAX_W / 2) + x] = (uint8_t)clamp255(r);
            }
        }
    }
}

/* decode one luma 4x4/DC residual block into blk[16] (raster) */
static int dec_blk(struct zavc_ctx *c, struct zbits *b, int16_t *blk,
                   const uint8_t *scan, int maxc, int nc) {
    int tc;
    (void)c;
    tc = cavlc_block(b, blk, nc, maxc, scan);
    if (tc < 0)
        return -ZD_EINVAL;
    return tc;
}

/* residual for one MB: cbp bit i (0..3) luma 8x8, bit 4/5 chroma U/V */
static int mb_residual(struct zavc_ctx *c, struct zbits *b, int mbx, int mby,
                       int qp, int cbp, int intra16, int16_t dc[16],
                       const int32_t *i4modes) {
    int16_t blk[64];
    uint8_t *y = c->dpb[c->dpb_cur].y + mby * 16 * ZAVC_MAX_W + mbx * 16;
    uint8_t *u = c->dpb[c->dpb_cur].u + mby * 8 * (ZAVC_MAX_W / 2) + mbx * 8;
    uint8_t *v = c->dpb[c->dpb_cur].v + mby * 8 * (ZAVC_MAX_W / 2) + mbx * 8;
    int i, j, tc;

    {
        /* decode order = 8x8-grouped scan (spec 7.3.5): raster index per step */
        static const uint8_t ord[16] = { 0, 1, 4, 5, 2, 3, 6, 7,
                                         8, 9, 12, 13, 10, 11, 14, 15 };
        static const uint8_t zscan[16] = { 0, 1, 4, 8, 5, 2, 3, 6,
                                           9, 12, 13, 10, 7, 11, 14, 15 };
        int k;
        for (k = 0; k < 16; ++k) {
            int bi = ord[k]; /* raster idx: x4 = bi&3, y4 = bi>>2 */
            int x4 = bi & 3, y4 = bi >> 2;
            int px = x4 * 4, py = y4 * 4;
            int nc = nnz_ctx(c, mbx * 4 + x4, mby * 4 + y4, bi);
            int nonzero;
            int cbpbit = (cbp >> (x4 / 2 + (y4 / 2) * 2)) & 1;
            /* Intra4x4: predict from already-reconstructed neighbours
             * BEFORE adding this block's residual (8.4.2 dependency). */
            if (i4modes) {
                struct ipred_ctx x;
                build_ipred_ctx(c, &x, mbx * 16 + px, mby * 16 + py, 4, 4, 0);
                ipred4(y + py * ZAVC_MAX_W + px, ZAVC_MAX_W, (int)i4modes[bi],
                       &x);
            }
            zd_memset(blk, 0, sizeof(blk));
            if (cbpbit) {
                if (intra16)
                    tc = dec_blk(c, b, blk, zscan + 1, 15, nc);
                else
                    tc = dec_blk(c, b, blk, zz4, 16, nc);
                if (tc < 0)
                    return tc;
                c->nnz[mbx][mby][bi] = (uint8_t)tc;
                dequant4(blk, qp);
            } else {
                tc = 0;
                c->nnz[mbx][mby][bi] = 0;
            }
            if (intra16)
                blk[0] = dc ? dc[bi] : 0;
            nonzero = tc > 0 || blk[0] != 0;
            if (nonzero) /* ffmpeg skips idct on zero blocks (rounding!) */
                idct4_add(y + py * ZAVC_MAX_W + px, ZAVC_MAX_W, blk);
        }
    }
    /* chroma DC + AC */
    {
        int cop = cbp >> 4; /* 0 none, 1 DC, 2 DC+AC */
        if (cop) {
            int16_t dcb[2][4];
            static const uint8_t zscan[16] = {
                0, 1, 4, 8, 5, 2, 3, 6,
                9, 12, 13, 10, 7, 11, 14, 15
            };
            /* spec residual order: U-DC, V-DC, then U-AC[0..3], V-AC[0..3] */
            {
                /* chroma DC 2x2 scan: (0,0),(1,0),(0,1),(1,1) */
                static const uint8_t dcscan[4] = { 0, 2, 1, 3 };
                for (i = 0; i < 2; ++i) {
                    zd_memset(dcb[i], 0, sizeof(dcb[i]));
                    tc = dec_blk(c, b, dcb[i], dcscan, 4, -1);
                    if (tc < 0)
                        return tc;
                    chroma_dc_dequant(dcb[i], chroma_qpc(c, qp, i));
                }
            }
            for (i = 0; i < 2; ++i) {
                for (j = 0; j < 4; ++j) {
                    int px = (j % 2) * 4, py = (j / 2) * 4;
                    zd_memset(blk + 1, 0, 15 * 2);
                    if (cop == 2) {
                        int blkid = i * 4 + j;
                        int nc = nnz_ctx_c(c, i, j);
                        tc = dec_blk(c, b, blk, zscan + 1, 15, nc);
                        if (tc < 0)
                            return tc;
                        c->nnz[mbx][mby][16 + blkid] = (uint8_t)tc;
                        dequant4(blk, chroma_qpc(c, qp, i));
                    }
                    blk[0] = dcb[i][j];
                    if (i == 0)
                        idct4_add(u + py * (ZAVC_MAX_W / 2) + px,
                                  ZAVC_MAX_W / 2, blk);
                    else
                        idct4_add(v + py * (ZAVC_MAX_W / 2) + px,
                                  ZAVC_MAX_W / 2, blk);
                }
            }
        }
    }
    return 0;
}

static void set_mv(struct zavc_ctx *c, int mbx, int mby, int x0, int y0, int w,
                   int h, int mx, int my) {
    int x, y;
    for (y = 0; y < h; y += 4)
        for (x = 0; x < w; x += 4) {
            int bx = mbx * 4 + (x0 + x) / 4, by = mby * 4 + (y0 + y) / 4;
            c->mv_x[bx][by] = (int16_t)mx;
            c->mv_y[bx][by] = (int16_t)my;
        }
}

static void set_mv_intra(struct zavc_ctx *c, int mbx, int mby) {
    /* intra MBs: mv field (0,0), ref "not available" for MV prediction */
    set_mv(c, mbx, mby, 0, 0, 16, 16, 0, 0);
    c->ref_idx[mbx][mby] = 255;
}

static void mb_mc(struct zavc_ctx *c, int mbx, int mby, int x0, int y0, int w,
                  int h, int ref, int mx, int my) {
    uint8_t *y = c->dpb[c->dpb_cur].y + mby * 16 * ZAVC_MAX_W + mbx * 16;
    uint8_t *u = c->dpb[c->dpb_cur].u + mby * 8 * (ZAVC_MAX_W / 2) + mbx * 8;
    uint8_t *v = c->dpb[c->dpb_cur].v + mby * 8 * (ZAVC_MAX_W / 2) + mbx * 8;
    int r = (ref >= 0 && ref < ZAVC_DPB) ? c->ref_list[ref] : 0;
    if (r < 0 || r >= ZAVC_DPB || !c->dpb_used[r])
        r = c->ref_list[0];
    mc_luma_blk(c, y + y0 * ZAVC_MAX_W + x0, ZAVC_MAX_W, c->dpb[r].y,
                mbx * 16 + x0, mby * 16 + y0, w, h, mx, my);
    mc_chroma_blk(c, u + (y0 / 2) * (ZAVC_MAX_W / 2) + x0 / 2,
                  v + (y0 / 2) * (ZAVC_MAX_W / 2) + x0 / 2,
                  c->dpb[r].u, c->dpb[r].v, mbx * 8 + x0 / 2, mby * 8 + y0 / 2,
                  w / 2, h / 2, mx, my);
}

/* decode one macroblock; slice_is_i: 2=I-slice 0=P-slice */
static int decode_mb(struct zavc_ctx *c, struct zbits *b, int mbx, int mby,
                     int slice_is_i, int *skip_run) {
    int mb_type, cbp = 0, qp = c->qp_y, i, icm = 0;
    uint8_t *y = c->dpb[c->dpb_cur].y + mby * 16 * ZAVC_MAX_W + mbx * 16;
    uint8_t *u = c->dpb[c->dpb_cur].u + mby * 8 * (ZAVC_MAX_W / 2) + mbx * 8;
    uint8_t *v = c->dpb[c->dpb_cur].v + mby * 8 * (ZAVC_MAX_W / 2) + mbx * 8;
    zd_memset(c->nnz[mbx][mby], 0, 24); /* not-coded blocks read as tc=0 */
    c->slice_map[mbx][mby] = (uint8_t)c->slice_cnt;
    for (i = 0; i < 16; ++i) /* invalidate i4 modes unless this MB is I_NxN */
        c->i4_mode[mbx * 4 + (i % 4)][mby * 4 + i / 4] = 255;
    int16_t dc[16];

    c->mb_x = (uint32_t)mbx;
    c->mb_y = (uint32_t)mby;
    zd_memset(c->nnz[mbx][mby], 0, 24);
    c->mb_type_map[mbx][mby] = 0;

    if (!slice_is_i) {
        /* ffmpeg decode_mb_cavlc state machine verbatim: the run ue(v) is
         * read only when the counter == -1 (slice start or right after a
         * DECODED mb), and the test is a post-decrement.  Reading the run
         * whenever the counter hits 0 (as before) consumes one extra ue
         * after every run expires and desyncs the mb_type field. */
        if (*skip_run == -1) {
            int r = (int)bue(b);
            if (r < 0)
                return -ZD_EINVAL;
            *skip_run = r;
        }
        if ((*skip_run)-- != 0) {
            /* ffmpeg pred_pskip_motion verbatim */
            int32_t mx = 0, my = 0;
            int32_t ma[2], mvb[2], mvc[2];
            int ra, rb, rc;
            ra = mv_cell(c, mbx * 4 - 1, mby * 4, 0, ma);
            rb = mv_cell(c, mbx * 4, mby * 4 - 1, 0, mvb);
            if (ra == -2 || rb == -2 ||
                (ra == 0 && !ma[0] && !ma[1]) ||
                (rb == 0 && !mvb[0] && !mvb[1])) {
                mx = my = 0;
            } else {
                int n;
                rc = mv_cell(c, mbx * 4 + 4, mby * 4 - 1, 0, mvc);
                if (rc == -2)
                    rc = mv_cell(c, mbx * 4 - 1, mby * 4 - 1, 0, mvc);
                n = (ra == 0) + (rb == 0) + (rc == 0);
                if (n == 1) {
                    int32_t *s = ra == 0 ? ma : rb == 0 ? mvb : mvc;
                    mx = s[0];
                    my = s[1];
                } else {
                    mx = median3(ma[0], mvb[0], mvc[0]);
                    my = median3(ma[1], mvb[1], mvc[1]);
                }
            }
            mb_mc(c, mbx, mby, 0, 0, 16, 16, 0, (int)mx, (int)my);
            set_mv(c, mbx, mby, 0, 0, 16, 16, (int)mx, (int)my);
            c->ref_idx[mbx][mby] = 0;
            c->qp_map[mbx][mby] = (uint8_t)qp;
            return 0;
        }
    }

    {
        int mt = (int)bue(b);
        if (mt < 0)
            return -ZD_EINVAL;
        mb_type = mt;
    }

    if (slice_is_i) {
        /* I slice: 0 I_NxN, 1..24 I_16x16, 25 I_PCM */
        if (mb_type == 25) {
            int pos = b->pos;
            int pad = (8 - (pos & 7)) & 7;
            b->pos += pad;
            for (i = 0; i < 256 && b->pos + 8 <= b->nbits; ++i)
                y[i / 16 * ZAVC_MAX_W + i % 16] = (uint8_t)bget(b, 8);
            for (i = 0; i < 64 && b->pos + 8 <= b->nbits; ++i)
                u[i / 8 * (ZAVC_MAX_W / 2) + i % 8] = (uint8_t)bget(b, 8);
            for (i = 0; i < 64 && b->pos + 8 <= b->nbits; ++i)
                v[i / 8 * (ZAVC_MAX_W / 2) + i % 8] = (uint8_t)bget(b, 8);
            c->mb_type_map[mbx][mby] = 1;
            set_mv_intra(c, mbx, mby);
            c->qp_map[mbx][mby] = (uint8_t)qp;
            return 0;
        }
        if (mb_type == 0) {
            /* I_NxN: residual 4x4 */
            int32_t modes[16];
            for (i = 0; i < 16; ++i) {
                /* bitstream order = 8x8-grouped scan (same as residual) */
                static const uint8_t ord[16] = {
                    0, 1, 4, 5, 2, 3, 6, 7, 8, 9, 12, 13, 10, 11, 14, 15
                };
                int blk = ord[i];
                int bx = mbx * 4 + (blk & 3), by = mby * 4 + (blk >> 2);
                int pred = i4_pred_mode(c, bx, by);
                int prev = bget(b, 1);
                if (prev) {
                    modes[blk] = pred;
                } else {
                    int rem = bget(b, 3);
                    modes[blk] = rem < pred ? rem : rem + 1;
                }
                c->i4_mode[bx][by] = (uint8_t)modes[blk];
            }
            {
                int icm2 = (int)bue(b);
                if (icm2 < 0)
                    return -ZD_EINVAL;
                icm = icm2;
            }
            {
                int cbpv = me_cavlc(c, b, 1, 0);
                if (cbpv < 0)
                    return -ZD_EINVAL;
                cbp = cbpv;
            }
            if (cbp > 0) {
                int d = (int)bse(b);
                if (b->err)
                    return -ZD_EINVAL;
                qp = qp + d; while (qp < 0) qp += 52; while (qp > 51) qp -= 52;
                if (qp < 0)
                    qp += 52;
            }
            /* predict + residual (interleaved inside mb_residual) */
            c->mb_type_map[mbx][mby] = 1;
            set_mv_intra(c, mbx, mby);
            {
                struct ipred_ctx xu, xv;
                build_ipred_ctx(c, &xu, mbx * 8, mby * 8, 8, 8, 1);
                build_ipred_ctx(c, &xv, mbx * 8, mby * 8, 8, 8, 2);
                ipred_chroma(u, ZAVC_MAX_W / 2, icm, &xu);
                ipred_chroma(v, ZAVC_MAX_W / 2, icm, &xv);
            }
            {
                int r = mb_residual(c, b, mbx, mby, qp, cbp, 0, NULL, modes);
                if (r < 0)
                    return r;
            }
            c->qp_y = (uint8_t)qp;
            c->qp_map[mbx][mby] = (uint8_t)qp;
            return 0;
        }
        /* I_16x16 */
        {
            int t = mb_type - 1;
            int pred = t & 3;
            int cbpc = (t >> 2) % 3; /* 0 none 1 DC 2 DC+AC */
            int cbpl = t >= 12 ? 15 : 0;
            int icm;
            cbp = cbpl | (cbpc << 4);
            icm = (int)bue(b);
            if (icm < 0)
                return -ZD_EINVAL;
            (void)icm;
            {
                /* I16 always codes mb_qp_delta (spec 7.3.5) */
                int d = (int)bse(b);
                if (b->err)
                    return -ZD_EINVAL;
                qp = qp + d; while (qp < 0) qp += 52; while (qp > 51) qp -= 52;
            }
            {
                struct ipred_ctx x;
                build_ipred_ctx(c, &x, mbx * 16, mby * 16, 16, 16, 0);
                ipred16(y, ZAVC_MAX_W, pred, &x);
            }
            /* luma DC block */
            zd_memset(dc, 0, sizeof(dc));
            {
                int nc = nnz_ctx(c, mbx * 4, mby * 4, 0);
                int tc = dec_blk(c, b, dc, zz4, 16, nc);
                if (tc < 0)
                    return tc;
                luma_dc_dequant(dc, qp);
            }
            c->mb_type_map[mbx][mby] = 2;
            set_mv_intra(c, mbx, mby);
            {
                struct ipred_ctx xu, xv;
                build_ipred_ctx(c, &xu, mbx * 8, mby * 8, 8, 8, 1);
                build_ipred_ctx(c, &xv, mbx * 8, mby * 8, 8, 8, 2);
                ipred_chroma(u, ZAVC_MAX_W / 2, icm, &xu);
                ipred_chroma(v, ZAVC_MAX_W / 2, icm, &xv);
            }
            {
                int r = mb_residual(c, b, mbx, mby, qp, cbp, 1, dc, NULL);
                if (r < 0)
                    return r;
            }
            c->qp_y = (uint8_t)qp;
            c->qp_map[mbx][mby] = (uint8_t)qp;
            return 0;
        }
    }

    /* P slice mb_type */
    if (mb_type == 0) {
        /* P_L0_16x16 */
        int32_t mx, my, ref;
        int32_t mvd0, mvd1;
        mv_pred(c, mbx * 4, mby * 4, 4, &mx, &my, 0);
        if (c->num_ref_idx_l0 > 1) {
            int rv = te_val(b, c->num_ref_idx_l0);
            ref = rv;
        } else
            ref = 0;
        mvd0 = bse(b);
        mvd1 = bse(b);
        if (b->err)
            return -ZD_EINVAL;
        mx += mvd0;
        my += mvd1;
        mb_mc(c, mbx, mby, 0, 0, 16, 16, (int)ref, (int)mx, (int)my);
        set_mv(c, mbx, mby, 0, 0, 16, 16, (int)mx, (int)my);
        c->ref_idx[mbx][mby] = (uint8_t)ref;
    } else if (mb_type == 1 || mb_type == 2) {
        int part = mb_type == 1 ? 2 : 1; /* 16x8 or 8x16 */
        int p;
        for (p = 0; p < 2; ++p) {
            int32_t mx, my, ref;
            int x4 = mbx * 4 + (part == 1 ? p * 2 : 0);
            int y4 = mby * 4 + (part == 2 ? p * 2 : 0);
            int sp = part == 2 ? (p == 0 ? 1 : 2) : (p == 0 ? 3 : 4);
            mv_pred(c, x4, y4, part == 1 ? 2 : 4, &mx, &my, sp);
            if (c->num_ref_idx_l0 > 1) {
                int rv = te_val(b, c->num_ref_idx_l0);
                ref = rv;
            } else
                ref = 0;
            {
                int32_t d0 = bse(b), d1 = bse(b);
                if (b->err)
                    return -ZD_EINVAL;
                mx += d0;
                my += d1;
            }
            mb_mc(c, mbx, mby, part == 1 ? p * 8 : 0, part == 2 ? p * 8 : 0,
                  part == 1 ? 8 : 16, part == 2 ? 8 : 16, (int)ref, (int)mx,
                  (int)my);
            set_mv(c, mbx, mby, part == 1 ? p * 8 : 0, part == 2 ? p * 8 : 0,
                   part == 1 ? 8 : 16, part == 2 ? 8 : 16, (int)mx, (int)my);
            c->ref_idx[mbx][mby] = (uint8_t)ref;
        }
    } else if (mb_type == 3 || mb_type == 4) {
        /* P_8x8 / P_8x8ref0 */
        int sub[4], p;
        for (p = 0; p < 4; ++p) {
            int st = (int)bue(b);
            if (st < 0 || st > 3)
                return -ZD_EINVAL;
            sub[p] = st;
        }
        for (p = 0; p < 4; ++p) {
            int sx = (p % 2) * 8, sy = (p / 2) * 8;
            int nparts = sub[p] == 0 ? 1 : sub[p] == 3 ? 4 : 2;
            int q;
            int32_t ref = 0;
            if (mb_type == 3 && c->num_ref_idx_l0 > 1) {
                int rv = te_val(b, c->num_ref_idx_l0);
                ref = rv;
            }
            for (q = 0; q < nparts; ++q) {
                int32_t mx, my, r2 = ref;
                int pw = sub[p] == 0 ? 8 : sub[p] == 1 ? 8 : 4;
                int ph = sub[p] == 0 ? 8 : sub[p] == 1 ? 4 : 8;
                int ox = 0, oy = 0;
                if (sub[p] == 3) {
                    pw = 4;
                    ph = 4;
                    ox = (q % 2) * 4;
                    oy = (q / 2) * 4;
                } else if (sub[p] == 1) {
                    oy = q * 4;
                } else if (sub[p] == 2) {
                    ox = q * 4;
                }
                mv_pred(c, mbx * 4 + (sx + ox) / 4, mby * 4 + (sy + oy) / 4,
                        pw / 4, &mx, &my, 0);
                {
                    int32_t d0 = bse(b), d1 = bse(b);
                    if (b->err)
                        return -ZD_EINVAL;
                    mx += d0;
                    my += d1;
                }
                mb_mc(c, mbx, mby, sx + ox, sy + oy, pw, ph, (int)r2, (int)mx,
                      (int)my);
                set_mv(c, mbx, mby, sx + ox, sy + oy, pw, ph, (int)mx,
                       (int)my);
            }
            c->ref_idx[mbx][mby] = (uint8_t)ref;
        }
    } else if (mb_type >= 5 && mb_type <= 30) {
        /* intra in P slice: 5=I_NxN 6..30=I_16x16 31=I_PCM */
        if (mb_type == 30) { /* I_PCM in P slice (mb_type = I-type + 5) */
            int pos = b->pos;
            int pad = (8 - (pos & 7)) & 7;
            b->pos += pad;
            for (i = 0; i < 256 && b->pos + 8 <= b->nbits; ++i)
                y[i / 16 * ZAVC_MAX_W + i % 16] = (uint8_t)bget(b, 8);
            for (i = 0; i < 64 && b->pos + 8 <= b->nbits; ++i)
                u[i / 8 * (ZAVC_MAX_W / 2) + i % 8] = (uint8_t)bget(b, 8);
            for (i = 0; i < 64 && b->pos + 8 <= b->nbits; ++i)
                v[i / 8 * (ZAVC_MAX_W / 2) + i % 8] = (uint8_t)bget(b, 8);
            c->mb_type_map[mbx][mby] = 1;
            set_mv_intra(c, mbx, mby);
            c->qp_map[mbx][mby] = (uint8_t)qp;
            return 0;
        }
        if (mb_type == 5) {
            /* reuse I_NxN path */
            int32_t modes[16];
            for (i = 0; i < 16; ++i) {
                /* bitstream order = 8x8-grouped scan (same as residual) */
                static const uint8_t ord[16] = {
                    0, 1, 4, 5, 2, 3, 6, 7, 8, 9, 12, 13, 10, 11, 14, 15
                };
                int blk = ord[i];
                int bx = mbx * 4 + (blk & 3), by = mby * 4 + (blk >> 2);
                int pred = i4_pred_mode(c, bx, by);
                int prev = bget(b, 1);
                if (prev) {
                    modes[blk] = pred;
                } else {
                    int rem = bget(b, 3);
                    modes[blk] = rem < pred ? rem : rem + 1;
                }
                c->i4_mode[bx][by] = (uint8_t)modes[blk];
            }
            {
                int icm2 = (int)bue(b);
                if (icm2 < 0)
                    return -ZD_EINVAL;
                icm = icm2;
            }
            {
                int cbpv = me_cavlc(c, b, 1, 0);
                if (cbpv < 0)
                    return -ZD_EINVAL;
                cbp = cbpv;
            }
            if (cbp > 0) {
                int d = (int)bse(b);
                if (b->err)
                    return -ZD_EINVAL;
                qp = qp + d; while (qp < 0) qp += 52; while (qp > 51) qp -= 52;
                if (qp < 0)
                    qp += 52;
            }
            c->mb_type_map[mbx][mby] = 1;
            set_mv_intra(c, mbx, mby);
            {
                struct ipred_ctx xu, xv;
                build_ipred_ctx(c, &xu, mbx * 8, mby * 8, 8, 8, 1);
                build_ipred_ctx(c, &xv, mbx * 8, mby * 8, 8, 8, 2);
                ipred_chroma(u, ZAVC_MAX_W / 2, icm, &xu);
                ipred_chroma(v, ZAVC_MAX_W / 2, icm, &xv);
            }
            {
                int r = mb_residual(c, b, mbx, mby, qp, cbp, 0, NULL, modes);
                if (r < 0)
                    return r;
            }
            c->qp_y = (uint8_t)qp;
            c->qp_map[mbx][mby] = (uint8_t)qp;
            return 0;
        }
        {
            int t = mb_type - 6;
            int pred = t & 3;
            int cbpc = (t >> 2) % 3;
            int cbpl = t >= 12 ? 15 : 0;
            int icm;
            cbp = cbpl | (cbpc << 4);
            icm = (int)bue(b);
            if (icm < 0)
                return -ZD_EINVAL;
            (void)icm;
            {
                /* I16 always codes mb_qp_delta (spec 7.3.5) */
                int d = (int)bse(b);
                if (b->err)
                    return -ZD_EINVAL;
                qp = qp + d; while (qp < 0) qp += 52; while (qp > 51) qp -= 52;
            }
            {
                struct ipred_ctx x;
                build_ipred_ctx(c, &x, mbx * 16, mby * 16, 16, 16, 0);
                ipred16(y, ZAVC_MAX_W, pred, &x);
            }
            zd_memset(dc, 0, sizeof(dc));
            {
                int nc = nnz_ctx(c, mbx * 4, mby * 4, 0);
                int tc = dec_blk(c, b, dc, zz4, 16, nc);
                if (tc < 0)
                    return tc;
                luma_dc_dequant(dc, qp);
            }
            c->mb_type_map[mbx][mby] = 2;
            set_mv_intra(c, mbx, mby);
            {
                struct ipred_ctx xu, xv;
                build_ipred_ctx(c, &xu, mbx * 8, mby * 8, 8, 8, 1);
                build_ipred_ctx(c, &xv, mbx * 8, mby * 8, 8, 8, 2);
                ipred_chroma(u, ZAVC_MAX_W / 2, icm, &xu);
                ipred_chroma(v, ZAVC_MAX_W / 2, icm, &xv);
            }
            {
                int r = mb_residual(c, b, mbx, mby, qp, cbp, 1, dc, NULL);
                if (r < 0)
                    return r;
            }
            c->qp_y = (uint8_t)qp;
            c->qp_map[mbx][mby] = (uint8_t)qp;
        }
    } else {
        return -ZD_EINVAL;
    }
    /* inter MBs (P_L0_* / P_8x8): coded_block_pattern + residual */
    if (!slice_is_i && mb_type <= 4) {
        int cbpv = me_cavlc(c, b, 0, 0);
        if (cbpv < 0)
            return -ZD_EINVAL;
        cbp = cbpv;
        if (cbp > 0) {
            int d = (int)bse(b);
            if (b->err)
                return -ZD_EINVAL;
            qp = qp + d;
            while (qp < 0)
                qp += 52;
            while (qp > 51)
                qp -= 52;
        }
        {
            int r = mb_residual(c, b, mbx, mby, qp, cbp, 0, NULL, NULL);
            if (r < 0)
                return r;
        }
    }
    c->qp_y = (uint8_t)qp;
    c->qp_map[mbx][mby] = (uint8_t)qp;
    return 0;
}

/* ---------------- slice driver + entry points -------------------------- */
static int decode_slice(struct zavc_ctx *c, const uint8_t *rbsp, uint32_t len,
                        int nal_ref, int idr, int nal_type) {
    struct zbits b;
    int32_t first_mb, slice_type, pps_id, frame_num, idr_pic_id = 0;
    int is_i, mmco5 = 0;
    int mbw = c->width_mbs, mbh = c->height_mbs;
    int skip_run = -1; /* ffmpeg mb_skip_run sentinel: run ue(v) is read at -1 only */
    (void)nal_type;

    bz_init(&b, rbsp, len);
    ++c->slice_cnt;
    first_mb = bue(&b);
    slice_type = bue(&b);
    pps_id = bue(&b);
    if (b.err || first_mb < 0 || slice_type < 0 || pps_id < 0)
        return -ZD_EINVAL;
    slice_type %= 5;
    is_i = (slice_type == 2 || slice_type == 7);
    {
        int fl = c->log2_max_frame_num;
        if (fl < 4 || fl > 16)
            return -ZD_EINVAL;
        frame_num = (int)bget(&b, (uint32_t)fl);
    }
    if (idr) {
        idr_pic_id = bue(&b);
        if (b.err || idr_pic_id < 0)
            return -ZD_EINVAL;
    }
    if (c->poc_type == 0) {
        uint32_t lsb = bget(&b, (uint32_t)(c->log2_max_poc_lsb));
        (void)lsb;
        if (c->bottom_field_poc) {
            (void)bse(&b);
        }
    } else if (c->poc_type == 1) {
        (void)bget(&b, 1);
    }
    if (!is_i) {
        if (bget(&b, 1)) { /* num_ref_idx_active_override */
            c->num_ref_idx_l0 = (int)bue(&b) + 1;
            if (c->num_ref_idx_l0 < 1 || c->num_ref_idx_l0 > 32)
                return -ZD_EINVAL;
        }
        if (bget(&b, 1)) { /* ref_pic_list_modification */
            int done = 0, guard = 0;
            while (!done && guard++ < 32) {
                int32_t op = bue(&b);
                if (b.err || op < 0 || op > 3)
                    return -ZD_EINVAL;
                if (op == 0)
                    done = 1;
                else if (op == 1 || op == 2)
                    (void)bue(&b);
                else if (op == 3)
                    (void)bget(&b, 1);
            }
        }
    }
    if (nal_ref) {
        if (idr) {
            c->no_output = (uint8_t)bget(&b, 1);
            (void)bget(&b, 1); /* long_term_reference_flag */
        } else {
            if (bget(&b, 1)) { /* adaptive_ref_pic_marking */
                int done = 0, guard = 0;
                while (!done && guard++ < 32) {
                    int32_t op = bue(&b);
                    if (b.err || op < 0 || op > 6)
                        return -ZD_EINVAL;
                    if (op == 0)
                        done = 1;
                    else {
                        (void)bue(&b);
                        if (op == 2 || op == 3 || op == 6)
                            (void)bue(&b);
                        if (op == 4)
                            (void)bue(&b);
                        if (op == 5)
                            mmco5 = 1;
                    }
                }
            }
        }
    }
    {
        int32_t d = bse(&b);
        if (b.err)
            return -ZD_EINVAL;
        c->qp_y = (uint8_t)(c->pic_init_qp + d < 0 ? c->pic_init_qp + d + 52 :
                            c->pic_init_qp + d > 51 ? c->pic_init_qp + d - 52 :
                            c->pic_init_qp + d);
    }
    if (c->deblock_ctrl) {
        int dis = (int)bue(&b);
        if (b.err || dis < 0 || dis > 2)
            return -ZD_EINVAL;
        c->disable_deblock = (uint8_t)dis;
        if (dis != 1) {
            (void)bse(&b);
            (void)bse(&b);
        }
    }
    if (b.err)
        return -ZD_EINVAL;

    /* new picture? */
    if (first_mb == 0) {
        int slot, i;
        if (idr) {
            for (i = 0; i < ZAVC_DPB; ++i) {
                c->dpb_used[i] = 0;
                c->dpb_is_ref[i] = 0;
                
            }
        } else if (mmco5) {
            for (i = 0; i < ZAVC_DPB; ++i)
                c->dpb_is_ref[i] = 0;
        }
        /* find free slot */
        slot = -1;
        for (i = 0; i < ZAVC_DPB; ++i) {
            if (!c->dpb_used[i] || (i != c->dpb_cur && !c->dpb_is_ref[i])) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            /* evict oldest short-term */
            int best = -1;
            uint32_t best_pn = 0x7fffffffu;
            for (i = 0; i < ZAVC_DPB; ++i) {
                if (c->dpb_is_ref[i] && c->dpb_poc[i] < best_pn) {
                    best_pn = c->dpb_poc[i];
                    best = i;
                }
            }
            slot = best >= 0 ? best : (ZAVC_DPB - 1);
        }
        c->dpb_cur = slot;
        c->dpb_used[slot] = 1;
        c->dpb_ready = 0;
        c->mbs_decoded = 0;
        c->frame_num = (uint32_t)frame_num;
        c->dpb_poc[slot] = c->poc_type == 2 ? frame_num * 2 : frame_num;
        c->dpb_is_ref[slot] = nal_ref && !idr ? 1 : 0;
        if (idr)
            c->dpb_is_ref[slot] = nal_ref ? 1 : 0;
        c->dpb_frame_num[slot] = (uint32_t)frame_num;
        c->dpb[slot].keyframe = idr ? 1 : 0; /* IDR marks a keyframe */
    } else {
        if (!c->dpb_used[c->dpb_cur])
            return -ZD_ESTATE;
    }

    /* build ref list: short-term refs sorted by poc descending (8.2.4) */
    {
        int n = 0, i, j;
        for (i = 0; i < ZAVC_DPB; ++i)
            c->ref_list[i] = 0;
        for (i = 0; i < ZAVC_DPB && n < ZAVC_DPB; ++i) {
            if (c->dpb_used[i] && c->dpb_is_ref[i] && i != c->dpb_cur) {
                int pos = n++;
                for (j = pos; j > 0; --j) {
                    if (c->dpb_poc[c->ref_list[j - 1]] < c->dpb_poc[i]) {
                        c->ref_list[j] = c->ref_list[j - 1];
                        pos = j - 1;
                    }
                }
                c->ref_list[pos] = (uint8_t)i;
            }
        }
    }

    /* MB loop */
    {
        int mbx = c->mbs_decoded % mbw, mby = c->mbs_decoded / mbw;
        while (c->mbs_decoded < (uint32_t)(mbw * mbh) &&
               (skip_run > 0 || bmore(&b))) {
            int r = decode_mb(c, &b, mbx, mby, is_i, &skip_run);
            if (r < 0)
                return r;
            c->mbs_decoded++;
            mbx = c->mbs_decoded % mbw;
            mby = c->mbs_decoded / mbw;
            if (b.err)
                return -ZD_EINVAL;
        }
    }

    deblock_frame(c);
    c->dpb_ready = 1;
    /* API contract: 1 = frame completed (all MBs of the picture decoded) */
    return c->mbs_decoded >= (uint32_t)(mbw * mbh) ? 1 : 0;
}

int zavc_decode_nal(struct zavc_ctx *c, const uint8_t *nal, uint32_t len) {
    uint8_t hdr;
    int nal_type, nal_ref;
    const uint8_t *rbsp;
    uint32_t rlen;

    if (!c || !nal || len == 0)
        return -ZD_EINVAL;
    hdr = nal[0];
    if (hdr & 0x80)
        return -ZD_EINVAL; /* forbidden bit */
    nal_ref = (hdr >> 5) & 3;
    nal_type = hdr & 0x1f;
    rlen = nal_unescape(c->rbsp, nal + 1, len - 1);
    rbsp = c->rbsp;
    if (nal_type == 7 || nal_type == 8) {
        struct zbits bb;
        bz_init(&bb, rbsp, rlen);
        return nal_type == 7 ? parse_sps(c, &bb) : parse_pps(c, &bb);
    }
    if (nal_type == 5 || nal_type == 1) {
        if (!c->sps_valid || !c->pps_valid)
            return -ZD_ESTATE;
        return decode_slice(c, rbsp, rlen, nal_ref, nal_type == 5, nal_type);
    }
    return 0; /* SEI/AUD/others: ignore */
}

int zavc_frame(struct zavc_ctx *c, struct zavc_frame *out) {
    if (!c || !out)
        return -ZD_EINVAL;
    if (!c->dpb_ready)
        return -ZD_EAGAIN;
    {
        struct zavc_frame *f = &c->dpb[c->dpb_cur];
        out->w = (uint16_t)(c->width_mbs * 16);
        out->h = (uint16_t)(c->height_mbs * 16);
        out->y = f->y;
        out->u = f->u;
        out->v = f->v;
        out->keyframe = f->keyframe;
    }
    return 0;
}

int zavc_init(struct zavc_ctx *c, struct zavc_frames *frames) {
    int i;
    if (!c || !frames)
        return -ZD_EINVAL;
    zd_memset(c, 0, sizeof(*c));
    for (i = 0; i < ZAVC_DPB; ++i) {
        c->dpb[i].y = frames->p[i];
        c->dpb[i].u = frames->p[i] + ZAVC_MAX_W * ZAVC_MAX_H;
        c->dpb[i].v = frames->p[i] + ZAVC_MAX_W * ZAVC_MAX_H +
                      (ZAVC_MAX_W / 2) * (ZAVC_MAX_H / 2);
    }
    c->dpb_cur = -1;
    return 0;
}
