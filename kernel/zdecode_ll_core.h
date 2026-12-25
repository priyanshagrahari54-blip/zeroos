#ifndef ZEROOS_ZDECODE_LL_CORE_H
#define ZEROOS_ZDECODE_LL_CORE_H

#include "types.h"

/*
 * ZeroOS Low-Level Video Decoder & Fused Blitter Acceleration Core (zdecode_ll).
 *
 * Designed to complement userspace zdemux/zavc (PR #104) with zero duplication:
 * freestanding, -mgeneral-regs-only, pure integer, zero heap, zero FP/SIMD.
 *
 * Components:
 *  1) Zero-copy Annex-B & AVCC length-prefix NAL scanner + EBSP->RBSP stripper.
 *  2) Bounds-checked bitstream reader with Exp-Golomb ue(v) / se(v).
 *  3) Real H.264 SPS (nal_type=7) header extractor (profile, level, cropped WxH).
 *  4) Exact integer H.264 4x4 inverse transform (IDCT, shift/add only) + add.
 *  5) Fused single-pass YUV420 -> XRGB8888 (BT.601/BT.709) + 16.16 scaler +
 *     CAS-lite horizontal edge sharpening (zero intermediate RGB buffer!).
 *  6) Sparse Y-plane static-frame detector (SAD) + stride-aware row blitter.
 *  7) Pure-integer 4-pixel H.264 vertical luma deblocking filter edge.
 */

#define ZDEC_COLOR_BT601 0U
#define ZDEC_COLOR_BT709 1U

/* Color range, chroma layout, and pixel output packing flags. */
#define ZDEC_RANGE_LIMITED  0U /* TV/Video 16..235 (standard MP4/H.264) */
#define ZDEC_RANGE_FULL     1U /* PC/JPEG  0..255  (phone/screen-rec/web) */

#define ZDEC_CHROMA_I420    0U /* Planar Y, U, V */
#define ZDEC_CHROMA_YV12    1U /* Planar Y, V, U (auto-swaps U<->V) */

#define ZDEC_FMT_XRGB_ZERO  0U /* 0x00RRGGBB (legacy ZeroOS FB) */
#define ZDEC_FMT_XRGB8888   1U /* 0xFFRRGGBB (alpha-opaque safe black) */
#define ZDEC_FMT_BGRX8888   2U /* 0xFFBBGGRR (BGR panel byte order) */

struct zdec_video_opts {
    uint8_t color_matrix; /* ZDEC_COLOR_BT601 / ZDEC_COLOR_BT709 */
    uint8_t color_range;  /* ZDEC_RANGE_LIMITED / ZDEC_RANGE_FULL */
    uint8_t chroma_order; /* ZDEC_CHROMA_I420 / ZDEC_CHROMA_YV12 */
    uint8_t out_fmt;      /* ZDEC_FMT_XRGB_ZERO / XRGB8888 / BGRX8888 */
    uint16_t sat_q8;      /* 256 = neutral, 288 = vivid, 0 = mono */
    uint8_t sharpen_q8;   /* 0..128 safe clamped CAS-lite luma edge boost */
    uint8_t clear_bars;   /* 1 = fill dst panel margins w/ pure black */
};

struct zdec_nv12_frame {
    const uint8_t *y;
    const uint8_t *uv;    /* Interleaved U0,V0,U1,V1... */
    uint32_t y_stride;
    uint32_t uv_stride;
    uint16_t width;
    uint16_t height;
};

struct zdec_bitreader {
    const uint8_t *data;
    uint32_t size;
    uint32_t bit_pos;
    uint8_t error;
    uint8_t reserved[3];
};

struct zdec_sps_info {
    uint8_t profile_idc;
    uint8_t level_idc;
    uint8_t chroma_format_idc;
    uint8_t frame_mbs_only;
    uint16_t width;
    uint16_t height;
    uint16_t width_mbs;
    uint16_t height_mbs;
};

struct zdec_yuv420_frame {
    const uint8_t *y;
    const uint8_t *u;
    const uint8_t *v;
    uint32_t y_stride;
    uint32_t uv_stride;
    uint16_t width;
    uint16_t height;
};

/* 1. NAL framing & emulation prevention. */
int zdec_find_annexb_nal(const uint8_t *buf, uint32_t len, uint32_t offset,
                         uint32_t *nal_start_out, uint32_t *nal_len_out);
int zdec_avcc_next_nal(const uint8_t *buf, uint32_t len, uint32_t *pos_io,
                       uint8_t length_size,
                       const uint8_t **nal_out, uint32_t *nal_len_out);
int zdec_ebsp_to_rbsp(const uint8_t *src, uint32_t src_len,
                      uint8_t *dst, uint32_t dst_cap, uint32_t *out_len);

/* 2. Bounds-checked bitstream & Exp-Golomb reader. */
void zdec_br_init(struct zdec_bitreader *br, const uint8_t *data, uint32_t size);
uint32_t zdec_br_bits_left(const struct zdec_bitreader *br);
uint32_t zdec_br_read_bits(struct zdec_bitreader *br, uint8_t count);
uint32_t zdec_br_read_ue(struct zdec_bitreader *br);
int32_t zdec_br_read_se(struct zdec_bitreader *br);

/* 3. Real H.264 SPS RBSP header parser (excludes NAL header byte). */
int zdec_parse_sps_rbsp(const uint8_t *rbsp, uint32_t rbsp_len,
                        struct zdec_sps_info *out);

/* 4. Exact ITU-T H.264 4x4 integer IDCT + saturate-add into 8-bit plane. */
void zdec_h264_idct4x4_add(uint8_t *dst, uint32_t stride,
                           const int16_t coeffs[16]);

/* 5. Fused single-pass YUV420 -> XRGB8888 + smooth bilinear scaler + safe blacks. */
int zdec_yuv420_to_xrgb_scaled(const struct zdec_yuv420_frame *src,
                               uint32_t *dst_fb, uint32_t dst_stride_px,
                               uint16_t dst_x, uint16_t dst_y,
                               uint16_t dst_w, uint16_t dst_h,
                               uint8_t color_matrix, uint8_t sharpen_q8);

/* 5b. Full movie-grade bilinear YUV420 (I420/YV12) & NV12 -> XRGB/BGRX converter.
 * Fixes black->white wrap/alpha, washed-out colors (BT.601/709 + full/limited +
 * chroma swap + sat boost), and blocky tearing on stretched playback. */
int zdec_yuv420_to_xrgb_pro(const struct zdec_yuv420_frame *src,
                            uint32_t *dst_fb, uint32_t dst_stride_px,
                            uint16_t panel_h,
                            uint16_t dst_x, uint16_t dst_y,
                            uint16_t dst_w, uint16_t dst_h,
                            const struct zdec_video_opts *opts);
int zdec_nv12_to_xrgb_pro(const struct zdec_nv12_frame *src,
                          uint32_t *dst_fb, uint32_t dst_stride_px,
                          uint16_t panel_h,
                          uint16_t dst_x, uint16_t dst_y,
                          uint16_t dst_w, uint16_t dst_h,
                          const struct zdec_video_opts *opts);

/* 6. Fast block SAD, sparse static-frame skip & stride-aware row copy. */
uint32_t zdec_sad_8x8(const uint8_t *a, uint32_t stride_a,
                      const uint8_t *b, uint32_t stride_b);
int zdec_y_frame_is_static(const uint8_t *prev_y, const uint8_t *cur_y,
                           uint16_t width, uint16_t height, uint32_t stride,
                           uint32_t avg_diff_thresh);
void zdec_copy_stride_rows(uint8_t *dst, uint32_t dst_stride,
                           const uint8_t *src, uint32_t src_stride,
                           uint32_t row_bytes, uint32_t rows);

/* 7. Pure-integer 4-pixel H.264 vertical & horizontal luma deblocking edges. */
void zdec_deblock_edge_v4(uint8_t *edge, uint32_t stride,
                          uint8_t alpha, uint8_t beta, uint8_t strong);
void zdec_deblock_edge_h4(uint8_t *edge, uint32_t stride,
                          uint8_t alpha, uint8_t beta, uint8_t strong);

/* 8. H.264 PPS RBSP header parser (excludes NAL header byte). */
struct zdec_pps_info {
    uint8_t pps_id;
    uint8_t sps_id;
    uint8_t cabac;               /* 0 = CAVLC, 1 = CABAC */
    uint8_t deblock_ctrl_present;
    int8_t pic_init_qp;          /* 26 + pic_init_qp_minus26 */
    int8_t chroma_qp_offset;
    uint8_t transform_8x8;
    uint8_t reserved;
};
int zdec_parse_pps_rbsp(const uint8_t *rbsp, uint32_t rbsp_len,
                        struct zdec_pps_info *out);

/* 9. H.264 Intra 4x4 spatial prediction modes (all 9 ITU-T H.264 8.3.1.2 modes). */
#define ZDEC_INTRA4_VERT 0U
#define ZDEC_INTRA4_HORZ 1U
#define ZDEC_INTRA4_DC   2U
#define ZDEC_INTRA4_DDL  3U
#define ZDEC_INTRA4_DDR  4U
#define ZDEC_INTRA4_VR   5U
#define ZDEC_INTRA4_HD   6U
#define ZDEC_INTRA4_VL   7U
#define ZDEC_INTRA4_HU   8U
int zdec_intra4x4_pred(uint8_t mode, const uint8_t top[8], const uint8_t left[4],
                       uint8_t top_left, int has_top, int has_left,
                       uint8_t *dst, uint32_t stride);

/* 10. H.264 Chroma 8x8 Intra prediction (DC/HORZ/VERT, ITU-T H.264 8.3.4). */
#define ZDEC_CHROMA8_DC   0U
#define ZDEC_CHROMA8_HORZ 1U
#define ZDEC_CHROMA8_VERT 2U
int zdec_intra_chroma8x8_pred(uint8_t mode, const uint8_t top[8],
                              const uint8_t left[8],
                              int has_top, int has_left,
                              uint8_t *dst, uint32_t stride);

/* 11. H.264 half-pel 6-tap luma interpolation & quarter-pel average. */
uint8_t zdec_mc_6tap_h(const uint8_t src[6]);
uint8_t zdec_mc_6tap_v(const uint8_t *col, uint32_t stride);
uint8_t zdec_mc_qpel_avg(uint8_t a, uint8_t b);

#endif
