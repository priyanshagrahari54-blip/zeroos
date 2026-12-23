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

/* --- 5. Fused YUV420 -> XRGB8888 + 16.16 scaler + CAS-lite sharpen --- */

int zdec_yuv420_to_xrgb_scaled(const struct zdec_yuv420_frame *src,
                               uint32_t *dst_fb, uint32_t dst_stride_px,
                               uint16_t dst_x, uint16_t dst_y,
                               uint16_t dst_w, uint16_t dst_h,
                               uint8_t color_matrix, uint8_t sharpen_q8) {
    if (!src || !src->y || !src->u || !src->v || !dst_fb)
        return -1;
    if (!src->width || !src->height || !dst_w || !dst_h)
        return -1;
    if (dst_stride_px < (uint32_t)dst_x + (uint32_t)dst_w)
        return -1;

    /* Fixed-point (>> 10) BT.601 vs BT.709 (YouTube HD) conversion constants. */
    const int32_t c_y  = 1192; /* 298 * 4 (1.164 * 1024) */
    const int32_t c_rv = (color_matrix == ZDEC_COLOR_BT709) ? 1836 : 1634;
    const int32_t c_gu = (color_matrix == ZDEC_COLOR_BT709) ?  218 :  400;
    const int32_t c_gv = (color_matrix == ZDEC_COLOR_BT709) ?  546 :  833;
    const int32_t c_bu = (color_matrix == ZDEC_COLOR_BT709) ? 2166 : 2066;

    uint32_t step_x_q16 = (uint32_t)(((uint64_t)src->width << 16) / (uint64_t)dst_w);
    uint32_t step_y_q16 = (uint32_t)(((uint64_t)src->height << 16) / (uint64_t)dst_h);
    uint32_t src_y_q16 = 0U;

    for (uint16_t dy = 0U; dy < dst_h; ++dy) {
        uint32_t sy = src_y_q16 >> 16;
        if (sy >= src->height) sy = src->height - 1U;
        const uint8_t *y_row = src->y + sy * src->y_stride;
        const uint8_t *u_row = src->u + (sy >> 1) * src->uv_stride;
        const uint8_t *v_row = src->v + (sy >> 1) * src->uv_stride;
        uint32_t *out_row = dst_fb + ((uint32_t)dst_y + dy) * dst_stride_px + dst_x;
        uint32_t src_x_q16 = 0U;

        for (uint16_t dx = 0U; dx < dst_w; ++dx) {
            uint32_t sx = src_x_q16 >> 16;
            if (sx >= src->width) sx = src->width - 1U;
            int32_t y_val = (int32_t)y_row[sx];
            if (sharpen_q8 > 0U && sx > 0U && sx + 1U < src->width) {
                int32_t edge = (y_val * 2) - (int32_t)y_row[sx - 1U] -
                               (int32_t)y_row[sx + 1U];
                y_val = clamp_i32(y_val + ((edge * (int32_t)sharpen_q8) >> 9), 0, 255);
            }
            int32_t y_adj = y_val - 16;
            if (y_adj < 0) y_adj = 0;
            int32_t u_adj = (int32_t)u_row[sx >> 1] - 128;
            int32_t v_adj = (int32_t)v_row[sx >> 1] - 128;

            int32_t y_term = c_y * y_adj;
            uint32_t r = clamp_u8((y_term + c_rv * v_adj) >> 10);
            uint32_t g = clamp_u8((y_term - c_gu * u_adj - c_gv * v_adj) >> 10);
            uint32_t b = clamp_u8((y_term + c_bu * u_adj) >> 10);
            out_row[dx] = (r << 16) | (g << 8) | b;
            src_x_q16 += step_x_q16;
        }
        src_y_q16 += step_y_q16;
    }
    return 0;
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
