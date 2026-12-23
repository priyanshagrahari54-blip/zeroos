# ZeroOS Low-Level Decoder & Fast-Path Architecture (`zdecode_ll_core`)

Freestanding, `-mgeneral-regs-only`, pure-integer, zero-heap video decode & pixel pipeline core (`kernel/zdecode_ll_core.{h,c}`, `tests/zdecode_ll_core_test.c`).

Designed to complement PR #104's userspace `zdemux`/`zavc` H.264 decoder with zero duplication:

## Implemented Low-Level Technologies
1. **Zero-copy NAL framing (`zdec_find_annexb_nal`, `zdec_avcc_next_nal`, `zdec_ebsp_to_rbsp`)**
   - Handles both Annex-B (`00 00 01` / `00 00 00 01`) and MP4/YouTube `avc1` length-prefixed packets safely with overflow bounds checks.
2. **Bounds-checked Bitstream & Exp-Golomb Reader (`zdec_br_*`)**
   - Branch-light `ue(v)` / `se(v)` decoding with latched truncation error flag (zero UB/OOB reads).
3. **Real H.264 SPS (`nal_type=7`) Parser (`zdec_parse_sps_rbsp`)**
   - Extracts `profile_idc`, `level_idc`, `chroma_format_idc`, macroblock grid, and exact cropped `width×height` (supports Baseline/Main/High profiles without custom scaling lists).
4. **Exact ITU-T H.264 4×4 Integer IDCT (`zdec_h264_idct4x4_add`)**
   - Pure shift/add butterfly inverse transform (zero multiplies, zero FP/SIMD) with direct saturate-add into 8-bit luma planes.
5. **Fused Single-Pass `YUV420 → XRGB8888` + `16.16` Scaler + `CAS-lite` Sharpen (`zdec_yuv420_to_xrgb_scaled`)**
   - Eliminates the intermediate RGB frame buffer (saves ~**12 MB RAM** at 1080p on 2 GB G560 and halves VRAM write bandwidth).
   - Fixed-point (`>> 10`) **BT.601** and **BT.709** (YouTube HD) matrices + optional horizontal edge sharpening.
6. **Sparse Static-Frame Skip (`zdec_y_frame_is_static`, `zdec_sad_8x8`) + Stride Copy (`zdec_copy_stride_rows`)**
   - Skips redundant framebuffer blits when successive video frames are visually identical (free FPS & thermal headroom).
7. **In-Loop 4-Pixel Luma Deblocking Filter (`zdec_deblock_edge_v4`)**
   - Pure integer vertical edge smoother (`strong` BS=4 & `normal` BS=1..3 paths) removing macroblock seams on low-bitrate `720p60`/`1080p60` streams.

## Integration Note
- `origin/main` already contains `userspace/desktop/src/{zdemux,zavc,zmediasource}.c` (PR #104, merged after this branch's base `99910bb`).
- `zdecode_ll_core` stays conflict-free inside `kernel/` so it links straight into both the freestanding kernel and userspace `zavc`/`media` pipelines without duplicating `zavc`'s DPB/CAVLC state machine.
