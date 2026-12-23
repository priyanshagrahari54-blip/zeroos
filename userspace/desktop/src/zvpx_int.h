/* zvpx_int.h - internal types for the VP8 decoder (zvpx.c + zvpx_dsp.c).
 * Struct/enum/function names follow libvpx (vp8/) so the ported algorithm
 * bodies stay verbatim; BSD-3-Clause, (c) The WebM Project authors.
 * Not installed; not for direct use outside zvpx_*.c. */
#ifndef ZVPX_INT_H
#define ZVPX_INT_H

#include <zeroos/desktop/zvpx.h>

/* ---------- small shared typedefs (also in zvpx_tables.h; C11 allows
 * identical redefinition) ---------- */
typedef uint8_t vp8_prob;
typedef int8_t vp8_tree_index;
typedef struct vp8_token_struct { int value; int Len; } vp8_token;
typedef struct vp8_extra_bit_struct {
  const vp8_tree_index *tree;
  const vp8_prob *prob;
  int len;
  int base_val;
} vp8_extra_bit_struct;
typedef int vp8_mbsplit[16];

/* ---------- bool decoder (vp8/decoder/dboolhuff.h) ---------- */
typedef size_t VP8_BD_VALUE;
#define VP8_BD_VALUE_SIZE ((int)sizeof(VP8_BD_VALUE) * 8)
#define VP8_LOTS_OF_BITS (0x40000000)

typedef struct {
  const unsigned char *user_buffer_end;
  const unsigned char *user_buffer;
  VP8_BD_VALUE value;
  int count;
  unsigned int range;
} BOOL_DECODER;

int vp8dx_start_decode(BOOL_DECODER *br, const unsigned char *source,
                       unsigned int source_sz);
void vp8dx_bool_decoder_fill(BOOL_DECODER *br);
int vp8dx_decode_bool(BOOL_DECODER *br, int probability);
int vp8_decode_value(BOOL_DECODER *br, int bits);
int vp8dx_bool_error(BOOL_DECODER *br);

static inline int vp8_treed_read(BOOL_DECODER *const r, const vp8_tree_index *t,
                                 const vp8_prob *const p) {
  vp8_tree_index i = 0;
  while ((i = t[i + vp8dx_decode_bool(r, p[i >> 1])]) > 0) {
  }
  return -i;
}
#define vp8_read vp8dx_decode_bool
#define vp8_read_literal vp8_decode_value
#define vp8_read_bit(R) vp8_read(R, 128)

/* ---------- core enums (vp8/common/blockd.h) ---------- */
typedef struct { short row; short col; } MV;
typedef union int_mv { uint32_t as_int; MV as_mv; } int_mv;

typedef enum { KEY_FRAME = 0, INTER_FRAME = 1 } FRAME_TYPE;
typedef enum {
  DC_PRED, V_PRED, H_PRED, TM_PRED, B_PRED,
  NEARESTMV, NEARMV, ZEROMV, NEWMV, SPLITMV,
  MB_MODE_COUNT
} MB_PREDICTION_MODE;
typedef enum {
  B_DC_PRED, B_TM_PRED, B_VE_PRED, B_HE_PRED,
  B_LD_PRED, B_RD_PRED, B_VR_PRED, B_VL_PRED, B_HD_PRED, B_HU_PRED,
  LEFT4X4, ABOVE4X4, ZERO4X4, NEW4X4,
  B_MODE_COUNT
} B_PREDICTION_MODE;
typedef enum {
  INTRA_FRAME = 0, LAST_FRAME = 1, GOLDEN_FRAME = 2, ALTREF_FRAME = 3,
  MAX_REF_FRAMES = 4
} MV_REFERENCE_FRAME;
typedef enum { MB_LVL_ALT_Q = 0, MB_LVL_ALT_LF = 1, MB_LVL_MAX = 2 } MB_LVL_FEATURES;

#define MB_FEATURE_TREE_PROBS 3
#define MAX_MB_SEGMENTS 4
#define MAX_REF_LF_DELTAS 4
#define MAX_MODE_LF_DELTAS 4
#define SEGMENT_DELTADATA 0
#define SEGMENT_ABSDATA 1
#define VP8_YMODES (B_PRED + 1)
#define VP8_UV_MODES (TM_PRED + 1)
#define VP8_BINTRAMODES (B_HU_PRED + 1)

/* ---------- default tables (verbatim libvpx extracts) ---------- */
#define MVPcount 19
#define QINDEX_RANGE 128
typedef struct mv_context { vp8_prob prob[MVPcount]; } MV_CONTEXT;
#include "zvpx_tables.h"

/* ---------- entropy contexts + MV coding (entropymv.h) ---------- */
typedef char ENTROPY_CONTEXT;
typedef struct {
  ENTROPY_CONTEXT y1[4];
  ENTROPY_CONTEXT u[2];
  ENTROPY_CONTEXT v[2];
  ENTROPY_CONTEXT y2;
} ENTROPY_CONTEXT_PLANES;

/* probability offsets for coding each MV component (entropymv.h) */
enum {
  mvpis_short = 0,
  MVPsign,
  MVPshort,
  mvnum_short = 8,
  MVPbits = MVPshort + mvnum_short - 1,
  mvlong_width = 10
};

union b_mode_info {
  B_PREDICTION_MODE as_mode;
  int_mv mv;
};

typedef struct {
  uint8_t mode, uv_mode;
  uint8_t ref_frame;
  uint8_t is_4x4;
  int_mv mv;
  uint8_t partitioning;
  uint8_t mb_skip_coeff;
  uint8_t need_to_clamp_mvs;
  uint8_t segment_id;
} MB_MODE_INFO;

typedef struct modeinfo {
  MB_MODE_INFO mbmi;
  union b_mode_info bmi[16];
} MODE_INFO;

typedef struct blockd {
  short *qcoeff;
  short *dqcoeff;
  unsigned char *predictor;
  short *dequant;
  int offset;
  char *eob;
  union b_mode_info bmi;
} BLOCKD;

typedef struct yv12 {
  uint8_t *y_buffer, *u_buffer, *v_buffer;
  uint8_t *storage;        /* backing fixed pool */
  int y_stride, uv_stride;
  int y_width, y_height;   /* aligned (MB multiple) dims */
  int uv_width, uv_height;
  int border;
  int corrupted;
} YV12;

typedef struct {
  vp8_prob coef_probs[BLOCK_TYPES][COEF_BANDS][PREV_COEF_CONTEXTS][ENTROPY_NODES];
  vp8_prob ymode_prob[VP8_YMODES - 1];
  vp8_prob uv_mode_prob[VP8_UV_MODES - 1];
  vp8_prob bmode_prob[VP8_BINTRAMODES - 1];
  vp8_prob sub_mv_ref_prob[VP8_SUBMVREFS - 1];
  MV_CONTEXT mvc[2];
} FRAME_CONTEXT;

#define MAX_LOOP_FILTER 63
#define SIMD_WIDTH 16
typedef struct {
  unsigned char mblim[MAX_LOOP_FILTER + 1][SIMD_WIDTH];
  unsigned char blim[MAX_LOOP_FILTER + 1][SIMD_WIDTH];
  unsigned char lim[MAX_LOOP_FILTER + 1][SIMD_WIDTH];
  unsigned char hev_thr[4][SIMD_WIDTH];
  unsigned char lvl[4][4][4];
  unsigned char hev_thr_lut[2][MAX_LOOP_FILTER + 1];
  unsigned char mode_lf_lut[10];
} loop_filter_info_n;

typedef struct loop_filter_info {
  const unsigned char *mblim, *blim, *lim, *hev_thr;
} loop_filter_info;

typedef enum { NORMAL_LOOPFILTER = 0, SIMPLE_LOOPFILTER = 1 } LOOPFILTERTYPE;

typedef void (*vp8_subpix_fn_t)(unsigned char *src_ptr, int src_pixels_per_line,
                                int xoffset, int yoffset, unsigned char *dst_ptr,
                                int dst_pitch);

typedef struct macroblockd {
  unsigned char predictor[384];
  short qcoeff[400];
  short dqcoeff[400];
  char eobs[25];

  short dequant_y1[16];
  short dequant_y1_dc[16];
  short dequant_y2[16];
  short dequant_uv[16];

  BLOCKD block[25];
  int fullpixel_mask;

  YV12 pre, dst;

  MODE_INFO *mode_info_context;
  int mode_info_stride;

  FRAME_TYPE frame_type;

  int up_available;
  int left_available;

  unsigned char *recon_above[3];
  unsigned char *recon_left[3];
  int recon_left_stride[2];

  ENTROPY_CONTEXT_PLANES *above_context;
  ENTROPY_CONTEXT_PLANES *left_context;

  unsigned char segmentation_enabled;
  unsigned char update_mb_segmentation_map;
  unsigned char update_mb_segmentation_data;
  unsigned char mb_segment_abs_delta;
  vp8_prob mb_segment_tree_probs[MB_FEATURE_TREE_PROBS];
  signed char segment_feature_data[MB_LVL_MAX][MAX_MB_SEGMENTS];

  unsigned char mode_ref_lf_delta_enabled;
  unsigned char mode_ref_lf_delta_update;
  signed char last_ref_lf_deltas[MAX_REF_LF_DELTAS];
  signed char ref_lf_deltas[MAX_REF_LF_DELTAS];
  signed char last_mode_lf_deltas[MAX_MODE_LF_DELTAS];
  signed char mode_lf_deltas[MAX_MODE_LF_DELTAS];

  int mb_to_left_edge, mb_to_right_edge, mb_to_top_edge, mb_to_bottom_edge;

  vp8_subpix_fn_t subpixel_predict;
  vp8_subpix_fn_t subpixel_predict8x4;
  vp8_subpix_fn_t subpixel_predict8x8;
  vp8_subpix_fn_t subpixel_predict16x16;

  BOOL_DECODER *current_bc;
  int corrupted;
} MACROBLOCKD;

/* ---------- decoder context (fits in struct zvpx_ctx::storage) ---------- */
#define ZVPX_MI_ROWS (ZVPX_MAX_H / 16 + 1)
#define ZVPX_MI_COLS (ZVPX_MAX_W / 16 + 1)

typedef struct {
  /* frame buffers (fixed pools) */
  uint8_t fb[4][ZVPX_FB_SIZE] __attribute__((aligned(16)));
  YV12 yv12_fb[4];
  int fb_idx_ref_cnt[4];
  int new_fb_idx, lst_fb_idx, gld_fb_idx, alt_fb_idx;
  YV12 *dec_fb_ref[MAX_REF_FRAMES];
  YV12 *frame_to_show;
  struct zvpx_frame last_view;

  /* mode grid */
  MODE_INFO mip[ZVPX_MI_ROWS * ZVPX_MI_COLS];
  MODE_INFO *mi;
  int mb_rows, mb_cols, MBs, mode_info_stride;

  /* entropy */
  ENTROPY_CONTEXT_PLANES above_context[ZVPX_MI_COLS];
  ENTROPY_CONTEXT_PLANES left_context;
  FRAME_CONTEXT fc, lfc;

  /* bool decoders: [0..7] token partitions, [8] header/mode reader */
  BOOL_DECODER mbc[9];

  /* frame header state */
  FRAME_TYPE frame_type;
  int version;
  int show_frame;
  int width, height;             /* crop */
  int horiz_scale, vert_scale;
  int clamp_type;

  int base_qindex;
  int y1dc_delta_q, y2dc_delta_q, y2ac_delta_q, uvdc_delta_q, uvac_delta_q;
  short Y1dequant[128][2], Y2dequant[128][2], UVdequant[128][2];

  int refresh_golden_frame, refresh_alt_ref_frame;
  int copy_buffer_to_gf, copy_buffer_to_arf;
  int ref_frame_sign_bias[MAX_REF_FRAMES];
  int refresh_entropy_probs, refresh_last_frame;
  int multi_token_partition;

  int filter_type, filter_level, sharpness_level;
  int last_sharpness_level;
  loop_filter_info_n lf_info;

  int mb_no_coeff_skip;
  vp8_prob prob_skip_false, prob_intra, prob_last, prob_gf;

  int use_bilinear_mc_filter, full_pixel, no_lpf;

  /* per-MB state */
  MACROBLOCKD mb;

  int decoded_key_frame;
  int corrupted;
  int inited_ok;
  int yv12_fb_corrupt[MAX_REF_FRAMES];
} zvp8_ctx_impl;

_Static_assert(sizeof(zvp8_ctx_impl) <= ZVPX_CTX_SIZE, "zvpx ctx too small");

/* ---------- DSP (zvpx_dsp.c) ---------- */
void vp8_copy_mem16x16(unsigned char *src, int src_stride, unsigned char *dst,
                       int dst_stride);
void vp8_copy_mem8x8(unsigned char *src, int src_stride, unsigned char *dst,
                     int dst_stride);
void vp8_copy_mem8x4(unsigned char *src, int src_stride, unsigned char *dst,
                     int dst_stride);

void vp8_dequantize_b(BLOCKD *d, short *DQC);
void vp8_dequant_idct_add(short *input, short *dq, unsigned char *dest,
                          int stride);
void vp8_dc_only_idct_add(short input_dc, unsigned char *pred_ptr,
                          int pred_stride, unsigned char *dst_ptr,
                          int dst_stride);
void vp8_dc_only_idct_add_c(short input_dc, unsigned char *pred_ptr,
                            int pred_stride, unsigned char *dst_ptr,
                            int dst_stride);
#if defined(__SSE2__)
void vp8_short_idct4x4llm_sse2(short *input, unsigned char *pred_ptr,
                               int pred_stride, unsigned char *dst_ptr,
                               int dst_stride);
void vp8_dc_only_idct_add_sse2(short input_dc, unsigned char *pred_ptr,
                               int pred_stride, unsigned char *dst_ptr,
                               int dst_stride);
#endif
void vp8_short_idct4x4llm(short *input, unsigned char *pred_ptr,
                          int pred_stride, unsigned char *dst_ptr,
                          int dst_stride);
void vp8_short_inv_walsh4x4(short *input, short *mb_dqcoeff);
void vp8_short_inv_walsh4x4_1(short *input, short *mb_dqcoeff);
void vp8_dequant_idct_add_y_block(short *q, short *dq, unsigned char *dst,
                                  int stride, char *eobs);
void vp8_dequant_idct_add_uv_block(short *q, short *dq, unsigned char *dst_u,
                                   unsigned char *dst_v, int stride, char *eobs);

void vp8_build_intra_predictors_mby_s(MACROBLOCKD *x, unsigned char *yabove_row,
                                      unsigned char *yleft, int left_stride,
                                      unsigned char *ypred_ptr, int y_stride);
void vp8_build_intra_predictors_mbuv_s(MACROBLOCKD *x, unsigned char *uabove_row,
                                       unsigned char *vabove_row,
                                       unsigned char *uleft, unsigned char *vleft,
                                       int left_stride, unsigned char *upred_ptr,
                                       unsigned char *vpred_ptr, int pred_stride);
void vp8_intra4x4_predict(unsigned char *above, unsigned char *yleft,
                          int left_stride, B_PREDICTION_MODE b_mode,
                          unsigned char *dst, int dst_stride,
                          unsigned char top_left);
void intra_prediction_down_copy(MACROBLOCKD *xd, unsigned char *above_right_src);

void vp8_sixtap_predict4x4(unsigned char *src_ptr, int src_pixels_per_line,
                           int xoffset, int yoffset, unsigned char *dst_ptr,
                           int dst_pitch);
void vp8_sixtap_predict8x8(unsigned char *src_ptr, int src_pixels_per_line,
                           int xoffset, int yoffset, unsigned char *dst_ptr,
                           int dst_pitch);
void vp8_sixtap_predict8x4(unsigned char *src_ptr, int src_pixels_per_line,
                           int xoffset, int yoffset, unsigned char *dst_ptr,
                           int dst_pitch);
void vp8_sixtap_predict16x16(unsigned char *src_ptr, int src_pixels_per_line,
                             int xoffset, int yoffset, unsigned char *dst_ptr,
                             int dst_pitch);
void vp8_bilinear_predict4x4(unsigned char *src_ptr, int src_pixels_per_line,
                             int xoffset, int yoffset, unsigned char *dst_ptr,
                             int dst_pitch);
void vp8_bilinear_predict8x8(unsigned char *src_ptr, int src_pixels_per_line,
                             int xoffset, int yoffset, unsigned char *dst_ptr,
                             int dst_pitch);
void vp8_bilinear_predict8x4(unsigned char *src_ptr, int src_pixels_per_line,
                             int xoffset, int yoffset, unsigned char *dst_ptr,
                             int dst_pitch);
void vp8_bilinear_predict16x16(unsigned char *src_ptr, int src_pixels_per_line,
                               int xoffset, int yoffset, unsigned char *dst_ptr,
                               int dst_pitch);

void vp8_build_inter_predictors_mb(MACROBLOCKD *xd);

void vp8_loop_filter_init(zvp8_ctx_impl *cm);
void vp8_loop_filter_frame_init(zvp8_ctx_impl *cm, MACROBLOCKD *mbd,
                                int default_filt_lvl);
void vp8_loop_filter_row_normal(zvp8_ctx_impl *cm, MODE_INFO *mode_info_context,
                                int mb_row, int post_ystride, int post_uvstride,
                                unsigned char *y_ptr, unsigned char *u_ptr,
                                unsigned char *v_ptr);
void vp8_loop_filter_row_simple(zvp8_ctx_impl *cm, MODE_INFO *mode_info_context,
                                int mb_row, int post_ystride,
                                unsigned char *y_ptr);

void vp8_setup_intra_recon(YV12 *ybf);
void vp8_setup_intra_recon_top_line(YV12 *ybf);
static inline void setup_intra_recon_left(unsigned char *y_buffer,
                                          unsigned char *u_buffer,
                                          unsigned char *v_buffer, int y_stride,
                                          int uv_stride) {
  int i;
  for (i = 0; i < 16; ++i) y_buffer[y_stride * i] = (unsigned char)129;
  for (i = 0; i < 8; ++i) u_buffer[uv_stride * i] = (unsigned char)129;
  for (i = 0; i < 8; ++i) v_buffer[uv_stride * i] = (unsigned char)129;
}

void vp8_extend_mb_row(YV12 *ybf, unsigned char *YPtr, unsigned char *UPtr,
                       unsigned char *VPtr);
void yv12_extend_frame_left_right(YV12 *ybf, unsigned char *y_ptr,
                                  unsigned char *u_ptr, unsigned char *v_ptr);
void yv12_extend_frame_top(YV12 *ybf);
void yv12_extend_frame_bottom(YV12 *ybf);

void vp8_setup_block_dptrs(MACROBLOCKD *x);
void vp8_build_block_doffsets(MACROBLOCKD *x);

/* ---------- findnearmv helpers (verbatim findnearmv.h) ---------- */
#define LEFT_TOP_MARGIN (16 << 3)
#define RIGHT_BOTTOM_MARGIN (16 << 3)
static inline void mv_bias(int refmb_ref_frame_sign_bias, int refframe,
                           int_mv *mvp, const int *ref_frame_sign_bias) {
  if (refmb_ref_frame_sign_bias != ref_frame_sign_bias[refframe]) {
    mvp->as_mv.row *= -1;
    mvp->as_mv.col *= -1;
  }
}
static inline void vp8_clamp_mv2(int_mv *mv, const MACROBLOCKD *xd) {
  if (mv->as_mv.col < (xd->mb_to_left_edge - LEFT_TOP_MARGIN))
    mv->as_mv.col = (short)(xd->mb_to_left_edge - LEFT_TOP_MARGIN);
  else if (mv->as_mv.col > xd->mb_to_right_edge + RIGHT_BOTTOM_MARGIN)
    mv->as_mv.col = (short)(xd->mb_to_right_edge + RIGHT_BOTTOM_MARGIN);
  if (mv->as_mv.row < (xd->mb_to_top_edge - LEFT_TOP_MARGIN))
    mv->as_mv.row = (short)(xd->mb_to_top_edge - LEFT_TOP_MARGIN);
  else if (mv->as_mv.row > xd->mb_to_bottom_edge + RIGHT_BOTTOM_MARGIN)
    mv->as_mv.row = (short)(xd->mb_to_bottom_edge + RIGHT_BOTTOM_MARGIN);
}
static inline unsigned int vp8_check_mv_bounds(int_mv *mv, int mb_to_left_edge,
                                               int mb_to_right_edge,
                                               int mb_to_top_edge,
                                               int mb_to_bottom_edge) {
  unsigned int need_to_clamp;
  need_to_clamp = (mv->as_mv.col < mb_to_left_edge);
  need_to_clamp |= (mv->as_mv.col > mb_to_right_edge);
  need_to_clamp |= (mv->as_mv.row < mb_to_top_edge);
  need_to_clamp |= (mv->as_mv.row > mb_to_bottom_edge);
  return need_to_clamp;
}
static inline B_PREDICTION_MODE left_block_mode(const MODE_INFO *cur_mb, int b) {
  if (!(b & 3)) {
    --cur_mb;
    switch (cur_mb->mbmi.mode) {
      case B_PRED: return (B_PREDICTION_MODE)(cur_mb->bmi + b + 3)->as_mode;
      case DC_PRED: return B_DC_PRED;
      case V_PRED: return B_VE_PRED;
      case H_PRED: return B_HE_PRED;
      case TM_PRED: return B_TM_PRED;
      default: return B_DC_PRED;
    }
  }
  return (B_PREDICTION_MODE)(cur_mb->bmi + b - 1)->as_mode;
}
static inline B_PREDICTION_MODE above_block_mode(const MODE_INFO *cur_mb, int b,
                                                 int mi_stride) {
  if (!(b >> 2)) {
    cur_mb -= mi_stride;
    switch (cur_mb->mbmi.mode) {
      case B_PRED: return (B_PREDICTION_MODE)(cur_mb->bmi + b + 12)->as_mode;
      case DC_PRED: return B_DC_PRED;
      case V_PRED: return B_VE_PRED;
      case H_PRED: return B_HE_PRED;
      case TM_PRED: return B_TM_PRED;
      default: return B_DC_PRED;
    }
  }
  return (B_PREDICTION_MODE)(cur_mb->bmi + b - 4)->as_mode;
}

#endif /* ZVPX_INT_H */
