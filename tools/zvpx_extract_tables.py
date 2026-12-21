#!/usr/bin/env python3
"""Extract VP8 default tables from libvpx sources into zvpx_tables.h (exact literals)."""
import re, sys

SRC = "/tmp/zvpx_src/libvpx"
OUT = "/home/user/zeroos/userspace/desktop/src/zvpx_tables.h"

def grab(path, name, expect="const"):
    """Return the full '... name[...] = { ... };' definition text (brace-matched)."""
    text = open(path).read()
    # normalize DECLARE_ALIGNED(N, TYPE, NAME) -> TYPE NAME
    text = re.sub(r'DECLARE_ALIGNED\s*\(\s*\d+\s*,\s*([^,]+),\s*([^)]+)\)', r'\1 \2', text)
    # find the definition start: scan for 'name' followed by optional [..] then '='
    pat = re.compile(r'([A-Za-z_][A-Za-z0-9_ \t\n\r\*\[\]]*?)\b' + re.escape(name) +
                     r'(\s*\[[^\]]*\])*\s*=\s*(?:/\*.*?\*/\s*)*\{')
    m = pat.search(text, re.S)
    if not m:
        raise SystemExit(f"NOT FOUND: {name} in {path}")
    start = m.start()
    i = m.end() - 1  # at '{'
    depth = 0
    j = i
    while j < len(text):
        if text[j] == '{': depth += 1
        elif text[j] == '}':
            depth -= 1
            if depth == 0:
                j += 1
                break
        j += 1
    while j < len(text) and text[j] in ' \t\n': j += 1
    if j < len(text) and text[j] == ';': j += 1
    body = text[start:j]
    return body

def grab_verbatim(path, begin_re, end_re):
    text = open(path).read()
    m = re.search(begin_re, text)
    if not m: raise SystemExit(f"begin not found: {begin_re}")
    m2 = re.search(end_re, text[m.start():])
    if not m2: raise SystemExit(f"end not found: {end_re}")
    return text[m.start(): m.start() + m2.end()]

E = SRC + "/vp8/common/"
D = SRC + "/vp8/decoder/"

parts = []
parts.append("""/* zvpx_tables.h - VP8 default tables, extracted verbatim from libvpx
 * (vp8/common/entropy.c, default_coef_probs.h, coefupdateprobs.h,
 *  vp8_entropymodedata.h, entropymode.c, entropymv.c, modecont.c,
 *  findnearmv.c, decodemv.c, quant_common.c, filter.c, blockd.c,
 *  detokenize.c). BSD-3-Clause, (c) The WebM Project authors.
 * Generated table extract; literals are byte-exact.
 */
#ifndef ZVPX_TABLES_H
#define ZVPX_TABLES_H
#include <stdint.h>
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

#define ZERO_TOKEN 0
#define ONE_TOKEN 1
#define TWO_TOKEN 2
#define THREE_TOKEN 3
#define FOUR_TOKEN 4
#define DCT_VAL_CATEGORY1 5
#define DCT_VAL_CATEGORY2 6
#define DCT_VAL_CATEGORY3 7
#define DCT_VAL_CATEGORY4 8
#define DCT_VAL_CATEGORY5 9
#define DCT_VAL_CATEGORY6 10
#define DCT_EOB_TOKEN 11
#define MAX_ENTROPY_TOKENS 12
#define ENTROPY_NODES 11
#define BLOCK_TYPES 4
#define COEF_BANDS 8
#define PREV_COEF_CONTEXTS 3
#define VP8_YMODES 5
#define VP8_UV_MODES 4
#define VP8_BINTRAMODES 10
#define VP8_NUMMBSPLITS 4
#define VP8_SUBMVREFS 4
#define SUBMVREF_COUNT 5
#define MVPcount 19
""")

def add(text):
    parts.append(text + "\n")

# --- entropy.c core tables
add(grab(E+"entropy.c", "vp8_norm"))
add(grab(E+"entropy.c", "vp8_coef_bands"))
add(grab(E+"entropy.c", "vp8_prev_token_class"))
add(grab(E+"entropy.c", "vp8_default_zig_zag1d"))
add(grab(E+"entropy.c", "vp8_default_inv_zig_zag"))
add(grab(E+"entropy.c", "vp8_default_zig_zag_mask"))
add(grab(E+"entropy.c", "vp8_coef_tree"))
add(grab(E+"entropy.c", "vp8_coef_encodings"))
add(grab(E+"entropy.c", "Pcat1"))
add(grab(E+"entropy.c", "Pcat2"))
add(grab(E+"entropy.c", "Pcat3"))
add(grab(E+"entropy.c", "Pcat4"))
add(grab(E+"entropy.c", "Pcat5"))
add(grab(E+"entropy.c", "Pcat6"))
add(grab(E+"entropy.c", "cat1"))
add(grab(E+"entropy.c", "cat2"))
add(grab(E+"entropy.c", "cat3"))
add(grab(E+"entropy.c", "cat4"))
add(grab(E+"entropy.c", "cat5"))
add(grab(E+"entropy.c", "cat6"))
add(grab(E+"entropy.c", "vp8_extra_bits"))
add(grab(E+"default_coef_probs.h", "default_coef_probs"))
add(grab(E+"coefupdateprobs.h", "vp8_coef_update_probs"))

# --- entropymode data
add(grab(E+"vp8_entropymodedata.h", "vp8_ymode_prob"))
add(grab(E+"vp8_entropymodedata.h", "vp8_kf_ymode_prob"))
add(grab(E+"vp8_entropymodedata.h", "vp8_uv_mode_prob"))
add(grab(E+"vp8_entropymodedata.h", "vp8_kf_uv_mode_prob"))
add(grab(E+"vp8_entropymodedata.h", "vp8_bmode_prob"))
add(grab(E+"vp8_entropymodedata.h", "vp8_kf_bmode_prob"))

# --- entropymode.c trees / splits
add(grab(E+"entropymode.c", "vp8_bmode_tree"))
add(grab(E+"entropymode.c", "vp8_ymode_tree"))
add(grab(E+"entropymode.c", "vp8_kf_ymode_tree"))
add(grab(E+"entropymode.c", "vp8_uv_mode_tree"))
add(grab(E+"entropymode.c", "vp8_mbsplit_tree"))
add(grab(E+"entropymode.c", "vp8_mv_ref_tree"))
add(grab(E+"entropymode.c", "vp8_sub_mv_ref_tree"))
add(grab(E+"entropymode.c", "vp8_small_mvtree"))
add(grab(E+"entropymode.c", "vp8_mbsplits"))
add(grab(E+"entropymode.c", "vp8_mbsplit_count"))
add(grab(E+"entropymode.c", "vp8_mbsplit_probs"))
add(grab(E+"entropymode.c", "sub_mv_ref_prob"))
add(grab(E+"entropymode.c", "vp8_sub_mv_ref_prob2"))

# --- entropymv.c
add(grab(E+"entropymv.c", "vp8_mv_update_probs"))
add(grab(E+"entropymv.c", "vp8_default_mv_context"))

# --- modecont.c
add(grab(E+"modecont.c", "vp8_mode_contexts"))

# --- findnearmv.c
add(grab(E+"findnearmv.c", "vp8_mbsplit_offset"))

# --- decodemv.c
add(grab(D+"decodemv.c", "vp8_sub_mv_ref_prob3"))
add(grab(D+"decodemv.c", "mbsplit_fill_count"))
add(grab(D+"decodemv.c", "mbsplit_fill_offset"))

# --- quant_common.c
add(grab(E+"quant_common.c", "dc_qlookup"))
add(grab(E+"quant_common.c", "ac_qlookup"))

# --- filter.c
add(grab(E+"filter.c", "vp8_bilinear_filters"))
add(grab(E+"filter.c", "vp8_sub_pel_filters"))

# --- blockd.c
add(grab(E+"blockd.c", "vp8_block2left"))
add(grab(E+"blockd.c", "vp8_block2above"))

# --- detokenize.c bands/zigzag/cats (redundant but used by port)
add(grab(D+"detokenize.c", "kBands"))
add(grab(D+"detokenize.c", "kCat3"))
add(grab(D+"detokenize.c", "kCat4"))
add(grab(D+"detokenize.c", "kCat5"))
add(grab(D+"detokenize.c", "kCat6"))
add(grab(D+"detokenize.c", "kZigzag"))

parts.append("#endif /* ZVPX_TABLES_H */\n")

open(OUT, "w").write("\n".join(parts))
print("wrote", OUT, len("\n".join(parts)), "bytes")
