/* zavc - fixed-capacity H.264/AVC decoder.
 * Real decode: Baseline profile, CAVLC, I + P slices, 4:2:0 8-bit,
 * intra 4x4/16x16/chroma prediction, quarter-pel MC (6-tap), in-loop
 * deblocking, IDR + reference picture management (sliding window).
 * High profile bits supported where they share the CAVLC path
 * (transform_8x8, I_NxN).  CABAC and B slices are rejected strictly
 * (-ZD_ESTATE) - fail closed, no wrong output.
 *
 * Memory: caller owns struct zavc_ctx (contains the DPB; place it in a
 * static/bss pool).  No heap, no globals. */
#ifndef ZEROOS_DESKTOP_ZAVC_H
#define ZEROOS_DESKTOP_ZAVC_H

#include <zeroos/desktop/common.h>

#define ZAVC_MAX_W   1920
#define ZAVC_MAX_H   1088
#define ZAVC_DPB     3   /* decoded picture buffer frames */

struct zavc_frame {
    uint16_t w, h;
    uint8_t *y;              /* stride = ZAVC_MAX_W */
    uint8_t *u, *v;          /* stride = ZAVC_MAX_W / 2 */
    uint8_t keyframe;
};

struct zavc_ctx {
    /* SPS state */
    uint8_t sps_valid;
    uint8_t profile_idc, level_idc;
    uint8_t chroma_format_idc;   /* 1 = 4:2:0 */
    uint8_t log2_max_frame_num;  /* bits = value + 4 */
    uint8_t poc_type;
    uint8_t log2_max_poc_lsb;    /* bits = value + 4 */
    uint8_t max_num_ref_frames;
    uint8_t gaps_allowed;
    uint8_t frame_mbs_only;
    uint8_t mb_adaptive;
    uint8_t direct_8x8;
    uint8_t crop;
    uint16_t width_mbs, height_mbs;
    uint16_t width, height;      /* cropped output dims */
    uint16_t crop_l, crop_r, crop_t, crop_b;

    /* PPS state */
    uint8_t pps_valid;
    uint8_t entropy_coding_mode;
    uint8_t bottom_field_poc;
    uint8_t num_ref_idx_l0, num_ref_idx_l1;
    uint8_t weighted_pred, weighted_bipred;
    int8_t pic_init_qp;
    uint8_t deblock_ctrl;
    uint8_t constrained_intra;
    uint8_t transform_8x8;
    uint8_t redundant_pic;

    /* bitstream */
    uint8_t rbsp[512 * 1024];    /* RBSP of current NAL */
    uint32_t rbsp_len;

    /* slice state */
    uint8_t slice_type;          /* 2,7 = I; 0,5 = P */
    uint8_t nal_ref_idc;
    uint8_t nal_type;
    uint32_t frame_num;
    uint32_t poc_lsb;
    int32_t poc;
    uint8_t idr;
    uint32_t idr_pic_id;
    uint8_t field_pic, bottom_field;
    uint32_t first_mb;
    int8_t slice_qp;
    uint8_t disable_deblock;
    int8_t alpha_c0, beta;

    /* decode position */
    uint32_t mb_x, mb_y;
    int16_t mv_x[ZAVC_MAX_W / 4][ZAVC_MAX_H / 4];
    int16_t mv_y[ZAVC_MAX_W / 4][ZAVC_MAX_H / 4];
    uint8_t ref_idx[ZAVC_MAX_W / 16][ZAVC_MAX_H / 16];
    uint8_t mb_type_map[ZAVC_MAX_W / 16][ZAVC_MAX_H / 16]; /* 0=inter 1=intra
                                                            2=I16 255=none */
    uint8_t nnz[ZAVC_MAX_W / 16][ZAVC_MAX_H / 16][24]; /* 16 luma + 8 chroma */
    uint8_t qp_map[ZAVC_MAX_W / 16][ZAVC_MAX_H / 16];
    uint8_t i4_mode[ZAVC_MAX_W / 4][ZAVC_MAX_H / 4];
    uint8_t qp_y;

    /* DPB */
    struct zavc_frame dpb[ZAVC_DPB];
    uint8_t dpb_used[ZAVC_DPB];
    uint32_t dpb_poc[ZAVC_DPB];
    uint32_t dpb_frame_num[ZAVC_DPB];
    uint8_t dpb_is_ref[ZAVC_DPB];
    uint32_t mbs_decoded;
    uint8_t dpb_ready;
    uint8_t no_output;
    int dpb_cur;                 /* frame being decoded (-1 none) */
    int dpb_ref0;                /* default P reference */

    /* frame storage: Y + 4:2:0 chroma per DPB slot */
    uint8_t pixels[ZAVC_DPB][ZAVC_MAX_W * ZAVC_MAX_H * 3 / 2];
};

/* Lifecycle.  0 / -ZD_EINVAL. */
int zavc_init(struct zavc_ctx *c);

/* Decode one NAL unit (with or without 00 00 01 start code / EBSP
 * emulation bytes - both accepted).  Returns:
 *   1  -> a frame completed (call zavc_frame)
 *   0  -> consumed (parameter set / non-VCL / no output)
 *  -ZD_* -> fail closed. */
int zavc_decode_nal(struct zavc_ctx *c, const uint8_t *nal, uint32_t len);

/* Newest completed frame.  0 / -ZD_ENOENT. */
int zavc_frame(struct zavc_ctx *c, struct zavc_frame *out);

#endif /* ZEROOS_DESKTOP_ZAVC_H */
