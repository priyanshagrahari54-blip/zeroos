/* zvpx.c - VP8 bitstream decode: bool decoder, entropy (tokens), macroblock
 * modes + motion vectors, frame header, reconstruction loop, reference
 * buffer management, public API.
 * Ported from libvpx (vp8/decoder/dboolhuff.c, dboolhuff.h, treereader.h,
 * detokenize.c, decodeframe.c, decodemv.c, onyxd_if.c, vp8/common/
 * entropymode.c, entropymv.c, quant_common.c, alloccommon.c).
 * BSD-3-Clause, (c) The WebM Project authors. */
#include "zvpx_int.h"

/* ================= bool decoder (dboolhuff.c/.h) ================= */

int vp8dx_start_decode(BOOL_DECODER *br, const unsigned char *source,
                       unsigned int source_sz) {
  if (!br || !source || source_sz == 0) return -ZD_EINVAL;

  br->user_buffer_end = source ? source + source_sz : source;
  br->user_buffer = source;
  br->value = 0;
  br->count = -8;
  br->range = 255;

  vp8dx_bool_decoder_fill(br);

  return 0;
}

void vp8dx_bool_decoder_fill(BOOL_DECODER *br) {
  const unsigned char *bufptr = br->user_buffer;
  VP8_BD_VALUE value = br->value;
  int count = br->count;
  int shift = VP8_BD_VALUE_SIZE - 8 - (count + 8);
  size_t bytes_left = (size_t)(br->user_buffer_end - bufptr);
  size_t bits_left = bytes_left * 8;
  int x = shift + 8 - (int)bits_left;
  int loop_end = 0;

  if (x >= 0) {
    count += VP8_LOTS_OF_BITS;
    loop_end = x;
  }

  if (x < 0 || bits_left) {
    while (shift >= loop_end) {
      count += 8;
      value |= (VP8_BD_VALUE)*bufptr << shift;
      ++bufptr;
      ++br->user_buffer;
      shift -= 8;
    }
  }

  br->value = value;
  br->count = count;
}

int vp8dx_decode_bool(BOOL_DECODER *br, int probability) {
  unsigned int bit = 0;
  VP8_BD_VALUE value;
  unsigned int split;
  VP8_BD_VALUE bigsplit;
  int count;
  unsigned int range;

  split = 1 + (((br->range - 1) * (unsigned int)probability) >> 8);

  if (br->count < 0) vp8dx_bool_decoder_fill(br);

  value = br->value;
  count = br->count;

  bigsplit = (VP8_BD_VALUE)split << (VP8_BD_VALUE_SIZE - 8);

  range = split;

  if (value >= bigsplit) {
    range = br->range - split;
    value = value - bigsplit;
    bit = 1;
  }

  {
    const unsigned char shift = vp8_norm[(unsigned char)range];
    range <<= shift;
    value <<= shift;
    count -= shift;
  }
  br->value = value;
  br->count = count;
  br->range = range;

  return (int)bit;
}

int vp8_decode_value(BOOL_DECODER *br, int bits) {
  int z = 0;
  int bit;

  for (bit = bits - 1; bit >= 0; bit--) {
    z |= (vp8dx_decode_bool(br, 0x80) << bit);
  }

  return z;
}

int vp8dx_bool_error(BOOL_DECODER *br) {
  if ((br->count > VP8_BD_VALUE_SIZE) && (br->count < VP8_LOTS_OF_BITS)) {
    return 1;
  }
  return 0;
}

static const int vp8_mb_feature_data_bits[MB_LVL_MAX] = { 7, 6 };

/* ================= quant (quant_common.c) ================= */

static int zvp8_dc_quant(int QIndex, int Delta) {
  int retval;

  QIndex = QIndex + Delta;

  if (QIndex > 127) {
    QIndex = 127;
  } else if (QIndex < 0) {
    QIndex = 0;
  }

  retval = dc_qlookup[QIndex];
  return retval;
}

static int zvp8_dc2quant(int QIndex, int Delta) {
  int retval;

  QIndex = QIndex + Delta;

  if (QIndex > 127) {
    QIndex = 127;
  } else if (QIndex < 0) {
    QIndex = 0;
  }

  retval = dc_qlookup[QIndex] * 2;
  return retval;
}

static int zvp8_dc_uv_quant(int QIndex, int Delta) {
  int retval;

  QIndex = QIndex + Delta;

  if (QIndex > 127) {
    QIndex = 127;
  } else if (QIndex < 0) {
    QIndex = 0;
  }

  retval = dc_qlookup[QIndex];

  if (retval > 132) retval = 132;

  return retval;
}

static int zvp8_ac_yquant(int QIndex) {
  int retval;

  if (QIndex > 127) {
    QIndex = 127;
  } else if (QIndex < 0) {
    QIndex = 0;
  }

  retval = ac_qlookup[QIndex];
  return retval;
}

static int zvp8_ac2quant(int QIndex, int Delta) {
  int retval;

  QIndex = QIndex + Delta;

  if (QIndex > 127) {
    QIndex = 127;
  } else if (QIndex < 0) {
    QIndex = 0;
  }

  /* For all x in [0..284], x*155/100 is bitwise equal to (x*101581) >> 16. */
  retval = (ac_qlookup[QIndex] * 101581) >> 16;

  if (retval < 8) retval = 8;

  return retval;
}

static int zvp8_ac_uv_quant(int QIndex, int Delta) {
  int retval;

  QIndex = QIndex + Delta;

  if (QIndex > 127) {
    QIndex = 127;
  } else if (QIndex < 0) {
    QIndex = 0;
  }

  retval = ac_qlookup[QIndex];
  return retval;
}

static void zvp8_cx_init_de_quantizer(zvp8_ctx_impl *pbi) {
  int Q;

  for (Q = 0; Q < 128; ++Q) {
    pbi->Y1dequant[Q][0] = (short)zvp8_dc_quant(Q, pbi->y1dc_delta_q);
    pbi->Y2dequant[Q][0] = (short)zvp8_dc2quant(Q, pbi->y2dc_delta_q);
    pbi->UVdequant[Q][0] = (short)zvp8_dc_uv_quant(Q, pbi->uvdc_delta_q);

    pbi->Y1dequant[Q][1] = (short)zvp8_ac_yquant(Q);
    pbi->Y2dequant[Q][1] = (short)zvp8_ac2quant(Q, pbi->y2ac_delta_q);
    pbi->UVdequant[Q][1] = (short)zvp8_ac_uv_quant(Q, pbi->uvac_delta_q);
  }
}

static void zvp8_mb_init_dequantizer(zvp8_ctx_impl *pbi, MACROBLOCKD *xd) {
  int i;
  int QIndex;
  MB_MODE_INFO *mbmi = &xd->mode_info_context->mbmi;

  if (xd->segmentation_enabled) {
    if (xd->mb_segment_abs_delta == SEGMENT_ABSDATA) {
      QIndex = xd->segment_feature_data[MB_LVL_ALT_Q][mbmi->segment_id];
    } else {
      QIndex = pbi->base_qindex +
               xd->segment_feature_data[MB_LVL_ALT_Q][mbmi->segment_id];
    }

    QIndex = (QIndex >= 0) ? ((QIndex <= 127) ? QIndex : 127) : 0;
  } else {
    QIndex = pbi->base_qindex;
  }

  xd->dequant_y1_dc[0] = 1;
  xd->dequant_y1[0] = pbi->Y1dequant[QIndex][0];
  xd->dequant_y2[0] = pbi->Y2dequant[QIndex][0];
  xd->dequant_uv[0] = pbi->UVdequant[QIndex][0];

  for (i = 1; i < 16; ++i) {
    xd->dequant_y1_dc[i] = xd->dequant_y1[i] = pbi->Y1dequant[QIndex][1];
    xd->dequant_y2[i] = pbi->Y2dequant[QIndex][1];
    xd->dequant_uv[i] = pbi->UVdequant[QIndex][1];
  }
}

/* ================= detokenize (detokenize.c) ================= */

#define VP8GetBit vp8dx_decode_bool
#define NUM_PROBAS 11
#define NUM_CTX 3

typedef const uint8_t (*ProbaArray)[NUM_CTX][NUM_PROBAS];

/* With corrupt / fuzzed streams the calculation of br->value may overflow.
 * (libvpx b/148271109; keep the wrap semantics identical.) */
static int GetSigned(BOOL_DECODER *br, int value_to_sign) {
  int split = (int)((br->range + 1) >> 1);
  VP8_BD_VALUE bigsplit = (VP8_BD_VALUE)split << (VP8_BD_VALUE_SIZE - 8);
  int v;

  if (br->count < 0) vp8dx_bool_decoder_fill(br);

  if (br->value < bigsplit) {
    br->range = (unsigned int)split;
    v = value_to_sign;
  } else {
    br->range = br->range - (unsigned int)split;
    br->value = br->value - bigsplit;
    v = -value_to_sign;
  }
  br->range += br->range;
  br->value += br->value;
  br->count--;

  return v;
}

/*
   Returns the position of the last non-zero coeff plus one
   (and 0 if there's no coeff at all)
*/
static int GetCoeffs(BOOL_DECODER *br, ProbaArray prob, int ctx, int n,
                     int16_t *out) {
  const uint8_t *p = prob[n][ctx];
  if (!VP8GetBit(br, p[0])) { /* first EOB is more a 'CBP' bit. */
    return 0;
  }
  while (1) {
    ++n;
    if (!VP8GetBit(br, p[1])) {
      p = prob[kBands[n]][0];
    } else { /* non zero coeff */
      int v, j;
      if (!VP8GetBit(br, p[2])) {
        p = prob[kBands[n]][1];
        v = 1;
      } else {
        if (!VP8GetBit(br, p[3])) {
          if (!VP8GetBit(br, p[4])) {
            v = 2;
          } else {
            v = 3 + VP8GetBit(br, p[5]);
          }
        } else {
          if (!VP8GetBit(br, p[6])) {
            if (!VP8GetBit(br, p[7])) {
              v = 5 + VP8GetBit(br, 159);
            } else {
              v = 7 + 2 * VP8GetBit(br, 165);
              v += VP8GetBit(br, 145);
            }
          } else {
            const uint8_t *tab;
            const int bit1 = VP8GetBit(br, p[8]);
            const int bit0 = VP8GetBit(br, p[9 + bit1]);
            const int cat = 2 * bit1 + bit0;
            static const uint8_t *const kCat3456[4] = { kCat3, kCat4, kCat5,
                                                        kCat6 };
            v = 0;
            for (tab = kCat3456[cat]; *tab; ++tab) {
              v += v + VP8GetBit(br, *tab);
            }
            v += 3 + (8 << cat);
          }
        }
        p = prob[kBands[n]][2];
      }
      j = kZigzag[n - 1];

      out[j] = (int16_t)GetSigned(br, v);

      if (n == 16 || !VP8GetBit(br, p[0])) { /* EOB */
        return n;
      }
    }
    if (n == 16) {
      return 16;
    }
  }
}

static void vp8_reset_mb_tokens_context(MACROBLOCKD *x) {
  ENTROPY_CONTEXT *a_ctx = ((ENTROPY_CONTEXT *)x->above_context);
  ENTROPY_CONTEXT *l_ctx = ((ENTROPY_CONTEXT *)x->left_context);

  zd_memset(a_ctx, 0, sizeof(ENTROPY_CONTEXT_PLANES) - 1);
  zd_memset(l_ctx, 0, sizeof(ENTROPY_CONTEXT_PLANES) - 1);

  /* Clear entropy contexts for Y2 blocks */
  if (!x->mode_info_context->mbmi.is_4x4) {
    a_ctx[8] = l_ctx[8] = 0;
  }
}

static int vp8_decode_mb_tokens(zvp8_ctx_impl *dx, MACROBLOCKD *x) {
  BOOL_DECODER *bc = x->current_bc;
  const FRAME_CONTEXT *const fc = &dx->fc;
  char *eobs = x->eobs;

  int i;
  int nonzeros;
  int eobtotal = 0;

  short *qcoeff_ptr;
  ProbaArray coef_probs;
  ENTROPY_CONTEXT *a_ctx = ((ENTROPY_CONTEXT *)x->above_context);
  ENTROPY_CONTEXT *l_ctx = ((ENTROPY_CONTEXT *)x->left_context);
  ENTROPY_CONTEXT *a;
  ENTROPY_CONTEXT *l;
  int skip_dc = 0;

  qcoeff_ptr = &x->qcoeff[0];

  if (!x->mode_info_context->mbmi.is_4x4) {
    a = a_ctx + 8;
    l = l_ctx + 8;

    coef_probs = fc->coef_probs[1];

    nonzeros = GetCoeffs(bc, coef_probs, (*a + *l), 0, qcoeff_ptr + 24 * 16);
    *a = *l = (ENTROPY_CONTEXT)(nonzeros > 0);

    eobs[24] = (char)nonzeros;
    eobtotal += nonzeros - 16;

    coef_probs = fc->coef_probs[0];
    skip_dc = 1;
  } else {
    coef_probs = fc->coef_probs[3];
    skip_dc = 0;
  }

  for (i = 0; i < 16; ++i) {
    a = a_ctx + (i & 3);
    l = l_ctx + ((i & 0xc) >> 2);

    nonzeros = GetCoeffs(bc, coef_probs, (*a + *l), skip_dc, qcoeff_ptr);
    *a = *l = (ENTROPY_CONTEXT)(nonzeros > 0);

    nonzeros += skip_dc;
    eobs[i] = (char)nonzeros;
    eobtotal += nonzeros;
    qcoeff_ptr += 16;
  }

  coef_probs = fc->coef_probs[2];

  a_ctx += 4;
  l_ctx += 4;
  for (i = 16; i < 24; ++i) {
    a = a_ctx + ((i > 19) << 1) + (i & 1);
    l = l_ctx + ((i > 19) << 1) + ((i & 3) > 1);

    nonzeros = GetCoeffs(bc, coef_probs, (*a + *l), 0, qcoeff_ptr);
    *a = *l = (ENTROPY_CONTEXT)(nonzeros > 0);

    eobs[i] = (char)nonzeros;
    eobtotal += nonzeros;
    qcoeff_ptr += 16;
  }

  return eobtotal;
}

/* ================= mode + MV decode (decodemv.c) ================= */

static B_PREDICTION_MODE read_bmode(BOOL_DECODER *bc, const vp8_prob *p) {
  const int i = vp8_treed_read(bc, vp8_bmode_tree, p);
  return (B_PREDICTION_MODE)i;
}

static MB_PREDICTION_MODE read_ymode(BOOL_DECODER *bc, const vp8_prob *p) {
  const int i = vp8_treed_read(bc, vp8_ymode_tree, p);
  return (MB_PREDICTION_MODE)i;
}

static MB_PREDICTION_MODE read_kf_ymode(BOOL_DECODER *bc, const vp8_prob *p) {
  const int i = vp8_treed_read(bc, vp8_kf_ymode_tree, p);
  return (MB_PREDICTION_MODE)i;
}

static MB_PREDICTION_MODE read_uv_mode(BOOL_DECODER *bc, const vp8_prob *p) {
  const int i = vp8_treed_read(bc, vp8_uv_mode_tree, p);
  return (MB_PREDICTION_MODE)i;
}

static void read_kf_modes(zvp8_ctx_impl *pbi, MODE_INFO *mi) {
  BOOL_DECODER *const bc = &pbi->mbc[8];
  const int mis = pbi->mode_info_stride;

  mi->mbmi.ref_frame = INTRA_FRAME;
  mi->mbmi.mode = (uint8_t)read_kf_ymode(bc, vp8_kf_ymode_prob);

  if (mi->mbmi.mode == B_PRED) {
    int i = 0;
    mi->mbmi.is_4x4 = 1;

    do {
      const B_PREDICTION_MODE A = above_block_mode(mi, i, mis);
      const B_PREDICTION_MODE L = left_block_mode(mi, i);

      mi->bmi[i].as_mode = read_bmode(bc, vp8_kf_bmode_prob[A][L]);
    } while (++i < 16);
  }

  mi->mbmi.uv_mode = (uint8_t)read_uv_mode(bc, vp8_kf_uv_mode_prob);
}

static int read_mvcomponent(BOOL_DECODER *r, const MV_CONTEXT *mvc) {
  const vp8_prob *const p = (const vp8_prob *)mvc;
  int x = 0;

  if (vp8_read(r, p[mvpis_short])) { /* Large */
    int i = 0;

    do {
      x += vp8_read(r, p[MVPbits + i]) << i;
    } while (++i < 3);

    i = mvlong_width - 1; /* Skip bit 3, which is sometimes implicit */

    do {
      x += vp8_read(r, p[MVPbits + i]) << i;
    } while (--i > 3);

    if (!(x & 0xFFF0) || vp8_read(r, p[MVPbits + 3])) x += 8;
  } else { /* small */
    x = vp8_treed_read(r, vp8_small_mvtree, p + MVPshort);
  }

  if (x && vp8_read(r, p[MVPsign])) x = -x;

  return x;
}

static void read_mv(BOOL_DECODER *r, MV *mv, const MV_CONTEXT *mvc) {
  mv->row = (short)(read_mvcomponent(r, mvc) * 2);
  mv->col = (short)(read_mvcomponent(r, ++mvc) * 2);
}

static void read_mvcontexts(BOOL_DECODER *bc, MV_CONTEXT *mvc) {
  int i = 0;

  do {
    const vp8_prob *up = vp8_mv_update_probs[i].prob;
    vp8_prob *p = (vp8_prob *)(mvc + i);
    vp8_prob *const pstop = p + MVPcount;

    do {
      if (vp8_read(bc, *up++)) {
        const vp8_prob x = (vp8_prob)vp8_read_literal(bc, 7);

        *p = x ? (vp8_prob)(x << 1) : 1;
      }
    } while (++p < pstop);
  } while (++i < 2);
}

static void mb_mode_mv_init(zvp8_ctx_impl *pbi) {
  BOOL_DECODER *const bc = &pbi->mbc[8];
  MV_CONTEXT *const mvc = pbi->fc.mvc;

  /* Read the mb_no_coeff_skip flag */
  pbi->mb_no_coeff_skip = vp8_read_bit(bc);

  pbi->prob_skip_false = 0;
  if (pbi->mb_no_coeff_skip) {
    pbi->prob_skip_false = (vp8_prob)vp8_read_literal(bc, 8);
  }

  if (pbi->frame_type != KEY_FRAME) {
    pbi->prob_intra = (vp8_prob)vp8_read_literal(bc, 8);
    pbi->prob_last = (vp8_prob)vp8_read_literal(bc, 8);
    pbi->prob_gf = (vp8_prob)vp8_read_literal(bc, 8);

    if (vp8_read_bit(bc)) {
      int i = 0;

      do {
        pbi->fc.ymode_prob[i] = (vp8_prob)vp8_read_literal(bc, 8);
      } while (++i < 4);
    }

    if (vp8_read_bit(bc)) {
      int i = 0;

      do {
        pbi->fc.uv_mode_prob[i] = (vp8_prob)vp8_read_literal(bc, 8);
      } while (++i < 3);
    }

    read_mvcontexts(bc, mvc);
  }
}

static const vp8_prob *get_sub_mv_ref_prob(const uint32_t left,
                                           const uint32_t above) {
  int lez = (left == 0);
  int aez = (above == 0);
  int lea = (left == above);

  return vp8_sub_mv_ref_prob3[(aez << 2) | (lez << 1) | (lea)];
}

static void decode_split_mv(BOOL_DECODER *const bc, MODE_INFO *mi,
                            const MODE_INFO *left_mb, const MODE_INFO *above_mb,
                            MB_MODE_INFO *mbmi, int_mv best_mv,
                            MV_CONTEXT *const mvc, int mb_to_left_edge,
                            int mb_to_right_edge, int mb_to_top_edge,
                            int mb_to_bottom_edge) {
  int s; /* split configuration (16x8, 8x16, 8x8, 4x4) */
  int num_p;
  int j = 0;

  s = 3;
  num_p = 16;
  if (vp8_read(bc, 110)) {
    s = 2;
    num_p = 4;
    if (vp8_read(bc, 111)) {
      s = vp8_read(bc, 150);
      num_p = 2;
    }
  }

  do /* for each subset j */
  {
    int_mv leftmv, abovemv;
    int_mv blockmv;
    int k; /* first block in subset j */

    const vp8_prob *prob;
    k = vp8_mbsplit_offset[s][j];

    if (!(k & 3)) {
      /* On L edge, get from MB to left of us */
      if (left_mb->mbmi.mode != SPLITMV) {
        leftmv.as_int = left_mb->mbmi.mv.as_int;
      } else {
        leftmv.as_int = (left_mb->bmi + k + 4 - 1)->mv.as_int;
      }
    } else {
      leftmv.as_int = (mi->bmi + k - 1)->mv.as_int;
    }

    if (!(k >> 2)) {
      /* On top edge, get from MB above us */
      if (above_mb->mbmi.mode != SPLITMV) {
        abovemv.as_int = above_mb->mbmi.mv.as_int;
      } else {
        abovemv.as_int = (above_mb->bmi + k + 16 - 4)->mv.as_int;
      }
    } else {
      abovemv.as_int = (mi->bmi + k - 4)->mv.as_int;
    }

    prob = get_sub_mv_ref_prob(leftmv.as_int, abovemv.as_int);

    if (vp8_read(bc, prob[0])) {
      if (vp8_read(bc, prob[1])) {
        blockmv.as_int = 0;
        if (vp8_read(bc, prob[2])) {
          blockmv.as_mv.row = (short)(read_mvcomponent(bc, &mvc[0]) * 2);
          blockmv.as_mv.row =
              (short)(blockmv.as_mv.row + best_mv.as_mv.row);
          blockmv.as_mv.col = (short)(read_mvcomponent(bc, &mvc[1]) * 2);
          blockmv.as_mv.col =
              (short)(blockmv.as_mv.col + best_mv.as_mv.col);
        }
      } else {
        blockmv.as_int = abovemv.as_int;
      }
    } else {
      blockmv.as_int = leftmv.as_int;
    }

    mbmi->need_to_clamp_mvs = (uint8_t)(
        mbmi->need_to_clamp_mvs |
        vp8_check_mv_bounds(&blockmv, mb_to_left_edge, mb_to_right_edge,
                            mb_to_top_edge, mb_to_bottom_edge));

    {
      /* Fill (uniform) modes, mvs of jth subset.
       Must do it here because ensuing subsets can
       refer back to us via "left" or "above". */
      const unsigned char *fill_offset;
      unsigned int fill_count = mbsplit_fill_count[s];

      fill_offset =
          &mbsplit_fill_offset[s][(unsigned char)j * mbsplit_fill_count[s]];

      do {
        mi->bmi[*fill_offset].mv.as_int = blockmv.as_int;
        fill_offset++;
      } while (--fill_count);
    }

  } while (++j < num_p);

  mbmi->partitioning = (uint8_t)s;
}

static void read_mb_modes_mv(zvp8_ctx_impl *pbi, MODE_INFO *mi,
                             MB_MODE_INFO *mbmi) {
  BOOL_DECODER *const bc = &pbi->mbc[8];
  mbmi->ref_frame =
      (MV_REFERENCE_FRAME)vp8_read(bc, pbi->prob_intra);
  if (mbmi->ref_frame) { /* inter MB */
    enum { CNT_INTRA, CNT_NEAREST, CNT_NEAR, CNT_SPLITMV };
    int cnt[4];
    int *cntx = cnt;
    int_mv near_mvs[4];
    int_mv *nmv = near_mvs;
    const int mis = pbi->mb.mode_info_stride;
    const MODE_INFO *above = mi - mis;
    const MODE_INFO *left = mi - 1;
    const MODE_INFO *aboveleft = above - 1;
    int *ref_frame_sign_bias = pbi->ref_frame_sign_bias;

    mbmi->need_to_clamp_mvs = 0;

    if (vp8_read(bc, pbi->prob_last)) {
      mbmi->ref_frame = (MV_REFERENCE_FRAME)(2 + vp8_read(bc, pbi->prob_gf));
    }

    /* Zero accumulators */
    nmv[0].as_int = nmv[1].as_int = nmv[2].as_int = 0;
    cnt[0] = cnt[1] = cnt[2] = cnt[3] = 0;

    /* Process above */
    if (above->mbmi.ref_frame != INTRA_FRAME) {
      if (above->mbmi.mv.as_int) {
        (++nmv)->as_int = above->mbmi.mv.as_int;
        mv_bias(ref_frame_sign_bias[above->mbmi.ref_frame], mbmi->ref_frame,
                nmv, ref_frame_sign_bias);
        ++cntx;
      }

      *cntx += 2;
    }

    /* Process left */
    if (left->mbmi.ref_frame != INTRA_FRAME) {
      if (left->mbmi.mv.as_int) {
        int_mv this_mv;

        this_mv.as_int = left->mbmi.mv.as_int;
        mv_bias(ref_frame_sign_bias[left->mbmi.ref_frame], mbmi->ref_frame,
                &this_mv, ref_frame_sign_bias);

        if (this_mv.as_int != nmv->as_int) {
          (++nmv)->as_int = this_mv.as_int;
          ++cntx;
        }

        *cntx += 2;
      } else {
        cnt[CNT_INTRA] += 2;
      }
    }

    /* Process above left */
    if (aboveleft->mbmi.ref_frame != INTRA_FRAME) {
      if (aboveleft->mbmi.mv.as_int) {
        int_mv this_mv;

        this_mv.as_int = aboveleft->mbmi.mv.as_int;
        mv_bias(ref_frame_sign_bias[aboveleft->mbmi.ref_frame], mbmi->ref_frame,
                &this_mv, ref_frame_sign_bias);

        if (this_mv.as_int != nmv->as_int) {
          (++nmv)->as_int = this_mv.as_int;
          ++cntx;
        }

        *cntx += 1;
      } else {
        cnt[CNT_INTRA] += 1;
      }
    }

    if (vp8_read(bc, vp8_mode_contexts[cnt[CNT_INTRA]][0])) {
      /* If we have three distinct MV's ... */
      /* See if above-left MV can be merged with NEAREST */
      cnt[CNT_NEAREST] += ((cnt[CNT_SPLITMV] > 0) &
                           (nmv->as_int == near_mvs[CNT_NEAREST].as_int));

      /* Swap near and nearest if necessary */
      if (cnt[CNT_NEAR] > cnt[CNT_NEAREST]) {
        int tmp;
        tmp = cnt[CNT_NEAREST];
        cnt[CNT_NEAREST] = cnt[CNT_NEAR];
        cnt[CNT_NEAR] = tmp;
        tmp = (int)near_mvs[CNT_NEAREST].as_int;
        near_mvs[CNT_NEAREST].as_int = near_mvs[CNT_NEAR].as_int;
        near_mvs[CNT_NEAR].as_int = (uint32_t)tmp;
      }

      if (vp8_read(bc, vp8_mode_contexts[cnt[CNT_NEAREST]][1])) {
        if (vp8_read(bc, vp8_mode_contexts[cnt[CNT_NEAR]][2])) {
          int mb_to_top_edge;
          int mb_to_bottom_edge;
          int mb_to_left_edge;
          int mb_to_right_edge;
          MV_CONTEXT *const mvc = pbi->fc.mvc;
          int near_index;

          mb_to_top_edge = pbi->mb.mb_to_top_edge;
          mb_to_bottom_edge = pbi->mb.mb_to_bottom_edge;
          mb_to_top_edge -= LEFT_TOP_MARGIN;
          mb_to_bottom_edge += RIGHT_BOTTOM_MARGIN;
          mb_to_right_edge = pbi->mb.mb_to_right_edge;
          mb_to_right_edge += RIGHT_BOTTOM_MARGIN;
          mb_to_left_edge = pbi->mb.mb_to_left_edge;
          mb_to_left_edge -= LEFT_TOP_MARGIN;

          /* Use near_mvs[0] to store the "best" MV */
          near_index = CNT_INTRA + (cnt[CNT_NEAREST] >= cnt[CNT_INTRA]);

          vp8_clamp_mv2(&near_mvs[near_index], &pbi->mb);

          cnt[CNT_SPLITMV] =
              ((above->mbmi.mode == SPLITMV) + (left->mbmi.mode == SPLITMV)) *
                  2 +
              (aboveleft->mbmi.mode == SPLITMV);

          if (vp8_read(bc, vp8_mode_contexts[cnt[CNT_SPLITMV]][3])) {
            decode_split_mv(bc, mi, left, above, mbmi, near_mvs[near_index],
                            mvc, mb_to_left_edge, mb_to_right_edge,
                            mb_to_top_edge, mb_to_bottom_edge);
            mbmi->mv.as_int = mi->bmi[15].mv.as_int;
            mbmi->mode = SPLITMV;
            mbmi->is_4x4 = 1;
          } else {
            int_mv *const mbmi_mv = &mbmi->mv;
            read_mv(bc, &mbmi_mv->as_mv, (const MV_CONTEXT *)mvc);
            mbmi_mv->as_mv.row =
                (short)(mbmi_mv->as_mv.row + near_mvs[near_index].as_mv.row);
            mbmi_mv->as_mv.col =
                (short)(mbmi_mv->as_mv.col + near_mvs[near_index].as_mv.col);

            /* Don't need to check this on NEARMV and NEARESTMV
             * modes since those modes clamp the MV. The NEWMV mode
             * does not, so signal to the prediction stage whether
             * special handling may be required.
             */
            mbmi->need_to_clamp_mvs = (uint8_t)vp8_check_mv_bounds(
                mbmi_mv, mb_to_left_edge, mb_to_right_edge, mb_to_top_edge,
                mb_to_bottom_edge);
            mbmi->mode = NEWMV;
          }
        } else {
          mbmi->mode = NEARMV;
          mbmi->mv.as_int = near_mvs[CNT_NEAR].as_int;
          vp8_clamp_mv2(&mbmi->mv, &pbi->mb);
        }
      } else {
        mbmi->mode = NEARESTMV;
        mbmi->mv.as_int = near_mvs[CNT_NEAREST].as_int;
        vp8_clamp_mv2(&mbmi->mv, &pbi->mb);
      }
    } else {
      mbmi->mode = ZEROMV;
      mbmi->mv.as_int = 0;
    }
  } else {
    /* required for left and above block mv */
    mbmi->mv.as_int = 0;

    /* MB is intra coded */
    if ((mbmi->mode = (uint8_t)read_ymode(bc, pbi->fc.ymode_prob)) == B_PRED) {
      int j = 0;
      mbmi->is_4x4 = 1;
      do {
        mi->bmi[j].as_mode = read_bmode(bc, pbi->fc.bmode_prob);
      } while (++j < 16);
    }

    mbmi->uv_mode = (uint8_t)read_uv_mode(bc, pbi->fc.uv_mode_prob);
  }
}

static void read_mb_features(BOOL_DECODER *r, MB_MODE_INFO *mi,
                             MACROBLOCKD *x) {
  if (x->segmentation_enabled && x->update_mb_segmentation_map) {
    if (vp8_read(r, x->mb_segment_tree_probs[0])) {
      mi->segment_id = (uint8_t)(2 + vp8_read(r, x->mb_segment_tree_probs[2]));
    } else {
      mi->segment_id = (uint8_t)(vp8_read(r, x->mb_segment_tree_probs[1]));
    }
  }
}

static void decode_mb_mode_mvs(zvp8_ctx_impl *pbi, MODE_INFO *mi) {
  if (pbi->mb.update_mb_segmentation_map) {
    read_mb_features(&pbi->mbc[8], &mi->mbmi, &pbi->mb);
  } else if (pbi->frame_type == KEY_FRAME) {
    mi->mbmi.segment_id = 0;
  }

  if (pbi->mb_no_coeff_skip) {
    mi->mbmi.mb_skip_coeff =
        (uint8_t)vp8_read(&pbi->mbc[8], pbi->prob_skip_false);
  } else {
    mi->mbmi.mb_skip_coeff = 0;
  }

  mi->mbmi.is_4x4 = 0;
  if (pbi->frame_type == KEY_FRAME) {
    read_kf_modes(pbi, mi);
  } else {
    read_mb_modes_mv(pbi, mi, &mi->mbmi);
  }
}

static void vp8_decode_mode_mvs(zvp8_ctx_impl *pbi) {
  MODE_INFO *mi = pbi->mi;
  int mb_row = -1;
  int mb_to_right_edge_start;

  mb_mode_mv_init(pbi);

  pbi->mb.mb_to_top_edge = 0;
  pbi->mb.mb_to_bottom_edge = ((pbi->mb_rows - 1) * 16) << 3;
  mb_to_right_edge_start = ((pbi->mb_cols - 1) * 16) << 3;

  while (++mb_row < pbi->mb_rows) {
    int mb_col = -1;

    pbi->mb.mb_to_left_edge = 0;
    pbi->mb.mb_to_right_edge = mb_to_right_edge_start;

    while (++mb_col < pbi->mb_cols) {
      decode_mb_mode_mvs(pbi, mi);

      pbi->mb.mb_to_left_edge -= (16 << 3);
      pbi->mb.mb_to_right_edge -= (16 << 3);
      mi++; /* next macroblock */
    }
    pbi->mb.mb_to_top_edge -= (16 << 3);
    pbi->mb.mb_to_bottom_edge -= (16 << 3);

    mi++; /* skip left predictor each row */
  }
}

/* ================= decode_macroblock (decodeframe.c) ================= */

static void decode_macroblock(zvp8_ctx_impl *pbi, MACROBLOCKD *xd) {
  MB_PREDICTION_MODE mode;
  int i;

  if (xd->mode_info_context->mbmi.mb_skip_coeff) {
    vp8_reset_mb_tokens_context(xd);
  } else if (!vp8dx_bool_error(xd->current_bc)) {
    int eobtotal;
    eobtotal = vp8_decode_mb_tokens(pbi, xd);

    /* Special case:  Force the loopfilter to skip when eobtotal is zero */
    xd->mode_info_context->mbmi.mb_skip_coeff = (uint8_t)(eobtotal == 0);
  }

  mode = (MB_PREDICTION_MODE)xd->mode_info_context->mbmi.mode;

  if (xd->segmentation_enabled) zvp8_mb_init_dequantizer(pbi, xd);

  /* do prediction */
  if (xd->mode_info_context->mbmi.ref_frame == INTRA_FRAME) {
    vp8_build_intra_predictors_mbuv_s(
        xd, xd->recon_above[1], xd->recon_above[2], xd->recon_left[1],
        xd->recon_left[2], xd->recon_left_stride[1], xd->dst.u_buffer,
        xd->dst.v_buffer, xd->dst.uv_stride);

    if (mode != B_PRED) {
      vp8_build_intra_predictors_mby_s(
          xd, xd->recon_above[0], xd->recon_left[0], xd->recon_left_stride[0],
          xd->dst.y_buffer, xd->dst.y_stride);
    } else {
      short *DQC = xd->dequant_y1;
      int dst_stride = xd->dst.y_stride;

      /* clear out residual eob info */
      if (xd->mode_info_context->mbmi.mb_skip_coeff) zd_memset(xd->eobs, 0, 25);

      intra_prediction_down_copy(xd, xd->recon_above[0] + 16);

      for (i = 0; i < 16; ++i) {
        BLOCKD *b = &xd->block[i];
        unsigned char *dst = xd->dst.y_buffer + b->offset;
        B_PREDICTION_MODE b_mode = xd->mode_info_context->bmi[i].as_mode;
        unsigned char *Above = dst - dst_stride;
        unsigned char *yleft = dst - 1;
        int left_stride = dst_stride;
        unsigned char top_left = Above[-1];

        vp8_intra4x4_predict(Above, yleft, left_stride, b_mode, dst, dst_stride,
                             top_left);

        if (xd->eobs[i]) {
          if (xd->eobs[i] > 1) {
            vp8_dequant_idct_add(b->qcoeff, DQC, dst, dst_stride);
          } else {
            vp8_dc_only_idct_add((short)(b->qcoeff[0] * DQC[0]), dst,
                                 dst_stride, dst, dst_stride);
            zd_memset(b->qcoeff, 0, 2 * sizeof(b->qcoeff[0]));
          }
        }
      }
    }
  } else {
    vp8_build_inter_predictors_mb(xd);
  }

  if (!xd->mode_info_context->mbmi.mb_skip_coeff) {
    /* dequantization and idct */
    if (mode != B_PRED) {
      short *DQC = xd->dequant_y1;

      if (mode != SPLITMV) {
        BLOCKD *b = &xd->block[24];

        /* do 2nd order transform on the dc block */
        if (xd->eobs[24] > 1) {
          vp8_dequantize_b(b, xd->dequant_y2);

          vp8_short_inv_walsh4x4(&b->dqcoeff[0], xd->qcoeff);
          zd_memset(b->qcoeff, 0, 16 * sizeof(b->qcoeff[0]));
        } else {
          b->dqcoeff[0] = (short)(b->qcoeff[0] * xd->dequant_y2[0]);
          vp8_short_inv_walsh4x4_1(&b->dqcoeff[0], xd->qcoeff);
          zd_memset(b->qcoeff, 0, 2 * sizeof(b->qcoeff[0]));
        }

        /* override the dc dequant constant in order to preserve the
         * dc components
         */
        DQC = xd->dequant_y1_dc;
      }

      vp8_dequant_idct_add_y_block(xd->qcoeff, DQC, xd->dst.y_buffer,
                                   xd->dst.y_stride, xd->eobs);
    }

    vp8_dequant_idct_add_uv_block(xd->qcoeff + 16 * 16, xd->dequant_uv,
                                  xd->dst.u_buffer, xd->dst.v_buffer,
                                  xd->dst.uv_stride, xd->eobs + 16);
  }
}

/* ================= frame header + rows (decodeframe.c) ================= */

static int get_delta_q(BOOL_DECODER *bc, int prev, int *q_update) {
  int ret_val = 0;

  if (vp8_read_bit(bc)) {
    ret_val = vp8_read_literal(bc, 4);

    if (vp8_read_bit(bc)) ret_val = -ret_val;
  }

  /* Trigger a quantizer update if the delta-q value has changed */
  if (ret_val != prev) *q_update = 1;

  return ret_val;
}

static unsigned int read_partition_size(const unsigned char *cx_size) {
  return (unsigned int)(cx_size[0] + (cx_size[1] << 8) + (cx_size[2] << 16));
}

static int read_is_valid(const unsigned char *start, size_t len,
                         const unsigned char *end) {
  return len != 0 && end > start && len <= (size_t)(end - start);
}

/* Token partition setup: token_part_sizes points at the 3-byte partition
 * sizes inside the first partition's tail.  Returns 0 or -ZD_E*. */
static int setup_token_decoder(zvp8_ctx_impl *pbi, const unsigned char *data0,
                               unsigned int data0_sz,
                               const unsigned char *token_part_sizes) {
  BOOL_DECODER *bool_decoder = &pbi->mbc[0];
  unsigned int partition_idx;
  unsigned int num_token_partitions;
  const unsigned char *first_fragment_end = data0 + data0_sz;
  const unsigned char *frag_start;
  unsigned int remaining;

  {
    int mtp = vp8_read_literal(&pbi->mbc[8], 2);
    if (!vp8dx_bool_error(&pbi->mbc[8])) {
      pbi->multi_token_partition = mtp;
    }
  }
  num_token_partitions = 1u << pbi->multi_token_partition;

  /* The token partitions follow the first partition + the size fields. */
  frag_start = token_part_sizes + 3 * (num_token_partitions - 1);
  if (first_fragment_end < frag_start) return -ZD_EINVAL;
  remaining = (unsigned int)(first_fragment_end - frag_start);

  for (partition_idx = 1; partition_idx < num_token_partitions;
       ++partition_idx) {
    unsigned int partition_size;
    const unsigned char *size_ptr = token_part_sizes + 3 * (partition_idx - 1);

    if (!read_is_valid(size_ptr, 3, first_fragment_end)) return -ZD_EINVAL;
    partition_size = read_partition_size(size_ptr);

    if (partition_size == 0 || partition_size > remaining) return -ZD_EINVAL;

    if (vp8dx_start_decode(bool_decoder, frag_start, partition_size))
      return -ZD_EINVAL;

    frag_start += partition_size;
    remaining -= partition_size;
    bool_decoder++;
  }

  /* Last partition consumes the rest (must be non-empty). */
  if (remaining == 0) return -ZD_EINVAL;
  if (vp8dx_start_decode(bool_decoder, frag_start, remaining))
    return -ZD_EINVAL;

  return 0;
}

static void init_frame(zvp8_ctx_impl *pbi) {
  MACROBLOCKD *const xd = &pbi->mb;

  if (pbi->frame_type == KEY_FRAME) {
    /* Various keyframe initializations */
    zd_memcpy(pbi->fc.mvc, vp8_default_mv_context,
              sizeof(vp8_default_mv_context));

    zd_memcpy(pbi->fc.ymode_prob, vp8_ymode_prob, sizeof(vp8_ymode_prob));
    zd_memcpy(pbi->fc.uv_mode_prob, vp8_uv_mode_prob, sizeof(vp8_uv_mode_prob));
    zd_memcpy(pbi->fc.bmode_prob, vp8_bmode_prob, sizeof(vp8_bmode_prob));
    zd_memcpy(pbi->fc.sub_mv_ref_prob, sub_mv_ref_prob,
              sizeof(sub_mv_ref_prob));

    zd_memcpy(pbi->fc.coef_probs, default_coef_probs,
              sizeof(default_coef_probs));

    /* reset the segment feature data to 0 with delta coding (Default state) */
    zd_memset(xd->segment_feature_data, 0, sizeof(xd->segment_feature_data));
    xd->mb_segment_abs_delta = SEGMENT_DELTADATA;

    /* reset the mode ref deltasa for loop filter */
    zd_memset(xd->ref_lf_deltas, 0, sizeof(xd->ref_lf_deltas));
    zd_memset(xd->mode_lf_deltas, 0, sizeof(xd->mode_lf_deltas));

    /* All buffers are implicitly updated on key frames. */
    pbi->refresh_golden_frame = 1;
    pbi->refresh_alt_ref_frame = 1;
    pbi->copy_buffer_to_gf = 0;
    pbi->copy_buffer_to_arf = 0;

    pbi->ref_frame_sign_bias[GOLDEN_FRAME] = 0;
    pbi->ref_frame_sign_bias[ALTREF_FRAME] = 0;
  } else {
    /* To enable choice of different interploation filters */
    if (!pbi->use_bilinear_mc_filter) {
      xd->subpixel_predict = vp8_sixtap_predict4x4;
      xd->subpixel_predict8x4 = vp8_sixtap_predict8x4;
      xd->subpixel_predict8x8 = vp8_sixtap_predict8x8;
      xd->subpixel_predict16x16 = vp8_sixtap_predict16x16;
    } else {
      xd->subpixel_predict = vp8_bilinear_predict4x4;
      xd->subpixel_predict8x4 = vp8_bilinear_predict8x4;
      xd->subpixel_predict8x8 = vp8_bilinear_predict8x8;
      xd->subpixel_predict16x16 = vp8_bilinear_predict16x16;
    }
  }

  xd->left_context = &pbi->left_context;
  xd->mode_info_context = pbi->mi;
  xd->frame_type = pbi->frame_type;
  xd->mode_info_context->mbmi.mode = DC_PRED;
  xd->mode_info_stride = pbi->mode_info_stride;
  xd->corrupted = 0;

  xd->fullpixel_mask = ~0;
  if (pbi->full_pixel) xd->fullpixel_mask = ~7;
}

static void decode_mb_rows(zvp8_ctx_impl *pbi) {
  MACROBLOCKD *const xd = &pbi->mb;

  MODE_INFO *lf_mic = xd->mode_info_context;

  int ibc = 0;
  int num_part = 1 << pbi->multi_token_partition;

  int recon_yoffset, recon_uvoffset;
  int mb_row, mb_col;
  int mb_idx = 0;

  YV12 *yv12_fb_new = pbi->dec_fb_ref[INTRA_FRAME];

  int recon_y_stride = yv12_fb_new->y_stride;
  int recon_uv_stride = yv12_fb_new->uv_stride;

  unsigned char *ref_buffer[MAX_REF_FRAMES][3];
  unsigned char *dst_buffer[3];
  unsigned char *lf_dst[3];
  unsigned char *eb_dst[3];
  int i;

  for (i = 1; i < MAX_REF_FRAMES; ++i) {
    YV12 *this_fb = pbi->dec_fb_ref[i];

    ref_buffer[i][0] = this_fb->y_buffer;
    ref_buffer[i][1] = this_fb->u_buffer;
    ref_buffer[i][2] = this_fb->v_buffer;
  }

  /* Set up the buffer pointers */
  eb_dst[0] = lf_dst[0] = dst_buffer[0] = yv12_fb_new->y_buffer;
  eb_dst[1] = lf_dst[1] = dst_buffer[1] = yv12_fb_new->u_buffer;
  eb_dst[2] = lf_dst[2] = dst_buffer[2] = yv12_fb_new->v_buffer;

  xd->up_available = 0;

  /* Initialize the loop filter for this frame. */
  if (pbi->filter_level)
    vp8_loop_filter_frame_init(pbi, xd, pbi->filter_level);

  vp8_setup_intra_recon_top_line(yv12_fb_new);

  /* Decode the individual macro block */
  for (mb_row = 0; mb_row < pbi->mb_rows; ++mb_row) {
    if (num_part > 1) {
      xd->current_bc = &pbi->mbc[ibc];
      ibc++;

      if (ibc == num_part) ibc = 0;
    }

    recon_yoffset = mb_row * recon_y_stride * 16;
    recon_uvoffset = mb_row * recon_uv_stride * 8;

    /* reset contexts */
    xd->above_context = pbi->above_context;
    zd_memset(xd->left_context, 0, sizeof(ENTROPY_CONTEXT_PLANES));

    xd->left_available = 0;

    xd->mb_to_top_edge = -((mb_row * 16) << 3);
    xd->mb_to_bottom_edge = ((pbi->mb_rows - 1 - mb_row) * 16) << 3;

    xd->recon_above[0] = dst_buffer[0] + recon_yoffset;
    xd->recon_above[1] = dst_buffer[1] + recon_uvoffset;
    xd->recon_above[2] = dst_buffer[2] + recon_uvoffset;

    xd->recon_left[0] = xd->recon_above[0] - 1;
    xd->recon_left[1] = xd->recon_above[1] - 1;
    xd->recon_left[2] = xd->recon_above[2] - 1;

    xd->recon_above[0] -= xd->dst.y_stride;
    xd->recon_above[1] -= xd->dst.uv_stride;
    xd->recon_above[2] -= xd->dst.uv_stride;

    xd->recon_left_stride[0] = xd->dst.y_stride;
    xd->recon_left_stride[1] = xd->dst.uv_stride;

    setup_intra_recon_left(xd->recon_left[0], xd->recon_left[1],
                           xd->recon_left[2], xd->dst.y_stride,
                           xd->dst.uv_stride);

    for (mb_col = 0; mb_col < pbi->mb_cols; ++mb_col) {
      xd->mb_to_left_edge = -((mb_col * 16) << 3);
      xd->mb_to_right_edge = ((pbi->mb_cols - 1 - mb_col) * 16) << 3;

      xd->dst.y_buffer = dst_buffer[0] + recon_yoffset;
      xd->dst.u_buffer = dst_buffer[1] + recon_uvoffset;
      xd->dst.v_buffer = dst_buffer[2] + recon_uvoffset;

      if (xd->mode_info_context->mbmi.ref_frame >= LAST_FRAME) {
        const MV_REFERENCE_FRAME ref =
            (MV_REFERENCE_FRAME)xd->mode_info_context->mbmi.ref_frame;
        xd->pre.y_buffer = ref_buffer[ref][0] + recon_yoffset;
        xd->pre.u_buffer = ref_buffer[ref][1] + recon_uvoffset;
        xd->pre.v_buffer = ref_buffer[ref][2] + recon_uvoffset;
      } else {
        /* ref_frame is INTRA_FRAME, pre buffer should not be used. */
        xd->pre.y_buffer = 0;
        xd->pre.u_buffer = 0;
        xd->pre.v_buffer = 0;
      }

      /* propagate errors from reference frames */
      xd->corrupted |= pbi->yv12_fb_corrupt[xd->mode_info_context->mbmi.ref_frame];

      decode_macroblock(pbi, xd);

      mb_idx++;
      (void)mb_idx;
      xd->left_available = 1;

      /* check if the boolean decoder has suffered an error */
      xd->corrupted |= vp8dx_bool_error(xd->current_bc);

      xd->recon_above[0] += 16;
      xd->recon_above[1] += 8;
      xd->recon_above[2] += 8;
      xd->recon_left[0] += 16;
      xd->recon_left[1] += 8;
      xd->recon_left[2] += 8;

      recon_yoffset += 16;
      recon_uvoffset += 8;

      ++xd->mode_info_context; /* next mb */

      xd->above_context++;
    }

    /* adjust to the next row of mbs */
    vp8_extend_mb_row(yv12_fb_new, xd->dst.y_buffer + 16, xd->dst.u_buffer + 8,
                      xd->dst.v_buffer + 8);

    ++xd->mode_info_context; /* skip prediction column */
    xd->up_available = 1;

    if (pbi->filter_level) {
      if (mb_row > 0) {
        if (pbi->filter_type == NORMAL_LOOPFILTER) {
          vp8_loop_filter_row_normal(pbi, lf_mic, mb_row - 1, recon_y_stride,
                                     recon_uv_stride, lf_dst[0], lf_dst[1],
                                     lf_dst[2]);
        } else {
          vp8_loop_filter_row_simple(pbi, lf_mic, mb_row - 1, recon_y_stride,
                                     lf_dst[0]);
        }
        if (mb_row > 1) {
          yv12_extend_frame_left_right(yv12_fb_new, eb_dst[0], eb_dst[1],
                                       eb_dst[2]);

          eb_dst[0] += recon_y_stride * 16;
          eb_dst[1] += recon_uv_stride * 8;
          eb_dst[2] += recon_uv_stride * 8;
        }

        lf_dst[0] += recon_y_stride * 16;
        lf_dst[1] += recon_uv_stride * 8;
        lf_dst[2] += recon_uv_stride * 8;
        lf_mic += pbi->mb_cols;
        lf_mic++; /* Skip border mb */
      }
    } else {
      if (mb_row > 0) {
        yv12_extend_frame_left_right(yv12_fb_new, eb_dst[0], eb_dst[1],
                                     eb_dst[2]);
        eb_dst[0] += recon_y_stride * 16;
        eb_dst[1] += recon_uv_stride * 8;
        eb_dst[2] += recon_uv_stride * 8;
      }
    }
  }

  if (pbi->filter_level) {
    if (pbi->filter_type == NORMAL_LOOPFILTER) {
      vp8_loop_filter_row_normal(pbi, lf_mic, mb_row - 1, recon_y_stride,
                                 recon_uv_stride, lf_dst[0], lf_dst[1],
                                 lf_dst[2]);
    } else {
      vp8_loop_filter_row_simple(pbi, lf_mic, mb_row - 1, recon_y_stride,
                                 lf_dst[0]);
    }

    yv12_extend_frame_left_right(yv12_fb_new, eb_dst[0], eb_dst[1], eb_dst[2]);
    eb_dst[0] += recon_y_stride * 16;
    eb_dst[1] += recon_uv_stride * 8;
    eb_dst[2] += recon_uv_stride * 8;
  }
  yv12_extend_frame_left_right(yv12_fb_new, eb_dst[0], eb_dst[1], eb_dst[2]);
  yv12_extend_frame_top(yv12_fb_new);
  yv12_extend_frame_bottom(yv12_fb_new);
}

/* ================= frame decode (vp8_decode_frame) ================= */

static void zvp8_setup_version(zvp8_ctx_impl *pbi) {
  switch (pbi->version) {
    case 0:
      pbi->filter_type = NORMAL_LOOPFILTER;
      pbi->use_bilinear_mc_filter = 0;
      pbi->full_pixel = 0;
      break;
    case 1:
      pbi->filter_type = SIMPLE_LOOPFILTER;
      pbi->use_bilinear_mc_filter = 1;
      pbi->full_pixel = 0;
      break;
    case 2:
      pbi->filter_type = NORMAL_LOOPFILTER;
      pbi->use_bilinear_mc_filter = 1;
      pbi->full_pixel = 0;
      break;
    case 3:
      pbi->filter_type = SIMPLE_LOOPFILTER;
      pbi->use_bilinear_mc_filter = 1;
      pbi->full_pixel = 1;
      break;
    default:
      pbi->filter_type = NORMAL_LOOPFILTER;
      pbi->use_bilinear_mc_filter = 0;
      pbi->full_pixel = 0;
      break;
  }
}

/* returns 0, or -ZD_E* on structural error; frame corruption is reported
 * through pbi->corrupted */
static int zvp8_decode_frame(zvp8_ctx_impl *pbi, const unsigned char *data,
                             unsigned int data_sz) {
  BOOL_DECODER *const bc = &pbi->mbc[8];
  MACROBLOCKD *const xd = &pbi->mb;
  const unsigned char *data_end = data + data_sz;
  int first_partition_length_in_bytes;

  int i, j, k, l;
  int prev_independent_partitions_dummy;
  (void)prev_independent_partitions_dummy;

  YV12 *yv12_fb_new = pbi->dec_fb_ref[INTRA_FRAME];

  xd->corrupted = 0;
  yv12_fb_new->corrupted = 0;

  if (data_end - data < 3) return -ZD_EINVAL;

  {
    const unsigned char *clear = data;

    pbi->frame_type = (FRAME_TYPE)(clear[0] & 1);
    pbi->version = (clear[0] >> 1) & 7;
    pbi->show_frame = (clear[0] >> 4) & 1;
    first_partition_length_in_bytes =
        (clear[0] | (clear[1] << 8) | (clear[2] << 16)) >> 5;

    if (first_partition_length_in_bytes == 0) return -ZD_EINVAL;

    data += 3;

    zvp8_setup_version(pbi);

    if (pbi->frame_type == KEY_FRAME) {
      if (data_end - data < 7) return -ZD_EINVAL;

      /* vet via sync code */
      if (clear[3] != 0x9d || clear[4] != 0x01 || clear[5] != 0x2a)
        return -ZD_EINVAL;

      pbi->width = (clear[6] | (clear[7] << 8)) & 0x3fff;
      pbi->horiz_scale = clear[7] >> 6;
      pbi->height = (clear[8] | (clear[9] << 8)) & 0x3fff;
      pbi->vert_scale = clear[9] >> 6;
      data += 7;

      if (pbi->width == 0 || pbi->height == 0) return -ZD_EINVAL;
      if (pbi->width > ZVPX_MAX_W || pbi->height > ZVPX_MAX_H)
        return -ZD_EOVERFLOW;

      /* Grid + buffer geometry (vp8_alloc_frame_buffers equivalent). */
      {
        int aw = (pbi->width + 15) & ~15;
        int ah = (pbi->height + 15) & ~15;
        int fi;

        pbi->mb_rows = ah >> 4;
        pbi->mb_cols = aw >> 4;
        pbi->MBs = pbi->mb_rows * pbi->mb_cols;
        pbi->mode_info_stride = pbi->mb_cols + 1;
        pbi->mi = pbi->mip + pbi->mode_info_stride + 1;

        for (fi = 0; fi < 4; ++fi) {
          pbi->yv12_fb[fi].y_width = aw;
          pbi->yv12_fb[fi].y_height = ah;
          pbi->yv12_fb[fi].uv_width = aw >> 1;
          pbi->yv12_fb[fi].uv_height = ah >> 1;
        }
      }
    }
  }
  if ((!pbi->decoded_key_frame && pbi->frame_type != KEY_FRAME)) {
    return -ZD_ESTATE;
  }

  if (data_end - data < first_partition_length_in_bytes) return -ZD_EINVAL;

  init_frame(pbi);

  /* Frame buffer struct views (strides/geometry) + block offsets. */
  pbi->mb.pre = *pbi->dec_fb_ref[LAST_FRAME];
  pbi->mb.dst = *pbi->dec_fb_ref[INTRA_FRAME];
  vp8_build_block_doffsets(&pbi->mb);

  if (vp8dx_start_decode(bc, data, (unsigned int)(data_end - data)))
    return -ZD_EINVAL;

  if (pbi->frame_type == KEY_FRAME) {
    (void)vp8_read_bit(bc); /* colorspace */
    pbi->clamp_type = vp8_read_bit(bc);
  }

  /* Is segmentation enabled */
  xd->segmentation_enabled = (unsigned char)vp8_read_bit(bc);

  if (xd->segmentation_enabled) {
    xd->update_mb_segmentation_map = (unsigned char)vp8_read_bit(bc);
    xd->update_mb_segmentation_data = (unsigned char)vp8_read_bit(bc);

    if (xd->update_mb_segmentation_data) {
      xd->mb_segment_abs_delta = (unsigned char)vp8_read_bit(bc);

      zd_memset(xd->segment_feature_data, 0, sizeof(xd->segment_feature_data));

      for (i = 0; i < MB_LVL_MAX; ++i) {
        for (j = 0; j < MAX_MB_SEGMENTS; ++j) {
          if (vp8_read_bit(bc)) {
            xd->segment_feature_data[i][j] =
                (signed char)vp8_read_literal(bc, vp8_mb_feature_data_bits[i]);

            if (vp8_read_bit(bc)) {
              xd->segment_feature_data[i][j] =
                  (signed char)(-xd->segment_feature_data[i][j]);
            }
          } else {
            xd->segment_feature_data[i][j] = 0;
          }
        }
      }
    }

    if (xd->update_mb_segmentation_map) {
      zd_memset(xd->mb_segment_tree_probs, 255,
                sizeof(xd->mb_segment_tree_probs));

      for (i = 0; i < MB_FEATURE_TREE_PROBS; ++i) {
        if (vp8_read_bit(bc)) {
          xd->mb_segment_tree_probs[i] = (vp8_prob)vp8_read_literal(bc, 8);
        }
      }
    }
  } else {
    xd->update_mb_segmentation_map = 0;
    xd->update_mb_segmentation_data = 0;
  }

  /* Read the loop filter level and type */
  pbi->filter_type = vp8_read_bit(bc);
  pbi->filter_level = vp8_read_literal(bc, 6);
  pbi->sharpness_level = vp8_read_literal(bc, 3);

  /* Read in loop filter deltas applied at the MB level based on mode or ref
   * frame. */
  xd->mode_ref_lf_delta_update = 0;
  xd->mode_ref_lf_delta_enabled = (unsigned char)vp8_read_bit(bc);

  if (xd->mode_ref_lf_delta_enabled) {
    xd->mode_ref_lf_delta_update = (unsigned char)vp8_read_bit(bc);

    if (xd->mode_ref_lf_delta_update) {
      for (i = 0; i < MAX_REF_LF_DELTAS; ++i) {
        if (vp8_read_bit(bc)) {
          xd->ref_lf_deltas[i] = (signed char)vp8_read_literal(bc, 6);

          if (vp8_read_bit(bc)) {
            xd->ref_lf_deltas[i] = (signed char)(xd->ref_lf_deltas[i] * -1);
          }
        }
      }

      for (i = 0; i < MAX_MODE_LF_DELTAS; ++i) {
        if (vp8_read_bit(bc)) {
          xd->mode_lf_deltas[i] = (signed char)vp8_read_literal(bc, 6);

          if (vp8_read_bit(bc)) {
            xd->mode_lf_deltas[i] = (signed char)(xd->mode_lf_deltas[i] * -1);
          }
        }
      }
    }
  }

  /* token partitions live after the first partition */
  {
    int rc = setup_token_decoder(
        pbi, data, (unsigned int)(data_end - data),
        data + first_partition_length_in_bytes);
    if (rc) return rc;
  }

  xd->current_bc = &pbi->mbc[0];

  /* Read the default quantizers. */
  {
    int Q, q_update;

    Q = vp8_read_literal(bc, 7); /* AC 1st order Q = default */
    pbi->base_qindex = Q;
    q_update = 0;
    pbi->y1dc_delta_q = get_delta_q(bc, pbi->y1dc_delta_q, &q_update);
    pbi->y2dc_delta_q = get_delta_q(bc, pbi->y2dc_delta_q, &q_update);
    pbi->y2ac_delta_q = get_delta_q(bc, pbi->y2ac_delta_q, &q_update);
    pbi->uvdc_delta_q = get_delta_q(bc, pbi->uvdc_delta_q, &q_update);
    pbi->uvac_delta_q = get_delta_q(bc, pbi->uvac_delta_q, &q_update);

    if (q_update) zvp8_cx_init_de_quantizer(pbi);

    /* MB level dequantizer setup */
    zvp8_mb_init_dequantizer(pbi, &pbi->mb);
  }

  if (pbi->frame_type != KEY_FRAME) {
    pbi->refresh_golden_frame = vp8_read_bit(bc);
    pbi->refresh_alt_ref_frame = vp8_read_bit(bc);

    pbi->copy_buffer_to_gf = 0;
    if (!pbi->refresh_golden_frame) {
      pbi->copy_buffer_to_gf = vp8_read_literal(bc, 2);
    }

    pbi->copy_buffer_to_arf = 0;
    if (!pbi->refresh_alt_ref_frame) {
      pbi->copy_buffer_to_arf = vp8_read_literal(bc, 2);
    }

    pbi->ref_frame_sign_bias[GOLDEN_FRAME] = vp8_read_bit(bc);
    pbi->ref_frame_sign_bias[ALTREF_FRAME] = vp8_read_bit(bc);
  }

  pbi->refresh_entropy_probs = vp8_read_bit(bc);
  if (pbi->refresh_entropy_probs == 0) {
    pbi->lfc = pbi->fc;
  }

  pbi->refresh_last_frame =
      (pbi->frame_type == KEY_FRAME || vp8_read_bit(bc));

  {
    /* read coef probability tree */
    for (i = 0; i < BLOCK_TYPES; ++i) {
      for (j = 0; j < COEF_BANDS; ++j) {
        for (k = 0; k < PREV_COEF_CONTEXTS; ++k) {
          for (l = 0; l < ENTROPY_NODES; ++l) {
            vp8_prob *const p = pbi->fc.coef_probs[i][j][k] + l;

            if (vp8_read(bc, vp8_coef_update_probs[i][j][k][l])) {
              *p = (vp8_prob)vp8_read_literal(bc, 8);
            }
          }
        }
      }
    }
  }

  /* clear out the coeff buffer */
  zd_memset(xd->qcoeff, 0, sizeof(xd->qcoeff));

  vp8_decode_mode_mvs(pbi);
  if (vp8dx_bool_error(bc)) {
    /* mode/mv partition overread: frame is corrupt */
    xd->corrupted = 1;
  }

  zd_memset(pbi->above_context, 0,
            sizeof(ENTROPY_CONTEXT_PLANES) * (size_t)pbi->mb_cols);

  decode_mb_rows(pbi);

  /* Collect information about decoder corruption. */
  {
    int corrupt = vp8dx_bool_error(bc);
    corrupt |= xd->corrupted;

    if (!pbi->decoded_key_frame) {
      if (pbi->frame_type == KEY_FRAME && !corrupt) {
        pbi->decoded_key_frame = 1;
      } else {
        return -ZD_ESTATE;
      }
    }

    pbi->corrupted = corrupt;
    yv12_fb_new->corrupted = corrupt;
  }

  if (pbi->refresh_entropy_probs == 0) {
    pbi->fc = pbi->lfc;
  }

  return 0;
}

/* ================= reference buffer management (onyxd_if.c) ================= */

static int get_free_fb(zvp8_ctx_impl *cm) {
  int i;
  for (i = 0; i < 4; ++i) {
    if (cm->fb_idx_ref_cnt[i] == 0) break;
  }
  if (i == 4) return -1;
  cm->fb_idx_ref_cnt[i] = 1;
  return i;
}

static void ref_cnt_fb(int *buf, int *idx, int new_idx) {
  if (buf[*idx] > 0) buf[*idx]--;

  *idx = new_idx;

  buf[new_idx]++;
}

static int swap_frame_buffers(zvp8_ctx_impl *cm) {
  if (cm->copy_buffer_to_arf) {
    int new_fb;

    if (cm->copy_buffer_to_arf == 1) {
      new_fb = cm->lst_fb_idx;
    } else if (cm->copy_buffer_to_arf == 2) {
      new_fb = cm->gld_fb_idx;
    } else {
      return -1;
    }

    ref_cnt_fb(cm->fb_idx_ref_cnt, &cm->alt_fb_idx, new_fb);
  }

  if (cm->copy_buffer_to_gf) {
    int new_fb;

    if (cm->copy_buffer_to_gf == 1) {
      new_fb = cm->lst_fb_idx;
    } else if (cm->copy_buffer_to_gf == 2) {
      new_fb = cm->alt_fb_idx;
    } else {
      return -1;
    }

    ref_cnt_fb(cm->fb_idx_ref_cnt, &cm->gld_fb_idx, new_fb);
  }

  if (cm->refresh_golden_frame) {
    ref_cnt_fb(cm->fb_idx_ref_cnt, &cm->gld_fb_idx, cm->new_fb_idx);
  }

  if (cm->refresh_alt_ref_frame) {
    ref_cnt_fb(cm->fb_idx_ref_cnt, &cm->alt_fb_idx, cm->new_fb_idx);
  }

  if (cm->refresh_last_frame) {
    ref_cnt_fb(cm->fb_idx_ref_cnt, &cm->lst_fb_idx, cm->new_fb_idx);

    cm->frame_to_show = &cm->yv12_fb[cm->lst_fb_idx];
  } else {
    cm->frame_to_show = &cm->yv12_fb[cm->new_fb_idx];
  }

  cm->fb_idx_ref_cnt[cm->new_fb_idx]--;

  return 0;
}

/* ================= public API ================= */

static void init_framebuf(zvp8_ctx_impl *z, int idx, uint8_t *storage) {
  YV12 *f = &z->yv12_fb[idx];
  f->storage = storage;
  f->y_stride = ZVPX_FB_YSTRIDE;
  f->uv_stride = ZVPX_FB_UVSTRIDE;
  f->border = ZVPX_BORDER;
  f->y_buffer = storage + (ZVPX_BORDER * ZVPX_FB_YSTRIDE) + ZVPX_BORDER;
  f->u_buffer = storage + ZVPX_FB_YPLANE +
                (ZVPX_BORDER / 2) * ZVPX_FB_UVSTRIDE + ZVPX_BORDER / 2;
  f->v_buffer = f->u_buffer + ZVPX_FB_UVPLANE;
  f->corrupted = 0;
}

int zvpx_init(struct zvpx_ctx *ctx) {
  zvp8_ctx_impl *z;
  int i;

  if (!ctx) return -ZD_EINVAL;
  z = (zvp8_ctx_impl *)(void *)ctx->storage;

  zd_memset(z, 0, sizeof(*z));

  for (i = 0; i < 4; ++i) {
    init_framebuf(z, i, z->fb[i]);
    z->fb_idx_ref_cnt[i] = 0;
  }
  z->new_fb_idx = 0;
  z->lst_fb_idx = 1;
  z->gld_fb_idx = 2;
  z->alt_fb_idx = 3;

  /* Grid geometry is set on the first key frame (in zvp8_decode_frame). */
  vp8_setup_block_dptrs(&z->mb);

  /* Quant tables for default deltas (refreshed on first frame). */
  z->y1dc_delta_q = 0;
  z->y2dc_delta_q = 0;
  z->y2ac_delta_q = 0;
  z->uvdc_delta_q = 0;
  z->uvac_delta_q = 0;
  zvp8_cx_init_de_quantizer(z);

  vp8_loop_filter_init(z);

  z->inited_ok = 1;
  return 0;
}

int zvpx_decode(struct zvpx_ctx *ctx, const uint8_t *data, uint32_t size) {
  zvp8_ctx_impl *z;
  int rc;

  if (!ctx || !data || size < 3) return -ZD_EINVAL;
  z = (zvp8_ctx_impl *)(void *)ctx->storage;
  if (!z->inited_ok) return -ZD_EINVAL;

  /* Reference slot for the new frame. */
  z->new_fb_idx = get_free_fb(z);
  if (z->new_fb_idx < 0) return -ZD_EBUSY;

  z->dec_fb_ref[INTRA_FRAME] = &z->yv12_fb[z->new_fb_idx];
  z->dec_fb_ref[LAST_FRAME] = &z->yv12_fb[z->lst_fb_idx];
  z->dec_fb_ref[GOLDEN_FRAME] = &z->yv12_fb[z->gld_fb_idx];
  z->dec_fb_ref[ALTREF_FRAME] = &z->yv12_fb[z->alt_fb_idx];

  {
    int i;
    for (i = 0; i < MAX_REF_FRAMES; ++i) {
      z->yv12_fb_corrupt[i] = z->yv12_fb
          [(i == INTRA_FRAME)
               ? z->new_fb_idx
               : (i == LAST_FRAME
                      ? z->lst_fb_idx
                      : (i == GOLDEN_FRAME ? z->gld_fb_idx : z->alt_fb_idx))]
              .corrupted;
    }
  }

  rc = zvp8_decode_frame(z, data, size);
  if (rc) {
    z->fb_idx_ref_cnt[z->new_fb_idx]--;
    return rc;
  }

  if (swap_frame_buffers(z)) {
    z->fb_idx_ref_cnt[z->new_fb_idx]--;
    return -ZD_EINVAL;
  }

  if (z->corrupted) {
    /* Pixels decoded but the stream overread: fail closed. */
    return -ZD_EINVAL;
  }

  if (z->show_frame) {
    YV12 *f = z->frame_to_show;
    z->last_view.w = (uint16_t)z->width;
    z->last_view.h = (uint16_t)z->height;
    z->last_view.y = f->y_buffer;
    z->last_view.u = f->u_buffer;
    z->last_view.v = f->v_buffer;
    z->last_view.y_stride = f->y_stride;
    z->last_view.uv_stride = f->uv_stride;
    z->last_view.keyframe = (uint8_t)(z->frame_type == KEY_FRAME);
  }

  return 0;
}

int zvpx_get_frame(const struct zvpx_ctx *ctx, struct zvpx_frame *out) {
  const zvp8_ctx_impl *z = (const zvp8_ctx_impl *)(const void *)ctx->storage;

  if (!z->inited_ok || !z->last_view.w) return -ZD_ESTATE;
  if (out) *out = z->last_view;
  return 0;
}

int zvpx_to_rgba(const struct zvpx_ctx *ctx, uint8_t *out, uint32_t cap) {
  const zvp8_ctx_impl *z;
  const struct zvpx_frame *f;
  uint32_t need;
  int row, col;

  if (!ctx || !out) return -ZD_EINVAL;
  z = (const zvp8_ctx_impl *)(const void *)ctx->storage;
  f = &z->last_view;
  if (!z->inited_ok || !f->w) return -ZD_ESTATE;
  need = (uint32_t)f->w * (uint32_t)f->h * 4u;
  if (!out || cap < need) return -ZD_EINVAL;

  for (row = 0; row < f->h; ++row) {
    const uint8_t *y = f->y + row * f->y_stride;
    const uint8_t *u = f->u + (row >> 1) * f->uv_stride;
    const uint8_t *v = f->v + (row >> 1) * f->uv_stride;
    uint8_t *o = out + (uint32_t)row * (uint32_t)f->w * 4u;

    for (col = 0; col < f->w; ++col) {
      int c = y[col];
      int d = u[col >> 1] - 128;
      int e = v[col >> 1] - 128;
      int r, g, b;

      r = c + ((359 * e) >> 8);
      g = c - ((88 * d + 183 * e) >> 8);
      b = c + ((454 * d) >> 8);

      *o++ = (uint8_t)(r < 0 ? 0 : (r > 255 ? 255 : r));
      *o++ = (uint8_t)(g < 0 ? 0 : (g > 255 ? 255 : g));
      *o++ = (uint8_t)(b < 0 ? 0 : (b > 255 ? 255 : b));
      *o++ = 255;
    }
  }
  return 0;
}
