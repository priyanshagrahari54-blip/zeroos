#include "zdecode_ll_core.h"

static inline uint8_t clamp_u8(int32_t v) {
    if (v < 0) return 0U;
    if (v > 255) return 255U;
    return (uint8_t)v;
}

static inline int32_t abs_i32(int32_t v) {
    return v < 0 ? -v : v;
}

static inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* --- 1. NAL framing & EBSP -> RBSP --- */

static int match_start_code(const uint8_t *buf, uint32_t len, uint32_t pos,
                            uint32_t *sc_len_out) {
    if (pos + 3U <= len && buf[pos] == 0U && buf[pos + 1U] == 0U) {
        if (buf[pos + 2U] == 1U) {
            if (sc_len_out) *sc_len_out = 3U;
            return 1;
        }
        if (pos + 4U <= len && buf[pos + 2U] == 0U && buf[pos + 3U] == 1U) {
            if (sc_len_out) *sc_len_out = 4U;
            return 1;
        }
    }
    return 0;
}

int zdec_find_annexb_nal(const uint8_t *buf, uint32_t len, uint32_t offset,
                         uint32_t *nal_start_out, uint32_t *nal_len_out) {
    if (!buf || !nal_start_out || !nal_len_out || offset >= len)
        return -1;
    uint32_t pos = offset;
    uint32_t sc_len = 0U;
    while (pos + 3U <= len && !match_start_code(buf, len, pos, &sc_len))
        pos++;
    if (pos + 3U > len)
        return -1;
    uint32_t start = pos + sc_len;
    uint32_t end = start;
    while (end + 3U <= len) {
        uint32_t next_sc = 0U;
        if (match_start_code(buf, len, end, &next_sc))
            break;
        end++;
    }
    if (end + 3U > len)
        end = len;
    if (end <= start)
        return -1;
    *nal_start_out = start;
    *nal_len_out = end - start;
    return 0;
}

int zdec_avcc_next_nal(const uint8_t *buf, uint32_t len, uint32_t *pos_io,
                       uint8_t length_size,
                       const uint8_t **nal_out, uint32_t *nal_len_out) {
    if (!buf || !pos_io || !nal_out || !nal_len_out)
        return -1;
    if (length_size != 1U && length_size != 2U && length_size != 4U)
        return -1;
    uint32_t p = *pos_io;
    if (p > len || len - p < (uint32_t)length_size)
        return -1;
    uint32_t nlen = 0U;
    for (uint8_t i = 0U; i < length_size; ++i)
        nlen = (nlen << 8) | (uint32_t)buf[p + i];
    p += length_size;
    if (nlen == 0U || nlen > len - p)
        return -1;
    *nal_out = buf + p;
    *nal_len_out = nlen;
    *pos_io = p + nlen;
    return 0;
}

int zdec_ebsp_to_rbsp(const uint8_t *src, uint32_t src_len,
                      uint8_t *dst, uint32_t dst_cap, uint32_t *out_len) {
    if (!src || !dst || !out_len)
        return -1;
    uint32_t zeros = 0U;
    uint32_t di = 0U;
    for (uint32_t i = 0U; i < src_len; ++i) {
        uint8_t b = src[i];
        if (zeros >= 2U && b == 0x03U && i + 1U < src_len && src[i + 1U] <= 0x03U) {
            zeros = 0U;
            continue; /* strip emulation prevention byte */
        }
        if (di >= dst_cap)
            return -1;
        dst[di++] = b;
        zeros = (b == 0U) ? (zeros + 1U) : 0U;
    }
    *out_len = di;
    return 0;
}

/* --- 2. Bitstream & Exp-Golomb --- */

void zdec_br_init(struct zdec_bitreader *br, const uint8_t *data, uint32_t size) {
    if (!br)
        return;
    br->data = data;
    br->size = size;
    br->bit_pos = 0U;
    br->error = (!data && size) ? 1U : 0U;
    br->reserved[0] = br->reserved[1] = br->reserved[2] = 0U;
}

uint32_t zdec_br_bits_left(const struct zdec_bitreader *br) {
    if (!br || br->error)
        return 0U;
    uint32_t total = br->size * 8U;
    return br->bit_pos >= total ? 0U : (total - br->bit_pos);
}

uint32_t zdec_br_read_bits(struct zdec_bitreader *br, uint8_t count) {
    if (!br || br->error || count == 0U || count > 32U) {
        if (br && count > 32U) br->error = 1U;
        return 0U;
    }
    if (zdec_br_bits_left(br) < (uint32_t)count) {
        br->error = 1U;
        return 0U;
    }
    uint32_t val = 0U;
    for (uint8_t i = 0U; i < count; ++i) {
        uint32_t byte_idx = br->bit_pos >> 3;
        uint32_t bit_off = 7U - (br->bit_pos & 7U);
        val = (val << 1) | (uint32_t)((br->data[byte_idx] >> bit_off) & 1U);
        br->bit_pos++;
    }
    return val;
}

uint32_t zdec_br_read_ue(struct zdec_bitreader *br) {
    if (!br || br->error)
        return 0U;
    uint8_t zeros = 0U;
    while (zeros < 32U) {
        if (zdec_br_bits_left(br) == 0U) {
            br->error = 1U;
            return 0U;
        }
        if (zdec_br_read_bits(br, 1U) == 1U)
            break;
        zeros++;
    }
    if (zeros >= 32U) {
        br->error = 1U;
        return 0U;
    }
    if (zeros == 0U)
        return 0U;
    uint32_t suffix = zdec_br_read_bits(br, zeros);
    if (br->error)
        return 0U;
    return ((1U << zeros) - 1U) + suffix;
}

int32_t zdec_br_read_se(struct zdec_bitreader *br) {
    uint32_t k = zdec_br_read_ue(br);
    if (!br || br->error)
        return 0;
    if (k & 1U)
        return (int32_t)((k + 1U) >> 1);
    return -(int32_t)(k >> 1);
}

/* --- 3. Real H.264 SPS RBSP parser --- */

int zdec_parse_sps_rbsp(const uint8_t *rbsp, uint32_t rbsp_len,
                        struct zdec_sps_info *out) {
    if (!rbsp || !out || rbsp_len < 4U)
        return -1;
    struct zdec_bitreader br;
    zdec_br_init(&br, rbsp, rbsp_len);

    uint8_t profile_idc = (uint8_t)zdec_br_read_bits(&br, 8U);
    (void)zdec_br_read_bits(&br, 8U); /* constraint flags */
    uint8_t level_idc = (uint8_t)zdec_br_read_bits(&br, 8U);
    (void)zdec_br_read_ue(&br); /* seq_parameter_set_id */

    uint8_t chroma_fmt = 1U; /* default 4:2:0 */
    if (profile_idc == 100U || profile_idc == 110U || profile_idc == 122U ||
        profile_idc == 244U || profile_idc == 44U  || profile_idc == 83U  ||
        profile_idc == 86U  || profile_idc == 118U || profile_idc == 128U) {
        chroma_fmt = (uint8_t)zdec_br_read_ue(&br);
        if (chroma_fmt == 3U)
            (void)zdec_br_read_bits(&br, 1U); /* separate_colour_plane_flag */
        (void)zdec_br_read_ue(&br); /* bit_depth_luma_minus8 */
        (void)zdec_br_read_ue(&br); /* bit_depth_chroma_minus8 */
        (void)zdec_br_read_bits(&br, 1U); /* qpprime_y_zero_transform_bypass_flag */
        uint32_t scaling_present = zdec_br_read_bits(&br, 1U);
        if (scaling_present)
            return -1; /* keep minimal parser honest on custom scaling lists */
    }

    (void)zdec_br_read_ue(&br); /* log2_max_frame_num_minus4 */
    uint32_t poc_type = zdec_br_read_ue(&br);
    if (poc_type == 0U) {
        (void)zdec_br_read_ue(&br); /* log2_max_pic_order_cnt_lsb_minus4 */
    } else if (poc_type == 1U) {
        (void)zdec_br_read_bits(&br, 1U);
        (void)zdec_br_read_se(&br);
        (void)zdec_br_read_se(&br);
        uint32_t n = zdec_br_read_ue(&br);
        if (n > 255U) return -1;
        for (uint32_t i = 0U; i < n; ++i)
            (void)zdec_br_read_se(&br);
    }

    (void)zdec_br_read_ue(&br); /* max_num_ref_frames */
    (void)zdec_br_read_bits(&br, 1U); /* gaps_in_frame_num_value_allowed_flag */
    uint32_t pic_w_mbs = zdec_br_read_ue(&br) + 1U;
    uint32_t pic_h_map_units = zdec_br_read_ue(&br) + 1U;
    uint32_t frame_mbs_only = zdec_br_read_bits(&br, 1U);
    if (!frame_mbs_only)
        (void)zdec_br_read_bits(&br, 1U); /* mb_adaptive_frame_field_flag */
    (void)zdec_br_read_bits(&br, 1U); /* direct_8x8_inference_flag */

    uint32_t crop_l = 0U, crop_r = 0U, crop_t = 0U, crop_b = 0U;
    if (zdec_br_read_bits(&br, 1U)) { /* frame_cropping_flag */
        crop_l = zdec_br_read_ue(&br);
        crop_r = zdec_br_read_ue(&br);
        crop_t = zdec_br_read_ue(&br);
        crop_b = zdec_br_read_ue(&br);
    }
    if (br.error || pic_w_mbs == 0U || pic_h_map_units == 0U ||
        pic_w_mbs > 512U || pic_h_map_units > 512U)
        return -1;

    uint32_t raw_w = pic_w_mbs * 16U;
    uint32_t raw_h = pic_h_map_units * 16U * (2U - frame_mbs_only);
    uint32_t sub_w = (chroma_fmt == 1U || chroma_fmt == 2U) ? 2U : 1U;
    uint32_t sub_h = (chroma_fmt == 1U) ? 2U : 1U;
    uint32_t crop_unit_y = sub_h * (2U - frame_mbs_only);
    uint32_t dx = (crop_l + crop_r) * sub_w;
    uint32_t dy = (crop_t + crop_b) * crop_unit_y;
    if (dx >= raw_w || dy >= raw_h)
        return -1;

    out->profile_idc = profile_idc;
    out->level_idc = level_idc;
    out->chroma_format_idc = chroma_fmt;
    out->frame_mbs_only = (uint8_t)frame_mbs_only;
    out->width_mbs = (uint16_t)pic_w_mbs;
    out->height_mbs = (uint16_t)(pic_h_map_units * (2U - frame_mbs_only));
    out->width = (uint16_t)(raw_w - dx);
    out->height = (uint16_t)(raw_h - dy);
    return 0;
}

/* --- 4. Exact ITU-T H.264 4x4 integer IDCT (shift/add only) --- */

void zdec_h264_idct4x4_add(uint8_t *dst, uint32_t stride,
                           const int16_t coeffs[16]) {
    if (!dst || !coeffs)
        return;
    int32_t tmp[16];
    for (int i = 0; i < 4; ++i) {
        int32_t c0 = coeffs[i * 4 + 0];
        int32_t c1 = coeffs[i * 4 + 1];
        int32_t c2 = coeffs[i * 4 + 2];
        int32_t c3 = coeffs[i * 4 + 3];
        int32_t z0 = c0 + c2;
        int32_t z1 = c0 - c2;
        int32_t z2 = (c1 >> 1) - c3;
        int32_t z3 = c1 + (c3 >> 1);
        tmp[i * 4 + 0] = z0 + z3;
        tmp[i * 4 + 1] = z1 + z2;
        tmp[i * 4 + 2] = z1 - z2;
        tmp[i * 4 + 3] = z0 - z3;
    }
    for (int j = 0; j < 4; ++j) {
        int32_t t0 = tmp[0 * 4 + j];
        int32_t t1 = tmp[1 * 4 + j];
        int32_t t2 = tmp[2 * 4 + j];
        int32_t t3 = tmp[3 * 4 + j];
        int32_t z0 = t0 + t2;
        int32_t z1 = t0 - t2;
        int32_t z2 = (t1 >> 1) - t3;
        int32_t z3 = t1 + (t3 >> 1);
        int32_t d0 = (z0 + z3 + 32) >> 6;
        int32_t d1 = (z1 + z2 + 32) >> 6;
        int32_t d2 = (z1 - z2 + 32) >> 6;
        int32_t d3 = (z0 - z3 + 32) >> 6;
        dst[0U * stride + (uint32_t)j] = clamp_u8((int32_t)dst[0U * stride + (uint32_t)j] + d0);
        dst[1U * stride + (uint32_t)j] = clamp_u8((int32_t)dst[1U * stride + (uint32_t)j] + d1);
        dst[2U * stride + (uint32_t)j] = clamp_u8((int32_t)dst[2U * stride + (uint32_t)j] + d2);
        dst[3U * stride + (uint32_t)j] = clamp_u8((int32_t)dst[3U * stride + (uint32_t)j] + d3);
    }
}

/* --- 5. Fused Bilinear YUV420 / NV12 -> XRGB8888 / BGRX8888 movie blitter --- */

static inline uint32_t zdec_pack_px(uint32_t r, uint32_t g, uint32_t b, uint8_t out_fmt) {
    if (out_fmt == ZDEC_FMT_BGRX8888)
        return 0xFF000000U | (b << 16) | (g << 8) | r;
    if (out_fmt == ZDEC_FMT_XRGB8888)
        return 0xFF000000U | (r << 16) | (g << 8) | b;
    return (r << 16) | (g << 8) | b;
}

static inline uint8_t zdec_bilerp_plane(const uint8_t *plane, uint32_t stride,
                                        uint32_t w, uint32_t h,
                                        int32_t x_q8, int32_t y_q8) {
    if (x_q8 < 0) x_q8 = 0;
    if (y_q8 < 0) y_q8 = 0;
    int32_t max_x = ((int32_t)w - 1) << 8;
    int32_t max_y = ((int32_t)h - 1) << 8;
    if (x_q8 > max_x) x_q8 = max_x;
    if (y_q8 > max_y) y_q8 = max_y;

    uint32_t x0 = (uint32_t)(x_q8 >> 8);
    uint32_t y0 = (uint32_t)(y_q8 >> 8);
    uint32_t x1 = (x0 + 1U < w) ? (x0 + 1U) : x0;
    uint32_t y1 = (y0 + 1U < h) ? (y0 + 1U) : y0;
    uint32_t fx = (uint32_t)(x_q8 & 0xFF);
    uint32_t fy = (uint32_t)(y_q8 & 0xFF);
    uint32_t ix = 256U - fx;
    uint32_t iy = 256U - fy;

    const uint8_t *r0 = plane + y0 * stride;
    const uint8_t *r1 = plane + y1 * stride;
    uint32_t top = (uint32_t)r0[x0] * ix + (uint32_t)r0[x1] * fx;
    uint32_t bot = (uint32_t)r1[x0] * ix + (uint32_t)r1[x1] * fx;
    return (uint8_t)((top * iy + bot * fy + 32768U) >> 16);
}

static inline uint8_t zdec_bilerp_nv12_ch(const uint8_t *uv, uint32_t stride,
                                          uint32_t uv_w, uint32_t uv_h,
                                          int32_t x_q8, int32_t y_q8,
                                          uint32_t ch_off) {
    if (x_q8 < 0) x_q8 = 0;
    if (y_q8 < 0) y_q8 = 0;
    int32_t max_x = ((int32_t)uv_w - 1) << 8;
    int32_t max_y = ((int32_t)uv_h - 1) << 8;
    if (x_q8 > max_x) x_q8 = max_x;
    if (y_q8 > max_y) y_q8 = max_y;

    uint32_t x0 = (uint32_t)(x_q8 >> 8);
    uint32_t y0 = (uint32_t)(y_q8 >> 8);
    uint32_t x1 = (x0 + 1U < uv_w) ? (x0 + 1U) : x0;
    uint32_t y1 = (y0 + 1U < uv_h) ? (y0 + 1U) : y0;
    uint32_t fx = (uint32_t)(x_q8 & 0xFF);
    uint32_t fy = (uint32_t)(y_q8 & 0xFF);
    uint32_t ix = 256U - fx;
    uint32_t iy = 256U - fy;

    const uint8_t *r0 = uv + y0 * stride;
    const uint8_t *r1 = uv + y1 * stride;
    uint32_t top = (uint32_t)r0[x0 * 2U + ch_off] * ix + (uint32_t)r0[x1 * 2U + ch_off] * fx;
    uint32_t bot = (uint32_t)r1[x0 * 2U + ch_off] * ix + (uint32_t)r1[x1 * 2U + ch_off] * fx;
    return (uint8_t)((top * iy + bot * fy + 32768U) >> 16);
}

static void zdec_clear_letterbox(uint32_t *dst_fb, uint32_t dst_stride_px,
                                 uint16_t panel_h,
                                 uint16_t dst_x, uint16_t dst_y,
                                 uint16_t dst_w, uint16_t dst_h,
                                 uint32_t black_px) {
    for (uint16_t py = 0U; py < panel_h; ++py) {
        uint32_t *row = dst_fb + (uint32_t)py * dst_stride_px;
        if (py < dst_y || py >= (uint32_t)dst_y + dst_h) {
            for (uint32_t px = 0U; px < dst_stride_px; ++px) row[px] = black_px;
        } else {
            for (uint32_t px = 0U; px < dst_x; ++px) row[px] = black_px;
            for (uint32_t px = (uint32_t)dst_x + dst_w; px < dst_stride_px; ++px) row[px] = black_px;
        }
    }
}

static void zdec_get_matrix(uint8_t matrix, uint8_t full_range,
                            int32_t *c_y, int32_t *c_rv, int32_t *c_gu,
                            int32_t *c_gv, int32_t *c_bu) {
    if (full_range == ZDEC_RANGE_FULL) {
        *c_y  = 1024;
        *c_rv = (matrix == ZDEC_COLOR_BT709) ? 1613 : 1436;
        *c_gu = (matrix == ZDEC_COLOR_BT709) ?  192 :  352;
        *c_gv = (matrix == ZDEC_COLOR_BT709) ?  479 :  731;
        *c_bu = (matrix == ZDEC_COLOR_BT709) ? 1902 : 1815;
    } else {
        *c_y  = 1192; /* 1.164 * 1024 */
        *c_rv = (matrix == ZDEC_COLOR_BT709) ? 1836 : 1634;
        *c_gu = (matrix == ZDEC_COLOR_BT709) ?  218 :  400;
        *c_gv = (matrix == ZDEC_COLOR_BT709) ?  546 :  833;
        *c_bu = (matrix == ZDEC_COLOR_BT709) ? 2166 : 2066;
    }
}

static inline uint32_t zdec_yuv_px_convert(int32_t y_val, int32_t u_val, int32_t v_val,
                                           int32_t y_off, int32_t c_y, int32_t c_rv,
                                           int32_t c_gu, int32_t c_gv, int32_t c_bu,
                                           uint16_t sat_q8, uint8_t out_fmt) {
    /* Signed subtract + clamp guarantees black (Y=0 or Y=16) NEVER wraps to white. */
    int32_t y_adj = y_val - y_off;
    if (y_adj <= 0)
        return zdec_pack_px(0U, 0U, 0U, out_fmt); /* Deep-black chroma noise gate */

    int32_t u_adj = ((u_val - 128) * (int32_t)sat_q8) >> 8;
    int32_t v_adj = ((v_val - 128) * (int32_t)sat_q8) >> 8;
    int32_t y_term = c_y * y_adj;
    uint32_t r = clamp_u8((y_term + c_rv * v_adj + 512) >> 10);
    uint32_t g = clamp_u8((y_term - c_gu * u_adj - c_gv * v_adj + 512) >> 10);
    uint32_t b = clamp_u8((y_term + c_bu * u_adj + 512) >> 10);
    return zdec_pack_px(r, g, b, out_fmt);
}

int zdec_yuv420_to_xrgb_pro(const struct zdec_yuv420_frame *src,
                            uint32_t *dst_fb, uint32_t dst_stride_px,
                            uint16_t panel_h,
                            uint16_t dst_x, uint16_t dst_y,
                            uint16_t dst_w, uint16_t dst_h,
                            const struct zdec_video_opts *opts) {
    if (!src || !src->y || !src->u || !src->v || !dst_fb)
        return -1;
    if (!src->width || !src->height || !dst_w || !dst_h)
        return -1;
    if (dst_stride_px < (uint32_t)dst_x + (uint32_t)dst_w)
        return -1;
    if (panel_h > 0U && panel_h < (uint32_t)dst_y + (uint32_t)dst_h)
        return -1;
    uint32_t uv_w = (uint32_t)(src->width + 1U) >> 1;
    uint32_t uv_h = (uint32_t)(src->height + 1U) >> 1;
    if (src->y_stride < src->width || src->uv_stride < uv_w)
        return -1;

    struct zdec_video_opts o;
    if (opts) {
        o = *opts;
    } else {
        o.color_matrix = ZDEC_COLOR_BT709;
        o.color_range = ZDEC_RANGE_LIMITED;
        o.chroma_order = ZDEC_CHROMA_I420;
        o.out_fmt = ZDEC_FMT_XRGB8888;
        o.sat_q8 = 256U;
        o.sharpen_q8 = 32U;
        o.clear_bars = 1U;
    }

    const uint8_t *u_plane = (o.chroma_order == ZDEC_CHROMA_YV12) ? src->v : src->u;
    const uint8_t *v_plane = (o.chroma_order == ZDEC_CHROMA_YV12) ? src->u : src->v;
    int32_t c_y, c_rv, c_gu, c_gv, c_bu;
    zdec_get_matrix(o.color_matrix, o.color_range, &c_y, &c_rv, &c_gu, &c_gv, &c_bu);
    int32_t y_off = (o.color_range == ZDEC_RANGE_FULL) ? 0 : 16;

    if (o.clear_bars && panel_h > 0U)
        zdec_clear_letterbox(dst_fb, dst_stride_px, panel_h, dst_x, dst_y, dst_w, dst_h,
                             zdec_pack_px(0U, 0U, 0U, o.out_fmt));

    /* Hoisted Q16 pixel-center steppers: ZERO 64-bit divisions inside inner pixel loop! */
    const int64_t step_x_q16 = ((int64_t)src->width << 16) / (int64_t)dst_w;
    const int64_t step_y_q16 = ((int64_t)src->height << 16) / (int64_t)dst_h;
    const int64_t start_x_q16 = (step_x_q16 >> 1) - 32768;
    const int64_t start_y_q16 = (step_y_q16 >> 1) - 32768;
    const int32_t max_yx_q8 = ((int32_t)src->width - 1) << 8;
    const int32_t max_yy_q8 = ((int32_t)src->height - 1) << 8;
    const int32_t max_cx_q8 = ((int32_t)uv_w - 1) << 8;
    const int32_t max_cy_q8 = ((int32_t)uv_h - 1) << 8;
    const uint32_t black_px = zdec_pack_px(0U, 0U, 0U, o.out_fmt);
    const uint32_t y_w = src->width;
    const uint32_t y_h = src->height;
    const uint32_t y_str = src->y_stride;
    const uint32_t uv_str = src->uv_stride;
    const int32_t sat = (int32_t)o.sat_q8;
    const uint8_t sharp = o.sharpen_q8;
    const uint8_t fmt = o.out_fmt;

    /* Pre-bake saturation into chroma matrix coefficients (removes 2 multiplies + 2 shifts/px!). */
    const int32_t k_rv = (c_rv * sat) >> 8;
    const int32_t k_gu = (c_gu * sat) >> 8;
    const int32_t k_gv = (c_gv * sat) >> 8;
    const int32_t k_bu = (c_bu * sat) >> 8;

    /* Exact interior span where both Y and chroma samples stay strictly in-bounds (zero edge clamps!). */
    uint16_t int_start = dst_w;
    uint16_t int_end = 0U;
    if (y_w >= 2U && uv_w >= 2U) {
        int64_t sx_scan = start_x_q16;
        for (uint16_t dx = 0U; dx < dst_w; ++dx, sx_scan += step_x_q16) {
            int32_t rsx = (int32_t)(sx_scan >> 8);
            int32_t rcx = ((rsx + 128) >> 1) - 128;
            if (rsx >= 0 && rsx < max_yx_q8 && rcx >= 0 && rcx < max_cx_q8) {
                if (int_start == dst_w) int_start = dx;
                int_end = (uint16_t)(dx + 1U);
            }
        }
    }

    int64_t sy_acc_q16 = start_y_q16;
    for (uint16_t dy = 0U; dy < dst_h; ++dy, sy_acc_q16 += step_y_q16) {
        int32_t raw_sy = (int32_t)(sy_acc_q16 >> 8);
        int32_t sy_q8 = raw_sy;
        if (sy_q8 < 0) sy_q8 = 0;
        else if (sy_q8 > max_yy_q8) sy_q8 = max_yy_q8;
        int32_t cy_q8 = ((raw_sy + 128) >> 1) - 128;
        if (cy_q8 < 0) cy_q8 = 0;
        else if (cy_q8 > max_cy_q8) cy_q8 = max_cy_q8;

        const uint32_t yy0 = (uint32_t)(sy_q8 >> 8);
        const uint32_t yy1 = (yy0 + 1U < y_h) ? (yy0 + 1U) : yy0;
        const uint32_t y_fy = (uint32_t)(sy_q8 & 0xFF);
        const uint32_t y_iy = 256U - y_fy;
        const uint8_t *yr0 = src->y + yy0 * y_str;
        const uint8_t *yr1 = src->y + yy1 * y_str;

        const uint32_t cy0 = (uint32_t)(cy_q8 >> 8);
        const uint32_t cy1 = (cy0 + 1U < uv_h) ? (cy0 + 1U) : cy0;
        const uint32_t c_fy = (uint32_t)(cy_q8 & 0xFF);
        const uint32_t c_iy = 256U - c_fy;
        const uint8_t *ur0 = u_plane + cy0 * uv_str;
        const uint8_t *ur1 = u_plane + cy1 * uv_str;
        const uint8_t *vr0 = v_plane + cy0 * uv_str;
        const uint8_t *vr1 = v_plane + cy1 * uv_str;

        uint32_t *out_row = dst_fb + ((uint32_t)dst_y + dy) * dst_stride_px + dst_x;
        int32_t prev_y = -1;
        int64_t sx_acc_q16 = start_x_q16;

        /* Left border (clamped) */
        for (uint16_t dx = 0U; dx < int_start; ++dx, sx_acc_q16 += step_x_q16) {
            int32_t raw_sx = (int32_t)(sx_acc_q16 >> 8);
            int32_t sx_q8 = raw_sx < 0 ? 0 : (raw_sx > max_yx_q8 ? max_yx_q8 : raw_sx);
            uint32_t yx0 = (uint32_t)(sx_q8 >> 8);
            uint32_t yx1 = (yx0 + 1U < y_w) ? (yx0 + 1U) : yx0;
            uint32_t y_fx = (uint32_t)(sx_q8 & 0xFF), y_ix = 256U - y_fx;
            int32_t y_val = (int32_t)((((uint32_t)yr0[yx0] * y_ix + (uint32_t)yr0[yx1] * y_fx) * y_iy +
                                       ((uint32_t)yr1[yx0] * y_ix + (uint32_t)yr1[yx1] * y_fx) * y_fy + 32768U) >> 16);
            if (sharp > 0U && prev_y >= 0 && y_val > y_off + 4) {
                y_val = clamp_i32(y_val + ((clamp_i32(y_val - prev_y, -24, 24) * (int32_t)sharp) >> 9), y_off, 255);
            }
            prev_y = y_val;
            int32_t y_adj = y_val - y_off;
            if (y_adj <= 0) { out_row[dx] = black_px; continue; }
            int32_t cx_q8 = ((raw_sx + 128) >> 1) - 128;
            if (cx_q8 < 0) cx_q8 = 0; else if (cx_q8 > max_cx_q8) cx_q8 = max_cx_q8;
            uint32_t cx0 = (uint32_t)(cx_q8 >> 8);
            uint32_t cx1 = (cx0 + 1U < uv_w) ? (cx0 + 1U) : cx0;
            uint32_t c_fx = (uint32_t)(cx_q8 & 0xFF), c_ix = 256U - c_fx;
            int32_t u_adj = (int32_t)((((uint32_t)ur0[cx0] * c_ix + (uint32_t)ur0[cx1] * c_fx) * c_iy +
                                       ((uint32_t)ur1[cx0] * c_ix + (uint32_t)ur1[cx1] * c_fx) * c_fy + 32768U) >> 16) - 128;
            int32_t v_adj = (int32_t)((((uint32_t)vr0[cx0] * c_ix + (uint32_t)vr0[cx1] * c_fx) * c_iy +
                                       ((uint32_t)vr1[cx0] * c_ix + (uint32_t)vr1[cx1] * c_fx) * c_fy + 32768U) >> 16) - 128;
            int32_t yt = c_y * y_adj + 512;
            out_row[dx] = zdec_pack_px(clamp_u8((yt + k_rv * v_adj) >> 10),
                                       clamp_u8((yt - k_gu * u_adj - k_gv * v_adj) >> 10),
                                       clamp_u8((yt + k_bu * u_adj) >> 10), fmt);
        }

        /* Interior fast-path: ZERO edge clamps + cached vertical chroma columns! */
        uint32_t last_cx0 = 0xFFFFFFFFU;
        uint32_t u_col0 = 0U, u_col1 = 0U, v_col0 = 0U, v_col1 = 0U;
        for (uint16_t dx = int_start; dx < int_end; ++dx, sx_acc_q16 += step_x_q16) {
            const int32_t raw_sx = (int32_t)(sx_acc_q16 >> 8);
            const uint32_t yx0 = (uint32_t)(raw_sx >> 8);
            const uint32_t y_fx = (uint32_t)(raw_sx & 0xFF);
            const uint32_t y_ix = 256U - y_fx;
            const uint32_t y_top = (uint32_t)yr0[yx0] * y_ix + (uint32_t)yr0[yx0 + 1U] * y_fx;
            const uint32_t y_bot = (uint32_t)yr1[yx0] * y_ix + (uint32_t)yr1[yx0 + 1U] * y_fx;
            int32_t y_val = (int32_t)((y_top * y_iy + y_bot * y_fy + 32768U) >> 16);

            if (sharp > 0U && prev_y >= 0 && y_val > y_off + 4) {
                y_val = clamp_i32(y_val + ((clamp_i32(y_val - prev_y, -24, 24) * (int32_t)sharp) >> 9), y_off, 255);
            }
            prev_y = y_val;

            const int32_t y_adj = y_val - y_off;
            if (y_adj <= 0) {
                out_row[dx] = black_px;
                continue;
            }

            const int32_t cx_q8 = ((raw_sx + 128) >> 1) - 128;
            const uint32_t cx0 = (uint32_t)(cx_q8 >> 8);
            if (cx0 != last_cx0) {
                /* Vertically interpolate U & V columns ONLY when chroma index advances (~2x fewer loads+muls!). */
                last_cx0 = cx0;
                u_col0 = (uint32_t)ur0[cx0] * c_iy + (uint32_t)ur1[cx0] * c_fy;
                u_col1 = (uint32_t)ur0[cx0 + 1U] * c_iy + (uint32_t)ur1[cx0 + 1U] * c_fy;
                v_col0 = (uint32_t)vr0[cx0] * c_iy + (uint32_t)vr1[cx0] * c_fy;
                v_col1 = (uint32_t)vr0[cx0 + 1U] * c_iy + (uint32_t)vr1[cx0 + 1U] * c_fy;
            }
            const uint32_t c_fx = (uint32_t)(cx_q8 & 0xFF);
            const uint32_t c_ix = 256U - c_fx;
            const int32_t u_adj = (int32_t)((u_col0 * c_ix + u_col1 * c_fx + 32768U) >> 16) - 128;
            const int32_t v_adj = (int32_t)((v_col0 * c_ix + v_col1 * c_fx + 32768U) >> 16) - 128;

            const int32_t yt = c_y * y_adj + 512;
            const uint32_t r = clamp_u8((yt + k_rv * v_adj) >> 10);
            const uint32_t g = clamp_u8((yt - k_gu * u_adj - k_gv * v_adj) >> 10);
            const uint32_t b = clamp_u8((yt + k_bu * u_adj) >> 10);
            out_row[dx] = zdec_pack_px(r, g, b, fmt);
        }

        /* Right border (clamped) */
        for (uint16_t dx = int_end; dx < dst_w; ++dx, sx_acc_q16 += step_x_q16) {
            int32_t raw_sx = (int32_t)(sx_acc_q16 >> 8);
            int32_t sx_q8 = raw_sx < 0 ? 0 : (raw_sx > max_yx_q8 ? max_yx_q8 : raw_sx);
            uint32_t yx0 = (uint32_t)(sx_q8 >> 8);
            uint32_t yx1 = (yx0 + 1U < y_w) ? (yx0 + 1U) : yx0;
            uint32_t y_fx = (uint32_t)(sx_q8 & 0xFF), y_ix = 256U - y_fx;
            int32_t y_val = (int32_t)((((uint32_t)yr0[yx0] * y_ix + (uint32_t)yr0[yx1] * y_fx) * y_iy +
                                       ((uint32_t)yr1[yx0] * y_ix + (uint32_t)yr1[yx1] * y_fx) * y_fy + 32768U) >> 16);
            if (sharp > 0U && prev_y >= 0 && y_val > y_off + 4) {
                y_val = clamp_i32(y_val + ((clamp_i32(y_val - prev_y, -24, 24) * (int32_t)sharp) >> 9), y_off, 255);
            }
            prev_y = y_val;
            int32_t y_adj = y_val - y_off;
            if (y_adj <= 0) { out_row[dx] = black_px; continue; }
            int32_t cx_q8 = ((raw_sx + 128) >> 1) - 128;
            if (cx_q8 < 0) cx_q8 = 0; else if (cx_q8 > max_cx_q8) cx_q8 = max_cx_q8;
            uint32_t cx0 = (uint32_t)(cx_q8 >> 8);
            uint32_t cx1 = (cx0 + 1U < uv_w) ? (cx0 + 1U) : cx0;
            uint32_t c_fx = (uint32_t)(cx_q8 & 0xFF), c_ix = 256U - c_fx;
            int32_t u_adj = (int32_t)((((uint32_t)ur0[cx0] * c_ix + (uint32_t)ur0[cx1] * c_fx) * c_iy +
                                       ((uint32_t)ur1[cx0] * c_ix + (uint32_t)ur1[cx1] * c_fx) * c_fy + 32768U) >> 16) - 128;
            int32_t v_adj = (int32_t)((((uint32_t)vr0[cx0] * c_ix + (uint32_t)vr0[cx1] * c_fx) * c_iy +
                                       ((uint32_t)vr1[cx0] * c_ix + (uint32_t)vr1[cx1] * c_fx) * c_fy + 32768U) >> 16) - 128;
            int32_t yt = c_y * y_adj + 512;
            out_row[dx] = zdec_pack_px(clamp_u8((yt + k_rv * v_adj) >> 10),
                                       clamp_u8((yt - k_gu * u_adj - k_gv * v_adj) >> 10),
                                       clamp_u8((yt + k_bu * u_adj) >> 10), fmt);
        }
    }
    return 0;
}

int zdec_nv12_to_xrgb_pro(const struct zdec_nv12_frame *src,
                          uint32_t *dst_fb, uint32_t dst_stride_px,
                          uint16_t panel_h,
                          uint16_t dst_x, uint16_t dst_y,
                          uint16_t dst_w, uint16_t dst_h,
                          const struct zdec_video_opts *opts) {
    if (!src || !src->y || !src->uv || !dst_fb)
        return -1;
    if (!src->width || !src->height || !dst_w || !dst_h)
        return -1;
    if (dst_stride_px < (uint32_t)dst_x + (uint32_t)dst_w)
        return -1;
    if (panel_h > 0U && panel_h < (uint32_t)dst_y + (uint32_t)dst_h)
        return -1;
    uint32_t uv_w = (uint32_t)(src->width + 1U) >> 1;
    uint32_t uv_h = (uint32_t)(src->height + 1U) >> 1;
    if (src->y_stride < src->width || src->uv_stride < uv_w * 2U)
        return -1;

    struct zdec_video_opts o;
    if (opts) {
        o = *opts;
    } else {
        o.color_matrix = ZDEC_COLOR_BT709;
        o.color_range = ZDEC_RANGE_LIMITED;
        o.chroma_order = ZDEC_CHROMA_I420;
        o.out_fmt = ZDEC_FMT_XRGB8888;
        o.sat_q8 = 256U;
        o.sharpen_q8 = 32U;
        o.clear_bars = 1U;
    }

    uint32_t u_off = (o.chroma_order == ZDEC_CHROMA_YV12) ? 1U : 0U; /* NV21 vs NV12 */
    uint32_t v_off = 1U - u_off;
    int32_t c_y, c_rv, c_gu, c_gv, c_bu;
    zdec_get_matrix(o.color_matrix, o.color_range, &c_y, &c_rv, &c_gu, &c_gv, &c_bu);
    int32_t y_off = (o.color_range == ZDEC_RANGE_FULL) ? 0 : 16;

    if (o.clear_bars && panel_h > 0U)
        zdec_clear_letterbox(dst_fb, dst_stride_px, panel_h, dst_x, dst_y, dst_w, dst_h,
                             zdec_pack_px(0U, 0U, 0U, o.out_fmt));

    /* Hoisted Q16 pixel-center steppers + pre-baked sat matrix + cached NV12 chroma cols! */
    const int64_t step_x_q16 = ((int64_t)src->width << 16) / (int64_t)dst_w;
    const int64_t step_y_q16 = ((int64_t)src->height << 16) / (int64_t)dst_h;
    const int64_t start_x_q16 = (step_x_q16 >> 1) - 32768;
    const int64_t start_y_q16 = (step_y_q16 >> 1) - 32768;
    const int32_t max_yx_q8 = ((int32_t)src->width - 1) << 8;
    const int32_t max_yy_q8 = ((int32_t)src->height - 1) << 8;
    const int32_t max_cx_q8 = ((int32_t)uv_w - 1) << 8;
    const int32_t max_cy_q8 = ((int32_t)uv_h - 1) << 8;
    const uint32_t black_px = zdec_pack_px(0U, 0U, 0U, o.out_fmt);
    const uint32_t y_w = src->width;
    const uint32_t y_h = src->height;
    const uint32_t y_str = src->y_stride;
    const uint32_t uv_str = src->uv_stride;
    const int32_t sat = (int32_t)o.sat_q8;
    const uint8_t sharp = o.sharpen_q8;
    const uint8_t fmt = o.out_fmt;

    const int32_t k_rv = (c_rv * sat) >> 8;
    const int32_t k_gu = (c_gu * sat) >> 8;
    const int32_t k_gv = (c_gv * sat) >> 8;
    const int32_t k_bu = (c_bu * sat) >> 8;

    uint16_t int_start = dst_w;
    uint16_t int_end = 0U;
    if (y_w >= 2U && uv_w >= 2U) {
        int64_t sx_scan = start_x_q16;
        for (uint16_t dx = 0U; dx < dst_w; ++dx, sx_scan += step_x_q16) {
            int32_t rsx = (int32_t)(sx_scan >> 8);
            int32_t rcx = ((rsx + 128) >> 1) - 128;
            if (rsx >= 0 && rsx < max_yx_q8 && rcx >= 0 && rcx < max_cx_q8) {
                if (int_start == dst_w) int_start = dx;
                int_end = (uint16_t)(dx + 1U);
            }
        }
    }

    int64_t sy_acc_q16 = start_y_q16;
    for (uint16_t dy = 0U; dy < dst_h; ++dy, sy_acc_q16 += step_y_q16) {
        int32_t raw_sy = (int32_t)(sy_acc_q16 >> 8);
        int32_t sy_q8 = raw_sy;
        if (sy_q8 < 0) sy_q8 = 0;
        else if (sy_q8 > max_yy_q8) sy_q8 = max_yy_q8;
        int32_t cy_q8 = ((raw_sy + 128) >> 1) - 128;
        if (cy_q8 < 0) cy_q8 = 0;
        else if (cy_q8 > max_cy_q8) cy_q8 = max_cy_q8;

        const uint32_t yy0 = (uint32_t)(sy_q8 >> 8);
        const uint32_t yy1 = (yy0 + 1U < y_h) ? (yy0 + 1U) : yy0;
        const uint32_t y_fy = (uint32_t)(sy_q8 & 0xFF);
        const uint32_t y_iy = 256U - y_fy;
        const uint8_t *yr0 = src->y + yy0 * y_str;
        const uint8_t *yr1 = src->y + yy1 * y_str;

        const uint32_t cy0 = (uint32_t)(cy_q8 >> 8);
        const uint32_t cy1 = (cy0 + 1U < uv_h) ? (cy0 + 1U) : cy0;
        const uint32_t c_fy = (uint32_t)(cy_q8 & 0xFF);
        const uint32_t c_iy = 256U - c_fy;
        const uint8_t *uvr0 = src->uv + cy0 * uv_str;
        const uint8_t *uvr1 = src->uv + cy1 * uv_str;

        uint32_t *out_row = dst_fb + ((uint32_t)dst_y + dy) * dst_stride_px + dst_x;
        int32_t prev_y = -1;
        int64_t sx_acc_q16 = start_x_q16;

        for (uint16_t dx = 0U; dx < int_start; ++dx, sx_acc_q16 += step_x_q16) {
            int32_t raw_sx = (int32_t)(sx_acc_q16 >> 8);
            int32_t sx_q8 = raw_sx < 0 ? 0 : (raw_sx > max_yx_q8 ? max_yx_q8 : raw_sx);
            uint32_t yx0 = (uint32_t)(sx_q8 >> 8);
            uint32_t yx1 = (yx0 + 1U < y_w) ? (yx0 + 1U) : yx0;
            uint32_t y_fx = (uint32_t)(sx_q8 & 0xFF), y_ix = 256U - y_fx;
            int32_t y_val = (int32_t)((((uint32_t)yr0[yx0] * y_ix + (uint32_t)yr0[yx1] * y_fx) * y_iy +
                                       ((uint32_t)yr1[yx0] * y_ix + (uint32_t)yr1[yx1] * y_fx) * y_fy + 32768U) >> 16);
            if (sharp > 0U && prev_y >= 0 && y_val > y_off + 4) {
                y_val = clamp_i32(y_val + ((clamp_i32(y_val - prev_y, -24, 24) * (int32_t)sharp) >> 9), y_off, 255);
            }
            prev_y = y_val;
            int32_t y_adj = y_val - y_off;
            if (y_adj <= 0) { out_row[dx] = black_px; continue; }
            int32_t cx_q8 = ((raw_sx + 128) >> 1) - 128;
            if (cx_q8 < 0) cx_q8 = 0; else if (cx_q8 > max_cx_q8) cx_q8 = max_cx_q8;
            uint32_t cx0 = (uint32_t)(cx_q8 >> 8) * 2U;
            uint32_t cx1 = ((uint32_t)(cx_q8 >> 8) + 1U < uv_w) ? (cx0 + 2U) : cx0;
            uint32_t c_fx = (uint32_t)(cx_q8 & 0xFF), c_ix = 256U - c_fx;
            int32_t u_adj = (int32_t)((((uint32_t)uvr0[cx0 + u_off] * c_ix + (uint32_t)uvr0[cx1 + u_off] * c_fx) * c_iy +
                                       ((uint32_t)uvr1[cx0 + u_off] * c_ix + (uint32_t)uvr1[cx1 + u_off] * c_fx) * c_fy + 32768U) >> 16) - 128;
            int32_t v_adj = (int32_t)((((uint32_t)uvr0[cx0 + v_off] * c_ix + (uint32_t)uvr0[cx1 + v_off] * c_fx) * c_iy +
                                       ((uint32_t)uvr1[cx0 + v_off] * c_ix + (uint32_t)uvr1[cx1 + v_off] * c_fx) * c_fy + 32768U) >> 16) - 128;
            int32_t yt = c_y * y_adj + 512;
            out_row[dx] = zdec_pack_px(clamp_u8((yt + k_rv * v_adj) >> 10),
                                       clamp_u8((yt - k_gu * u_adj - k_gv * v_adj) >> 10),
                                       clamp_u8((yt + k_bu * u_adj) >> 10), fmt);
        }

        uint32_t last_cx0 = 0xFFFFFFFFU;
        uint32_t u_col0 = 0U, u_col1 = 0U, v_col0 = 0U, v_col1 = 0U;
        for (uint16_t dx = int_start; dx < int_end; ++dx, sx_acc_q16 += step_x_q16) {
            const int32_t raw_sx = (int32_t)(sx_acc_q16 >> 8);
            const uint32_t yx0 = (uint32_t)(raw_sx >> 8);
            const uint32_t y_fx = (uint32_t)(raw_sx & 0xFF);
            const uint32_t y_ix = 256U - y_fx;
            const uint32_t y_top = (uint32_t)yr0[yx0] * y_ix + (uint32_t)yr0[yx0 + 1U] * y_fx;
            const uint32_t y_bot = (uint32_t)yr1[yx0] * y_ix + (uint32_t)yr1[yx0 + 1U] * y_fx;
            int32_t y_val = (int32_t)((y_top * y_iy + y_bot * y_fy + 32768U) >> 16);

            if (sharp > 0U && prev_y >= 0 && y_val > y_off + 4) {
                y_val = clamp_i32(y_val + ((clamp_i32(y_val - prev_y, -24, 24) * (int32_t)sharp) >> 9), y_off, 255);
            }
            prev_y = y_val;

            const int32_t y_adj = y_val - y_off;
            if (y_adj <= 0) { out_row[dx] = black_px; continue; }

            const int32_t cx_q8 = ((raw_sx + 128) >> 1) - 128;
            const uint32_t cx0 = (uint32_t)(cx_q8 >> 8);
            if (cx0 != last_cx0) {
                last_cx0 = cx0;
                const uint32_t off = cx0 * 2U;
                u_col0 = (uint32_t)uvr0[off + u_off]      * c_iy + (uint32_t)uvr1[off + u_off]      * c_fy;
                u_col1 = (uint32_t)uvr0[off + 2U + u_off] * c_iy + (uint32_t)uvr1[off + 2U + u_off] * c_fy;
                v_col0 = (uint32_t)uvr0[off + v_off]      * c_iy + (uint32_t)uvr1[off + v_off]      * c_fy;
                v_col1 = (uint32_t)uvr0[off + 2U + v_off] * c_iy + (uint32_t)uvr1[off + 2U + v_off] * c_fy;
            }
            const uint32_t c_fx = (uint32_t)(cx_q8 & 0xFF);
            const uint32_t c_ix = 256U - c_fx;
            const int32_t u_adj = (int32_t)((u_col0 * c_ix + u_col1 * c_fx + 32768U) >> 16) - 128;
            const int32_t v_adj = (int32_t)((v_col0 * c_ix + v_col1 * c_fx + 32768U) >> 16) - 128;

            const int32_t yt = c_y * y_adj + 512;
            out_row[dx] = zdec_pack_px(clamp_u8((yt + k_rv * v_adj) >> 10),
                                       clamp_u8((yt - k_gu * u_adj - k_gv * v_adj) >> 10),
                                       clamp_u8((yt + k_bu * u_adj) >> 10), fmt);
        }

        for (uint16_t dx = int_end; dx < dst_w; ++dx, sx_acc_q16 += step_x_q16) {
            int32_t raw_sx = (int32_t)(sx_acc_q16 >> 8);
            int32_t sx_q8 = raw_sx < 0 ? 0 : (raw_sx > max_yx_q8 ? max_yx_q8 : raw_sx);
            uint32_t yx0 = (uint32_t)(sx_q8 >> 8);
            uint32_t yx1 = (yx0 + 1U < y_w) ? (yx0 + 1U) : yx0;
            uint32_t y_fx = (uint32_t)(sx_q8 & 0xFF), y_ix = 256U - y_fx;
            int32_t y_val = (int32_t)((((uint32_t)yr0[yx0] * y_ix + (uint32_t)yr0[yx1] * y_fx) * y_iy +
                                       ((uint32_t)yr1[yx0] * y_ix + (uint32_t)yr1[yx1] * y_fx) * y_fy + 32768U) >> 16);
            if (sharp > 0U && prev_y >= 0 && y_val > y_off + 4) {
                y_val = clamp_i32(y_val + ((clamp_i32(y_val - prev_y, -24, 24) * (int32_t)sharp) >> 9), y_off, 255);
            }
            prev_y = y_val;
            int32_t y_adj = y_val - y_off;
            if (y_adj <= 0) { out_row[dx] = black_px; continue; }
            int32_t cx_q8 = ((raw_sx + 128) >> 1) - 128;
            if (cx_q8 < 0) cx_q8 = 0; else if (cx_q8 > max_cx_q8) cx_q8 = max_cx_q8;
            uint32_t cx0 = (uint32_t)(cx_q8 >> 8) * 2U;
            uint32_t cx1 = ((uint32_t)(cx_q8 >> 8) + 1U < uv_w) ? (cx0 + 2U) : cx0;
            uint32_t c_fx = (uint32_t)(cx_q8 & 0xFF), c_ix = 256U - c_fx;
            int32_t u_adj = (int32_t)((((uint32_t)uvr0[cx0 + u_off] * c_ix + (uint32_t)uvr0[cx1 + u_off] * c_fx) * c_iy +
                                       ((uint32_t)uvr1[cx0 + u_off] * c_ix + (uint32_t)uvr1[cx1 + u_off] * c_fx) * c_fy + 32768U) >> 16) - 128;
            int32_t v_adj = (int32_t)((((uint32_t)uvr0[cx0 + v_off] * c_ix + (uint32_t)uvr0[cx1 + v_off] * c_fx) * c_iy +
                                       ((uint32_t)uvr1[cx0 + v_off] * c_ix + (uint32_t)uvr1[cx1 + v_off] * c_fx) * c_fy + 32768U) >> 16) - 128;
            int32_t yt = c_y * y_adj + 512;
            out_row[dx] = zdec_pack_px(clamp_u8((yt + k_rv * v_adj) >> 10),
                                       clamp_u8((yt - k_gu * u_adj - k_gv * v_adj) >> 10),
                                       clamp_u8((yt + k_bu * u_adj) >> 10), fmt);
        }
    }
    return 0;
}

int zdec_yuv420_to_xrgb_scaled(const struct zdec_yuv420_frame *src,
                               uint32_t *dst_fb, uint32_t dst_stride_px,
                               uint16_t dst_x, uint16_t dst_y,
                               uint16_t dst_w, uint16_t dst_h,
                               uint8_t color_matrix, uint8_t sharpen_q8) {
    struct zdec_video_opts o;
    o.color_matrix = color_matrix;
    o.color_range = ZDEC_RANGE_LIMITED;
    o.chroma_order = ZDEC_CHROMA_I420;
    o.out_fmt = ZDEC_FMT_XRGB_ZERO; /* preserves legacy 0x00RRGGBB contract */
    o.sat_q8 = 256U;
    o.sharpen_q8 = sharpen_q8;
    o.clear_bars = 0U;
    return zdec_yuv420_to_xrgb_pro(src, dst_fb, dst_stride_px, 0U,
                                   dst_x, dst_y, dst_w, dst_h, &o);
}

/* --- 6. Fast SAD, static-frame skip, stride copy --- */

uint32_t zdec_sad_8x8(const uint8_t *a, uint32_t stride_a,
                      const uint8_t *b, uint32_t stride_b) {
    if (!a || !b)
        return 0U;
    uint32_t sad = 0U;
    for (uint32_t r = 0U; r < 8U; ++r) {
        const uint8_t *ra = a + r * stride_a;
        const uint8_t *rb = b + r * stride_b;
        for (uint32_t c = 0U; c < 8U; ++c)
            sad += (uint32_t)abs_i32((int32_t)ra[c] - (int32_t)rb[c]);
    }
    return sad;
}

int zdec_y_frame_is_static(const uint8_t *prev_y, const uint8_t *cur_y,
                           uint16_t width, uint16_t height, uint32_t stride,
                           uint32_t avg_diff_thresh) {
    if (!prev_y || !cur_y || !width || !height || stride < width)
        return 0;
    uint32_t step_x = width >= 16U ? (uint32_t)(width / 16U) : 1U;
    uint32_t step_y = height >= 16U ? (uint32_t)(height / 16U) : 1U;
    uint64_t diff_sum = 0ULL;
    uint32_t samples = 0U;
    for (uint32_t y = 0U; y < height; y += step_y) {
        const uint8_t *pr = prev_y + y * stride;
        const uint8_t *cr = cur_y + y * stride;
        for (uint32_t x = 0U; x < width; x += step_x) {
            diff_sum += (uint64_t)abs_i32((int32_t)pr[x] - (int32_t)cr[x]);
            samples++;
        }
    }
    if (!samples)
        return 0;
    return (diff_sum / (uint64_t)samples) <= (uint64_t)avg_diff_thresh ? 1 : 0;
}

void zdec_copy_stride_rows(uint8_t *dst, uint32_t dst_stride,
                           const uint8_t *src, uint32_t src_stride,
                           uint32_t row_bytes, uint32_t rows) {
    if (!dst || !src || !row_bytes || !rows)
        return;
    for (uint32_t r = 0U; r < rows; ++r) {
        uint8_t *d = dst + r * dst_stride;
        const uint8_t *s = src + r * src_stride;
        for (uint32_t i = 0U; i < row_bytes; ++i)
            d[i] = s[i];
    }
}

/* --- 7. H.264 vertical 4-pixel luma edge deblocking filter --- */

void zdec_deblock_edge_v4(uint8_t *edge, uint32_t stride,
                          uint8_t alpha, uint8_t beta, uint8_t strong) {
    if (!edge)
        return;
    for (uint32_t r = 0U; r < 4U; ++r) {
        uint8_t *q = edge + r * stride;
        int32_t p2 = q[-3], p1 = q[-2], p0 = q[-1];
        int32_t q0 = q[0],  q1 = q[1],  q2 = q[2];
        if (abs_i32(p0 - q0) >= (int32_t)alpha ||
            abs_i32(p1 - p0) >= (int32_t)beta ||
            abs_i32(q1 - q0) >= (int32_t)beta)
            continue;
        if (strong) {
            q[-2] = clamp_u8((p2 + p1 + p0 + q0 + 2) >> 2);
            q[-1] = clamp_u8((p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3);
            q[0]  = clamp_u8((p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3);
            q[1]  = clamp_u8((p0 + q0 + q1 + q2 + 2) >> 2);
        } else {
            int32_t delta = clamp_i32(((q0 - p0) * 4 + (p1 - q1) + 4) >> 3, -2, 2);
            q[-1] = clamp_u8(p0 + delta);
            q[0]  = clamp_u8(q0 - delta);
        }
    }
}

void zdec_deblock_edge_h4(uint8_t *edge, uint32_t stride,
                          uint8_t alpha, uint8_t beta, uint8_t strong) {
    if (!edge || !stride)
        return;
    int32_t s = (int32_t)stride;
    for (int32_t c = 0; c < 4; ++c) {
        int32_t p2 = edge[c - 3 * s];
        int32_t p1 = edge[c - 2 * s];
        int32_t p0 = edge[c - 1 * s];
        int32_t q0 = edge[c];
        int32_t q1 = edge[c + 1 * s];
        int32_t q2 = edge[c + 2 * s];
        if (abs_i32(p0 - q0) >= (int32_t)alpha ||
            abs_i32(p1 - p0) >= (int32_t)beta ||
            abs_i32(q1 - q0) >= (int32_t)beta)
            continue;
        if (strong) {
            edge[c - 2 * s] = clamp_u8((p2 + p1 + p0 + q0 + 2) >> 2);
            edge[c - 1 * s] = clamp_u8((p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3);
            edge[c]         = clamp_u8((p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3);
            edge[c + 1 * s] = clamp_u8((p0 + q0 + q1 + q2 + 2) >> 2);
        } else {
            int32_t delta = clamp_i32(((q0 - p0) * 4 + (p1 - q1) + 4) >> 3, -2, 2);
            edge[c - 1 * s] = clamp_u8(p0 + delta);
            edge[c]         = clamp_u8(q0 - delta);
        }
    }
}

/* --- 8. Real H.264 PPS RBSP parser --- */

int zdec_parse_pps_rbsp(const uint8_t *rbsp, uint32_t rbsp_len,
                        struct zdec_pps_info *out) {
    if (!rbsp || !out || rbsp_len < 1U)
        return -1;
    struct zdec_bitreader br;
    zdec_br_init(&br, rbsp, rbsp_len);

    uint32_t pps_id = zdec_br_read_ue(&br);
    uint32_t sps_id = zdec_br_read_ue(&br);
    uint32_t cabac = zdec_br_read_bits(&br, 1U);
    (void)zdec_br_read_bits(&br, 1U); /* bottom_field_pic_order_in_frame_present */
    uint32_t num_slice_groups = zdec_br_read_ue(&br) + 1U;
    if (num_slice_groups != 1U)
        return -1; /* FMO rare on YouTube/modern H.264; fail closed */
    (void)zdec_br_read_ue(&br); /* num_ref_idx_l0_default_active_minus1 */
    (void)zdec_br_read_ue(&br); /* num_ref_idx_l1_default_active_minus1 */
    (void)zdec_br_read_bits(&br, 1U); /* weighted_pred_flag */
    (void)zdec_br_read_bits(&br, 2U); /* weighted_bipred_idc */
    int32_t init_qp = 26 + zdec_br_read_se(&br);
    (void)zdec_br_read_se(&br); /* pic_init_qs_minus26 */
    int32_t chroma_qp = zdec_br_read_se(&br);
    uint32_t deblock_ctrl = zdec_br_read_bits(&br, 1U);
    (void)zdec_br_read_bits(&br, 1U); /* constrained_intra_pred_flag */
    (void)zdec_br_read_bits(&br, 1U); /* redundant_pic_cnt_present_flag */
    uint8_t t8x8 = 0U;
    if (zdec_br_bits_left(&br) >= 1U)
        t8x8 = (uint8_t)zdec_br_read_bits(&br, 1U);
    if (br.error || pps_id > 255U || sps_id > 31U)
        return -1;

    out->pps_id = (uint8_t)pps_id;
    out->sps_id = (uint8_t)sps_id;
    out->cabac = (uint8_t)cabac;
    out->deblock_ctrl_present = (uint8_t)deblock_ctrl;
    out->pic_init_qp = (int8_t)clamp_i32(init_qp, 0, 51);
    out->chroma_qp_offset = (int8_t)clamp_i32(chroma_qp, -12, 12);
    out->transform_8x8 = t8x8;
    out->reserved = 0U;
    return 0;
}

/* --- 9. H.264 Intra 4x4 spatial prediction --- */

static inline uint8_t avg2_u8(uint8_t a, uint8_t b) {
    return (uint8_t)(((uint32_t)a + (uint32_t)b + 1U) >> 1);
}

static inline uint8_t avg3_u8(uint8_t a, uint8_t b, uint8_t c) {
    return (uint8_t)(((uint32_t)a + 2U * (uint32_t)b + (uint32_t)c + 2U) >> 2);
}

int zdec_intra4x4_pred(uint8_t mode, const uint8_t top[8], const uint8_t left[4],
                       uint8_t top_left, int has_top, int has_left,
                       uint8_t *dst, uint32_t stride) {
    if (!dst || stride < 4U)
        return -1;
    switch (mode) {
    case ZDEC_INTRA4_VERT:
        if (!has_top || !top) return -1;
        for (uint32_t r = 0U; r < 4U; ++r)
            for (uint32_t c = 0U; c < 4U; ++c)
                dst[r * stride + c] = top[c];
        return 0;
    case ZDEC_INTRA4_HORZ:
        if (!has_left || !left) return -1;
        for (uint32_t r = 0U; r < 4U; ++r)
            for (uint32_t c = 0U; c < 4U; ++c)
                dst[r * stride + c] = left[r];
        return 0;
    case ZDEC_INTRA4_DC: {
        uint32_t dc = 128U;
        if (has_top && top && has_left && left) {
            dc = ((uint32_t)top[0] + top[1] + top[2] + top[3] +
                  left[0] + left[1] + left[2] + left[3] + 4U) >> 3;
        } else if (has_top && top) {
            dc = ((uint32_t)top[0] + top[1] + top[2] + top[3] + 2U) >> 2;
        } else if (has_left && left) {
            dc = ((uint32_t)left[0] + left[1] + left[2] + left[3] + 2U) >> 2;
        }
        for (uint32_t r = 0U; r < 4U; ++r)
            for (uint32_t c = 0U; c < 4U; ++c)
                dst[r * stride + c] = (uint8_t)dc;
        return 0;
    }
    case ZDEC_INTRA4_DDL:
        if (!has_top || !top) return -1;
        for (uint32_t r = 0U; r < 4U; ++r) {
            for (uint32_t c = 0U; c < 4U; ++c) {
                if (r == 3U && c == 3U) {
                    dst[r * stride + c] = avg3_u8(top[6], top[7], top[7]);
                } else {
                    uint32_t i = r + c;
                    dst[r * stride + c] = avg3_u8(top[i], top[i + 1U], top[i + 2U]);
                }
            }
        }
        return 0;
    case ZDEC_INTRA4_DDR: {
        if (!has_top || !top || !has_left || !left) return -1;
        uint8_t t[9];
        t[0] = left[3]; t[1] = left[2]; t[2] = left[1]; t[3] = left[0];
        t[4] = top_left;
        t[5] = top[0];  t[6] = top[1];  t[7] = top[2];  t[8] = top[3];
        for (uint32_t r = 0U; r < 4U; ++r) {
            for (uint32_t c = 0U; c < 4U; ++c) {
                uint32_t i = 4U + c - r;
                dst[r * stride + c] = avg3_u8(t[i - 1U], t[i], t[i + 1U]);
            }
        }
        return 0;
    }
    case ZDEC_INTRA4_VR: {
        if (!has_top || !top || !has_left || !left) return -1;
        uint8_t M = top_left;
        uint8_t A = top[0], B = top[1], C = top[2], D = top[3];
        uint8_t I = left[0], J = left[1], K = left[2];
        dst[0U * stride + 0U] = avg2_u8(M, A);
        dst[0U * stride + 1U] = avg2_u8(A, B);
        dst[0U * stride + 2U] = avg2_u8(B, C);
        dst[0U * stride + 3U] = avg2_u8(C, D);
        dst[1U * stride + 0U] = avg3_u8(I, M, A);
        dst[1U * stride + 1U] = avg3_u8(M, A, B);
        dst[1U * stride + 2U] = avg3_u8(A, B, C);
        dst[1U * stride + 3U] = avg3_u8(B, C, D);
        dst[2U * stride + 0U] = avg3_u8(J, I, M);
        dst[2U * stride + 1U] = dst[0U * stride + 0U];
        dst[2U * stride + 2U] = dst[0U * stride + 1U];
        dst[2U * stride + 3U] = dst[0U * stride + 2U];
        dst[3U * stride + 0U] = avg3_u8(K, J, I);
        dst[3U * stride + 1U] = dst[1U * stride + 0U];
        dst[3U * stride + 2U] = dst[1U * stride + 1U];
        dst[3U * stride + 3U] = dst[1U * stride + 2U];
        return 0;
    }
    case ZDEC_INTRA4_HD: {
        if (!has_top || !top || !has_left || !left) return -1;
        uint8_t M = top_left;
        uint8_t A = top[0], B = top[1], C = top[2];
        uint8_t I = left[0], J = left[1], K = left[2], L = left[3];
        dst[0U * stride + 0U] = avg2_u8(M, I);
        dst[0U * stride + 1U] = avg3_u8(I, M, A);
        dst[0U * stride + 2U] = avg3_u8(M, A, B);
        dst[0U * stride + 3U] = avg3_u8(A, B, C);
        dst[1U * stride + 0U] = avg2_u8(I, J);
        dst[1U * stride + 1U] = avg3_u8(J, I, M);
        dst[1U * stride + 2U] = dst[0U * stride + 0U];
        dst[1U * stride + 3U] = dst[0U * stride + 1U];
        dst[2U * stride + 0U] = avg2_u8(J, K);
        dst[2U * stride + 1U] = avg3_u8(K, J, I);
        dst[2U * stride + 2U] = dst[1U * stride + 0U];
        dst[2U * stride + 3U] = dst[1U * stride + 1U];
        dst[3U * stride + 0U] = avg2_u8(K, L);
        dst[3U * stride + 1U] = avg3_u8(L, K, J);
        dst[3U * stride + 2U] = dst[2U * stride + 0U];
        dst[3U * stride + 3U] = dst[2U * stride + 1U];
        return 0;
    }
    case ZDEC_INTRA4_VL:
        if (!has_top || !top) return -1;
        for (uint32_t r = 0U; r < 4U; ++r) {
            uint32_t s = r >> 1;
            for (uint32_t c = 0U; c < 4U; ++c) {
                uint32_t i = c + s;
                if ((r & 1U) == 0U)
                    dst[r * stride + c] = avg2_u8(top[i], top[i + 1U]);
                else
                    dst[r * stride + c] = avg3_u8(top[i], top[i + 1U], top[i + 2U]);
            }
        }
        return 0;
    case ZDEC_INTRA4_HU: {
        if (!has_left || !left) return -1;
        uint8_t I = left[0], J = left[1], K = left[2], L = left[3];
        for (uint32_t r = 0U; r < 4U; ++r) {
            for (uint32_t c = 0U; c < 4U; ++c) {
                uint32_t z = c + 2U * r;
                uint8_t v;
                switch (z) {
                case 0U: v = avg2_u8(I, J); break;
                case 1U: v = avg3_u8(I, J, K); break;
                case 2U: v = avg2_u8(J, K); break;
                case 3U: v = avg3_u8(J, K, L); break;
                case 4U: v = avg2_u8(K, L); break;
                case 5U: v = avg3_u8(K, L, L); break;
                default: v = L; break;
                }
                dst[r * stride + c] = v;
            }
        }
        return 0;
    }
    default:
        return -1;
    }
}

/* --- 10. H.264 Chroma 8x8 Intra prediction (DC/HORZ/VERT) --- */

static void fill_4x4(uint8_t *dst, uint32_t stride, uint32_t r0, uint32_t c0, uint8_t v) {
    for (uint32_t r = 0U; r < 4U; ++r)
        for (uint32_t c = 0U; c < 4U; ++c)
            dst[(r0 + r) * stride + (c0 + c)] = v;
}

int zdec_intra_chroma8x8_pred(uint8_t mode, const uint8_t top[8],
                              const uint8_t left[8],
                              int has_top, int has_left,
                              uint8_t *dst, uint32_t stride) {
    if (!dst || stride < 8U)
        return -1;
    switch (mode) {
    case ZDEC_CHROMA8_HORZ:
        if (!has_left || !left) return -1;
        for (uint32_t r = 0U; r < 8U; ++r)
            for (uint32_t c = 0U; c < 8U; ++c)
                dst[r * stride + c] = left[r];
        return 0;
    case ZDEC_CHROMA8_VERT:
        if (!has_top || !top) return -1;
        for (uint32_t r = 0U; r < 8U; ++r)
            for (uint32_t c = 0U; c < 8U; ++c)
                dst[r * stride + c] = top[c];
        return 0;
    case ZDEC_CHROMA8_DC: {
        uint8_t t0 = 0U, t1 = 0U, l0 = 0U, l1 = 0U;
        uint32_t st0 = 0U, st1 = 0U, sl0 = 0U, sl1 = 0U;
        if (has_top && top) {
            st0 = (uint32_t)top[0] + top[1] + top[2] + top[3];
            st1 = (uint32_t)top[4] + top[5] + top[6] + top[7];
            t0 = (uint8_t)((st0 + 2U) >> 2);
            t1 = (uint8_t)((st1 + 2U) >> 2);
        }
        if (has_left && left) {
            sl0 = (uint32_t)left[0] + left[1] + left[2] + left[3];
            sl1 = (uint32_t)left[4] + left[5] + left[6] + left[7];
            l0 = (uint8_t)((sl0 + 2U) >> 2);
            l1 = (uint8_t)((sl1 + 2U) >> 2);
        }
        uint8_t q00 = 128U, q01 = 128U, q10 = 128U, q11 = 128U;
        if (has_top && top && has_left && left) {
            q00 = (uint8_t)((st0 + sl0 + 4U) >> 3);
            q01 = t1;
            q10 = l1;
            q11 = (uint8_t)((st1 + sl1 + 4U) >> 3);
        } else if (has_top && top) {
            q00 = q10 = t0;
            q01 = q11 = t1;
        } else if (has_left && left) {
            q00 = q01 = l0;
            q10 = q11 = l1;
        }
        fill_4x4(dst, stride, 0U, 0U, q00);
        fill_4x4(dst, stride, 0U, 4U, q01);
        fill_4x4(dst, stride, 4U, 0U, q10);
        fill_4x4(dst, stride, 4U, 4U, q11);
        return 0;
    }
    default:
        return -1;
    }
}

/* --- 11. H.264 6-tap half-pel luma interpolation & qpel average --- */

uint8_t zdec_mc_6tap_h(const uint8_t src[6]) {
    if (!src)
        return 0U;
    /* ITU-T H.264 8.4.2.2.1 6-tap filter: [1, -5, 20, 20, -5, 1] (sum=32). */
    int32_t sum = (int32_t)src[0] - 5 * (int32_t)src[1] + 20 * (int32_t)src[2] +
                  20 * (int32_t)src[3] - 5 * (int32_t)src[4] + (int32_t)src[5];
    return clamp_u8((sum + 16) >> 5);
}

uint8_t zdec_mc_6tap_v(const uint8_t *col, uint32_t stride) {
    if (!col || !stride)
        return 0U;
    int32_t sum = (int32_t)col[0U * stride]
                - 5 * (int32_t)col[1U * stride]
                + 20 * (int32_t)col[2U * stride]
                + 20 * (int32_t)col[3U * stride]
                - 5 * (int32_t)col[4U * stride]
                + (int32_t)col[5U * stride];
    return clamp_u8((sum + 16) >> 5);
}

uint8_t zdec_mc_qpel_avg(uint8_t a, uint8_t b) {
    return avg2_u8(a, b);
}
