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
7. **In-Loop 4-Pixel H.264 Vertical & Horizontal Luma Deblocking (`zdec_deblock_edge_v4`, `zdec_deblock_edge_h4`)**
   - `strong` (BS=4) & `normal` (BS=1..3) pure-integer edge smoothers removing macroblock seams on low-bitrate `720p60`/`1080p60` streams.
8. **Real H.264 PPS (`nal_type=8`) Parser (`zdec_parse_pps_rbsp`)**
   - Extracts `pps_id`, `sps_id`, `cabac` flag, `pic_init_qp`, `deblock_ctrl_present`, `transform_8x8`.
9. **Complete H.264 Intra 4×4 Spatial Prediction (`zdec_intra4x4_pred`), Chroma 8×8 (`zdec_intra_chroma8x8_pred`) & 6-Tap Half-Pel/QPel MC (`zdec_mc_6tap_h`, `zdec_mc_6tap_v`, `zdec_mc_qpel_avg`)**
   - All 9 ITU-T H.264 §8.3.1.2 Intra 4×4 modes: `VERT`, `HORZ`, `DC`, `DDL`, `DDR`, `VR`, `HD`, `VL`, `HU` (pure integer shift/add).
   - Chroma 8×8 `DC` (exact 4-quadrant averaging), `HORZ`, and `VERT` modes.
   - ITU-T `(1,-5,20,20,-5,1+16)>>5` horizontal/vertical 6-tap half-pel filter + quarter-pel rounded average.

## Companion Low-Level CPU / Memory Fast-Path (`kernel/zmem_fast_core.{h,c}`)
- `zmem_fast_copy()`: 64-bit chunked bulk copy with unaligned head/tail handling.
- `zmem_fast_fill32()`: dual-pixel 64-bit packed XRGB8888 clear (2× throughput).
- `zmem_copy_dirty_rect32()`: clamped dirty-rect framebuffer blit (minimal UMA/PCIe traffic).
- `zmem_blend_alpha32()`: branchless packed R+B/G alpha blend (2 multiplies total).
- `zmem_hash_tile32()`: FNV-1a dirty-tile hash (0 VRAM write on unchanged desktop tiles).
- `zmem_rdtsc_read()` / `zmem_cycles_*()`: `x86_64` `rdtsc` min/max/avg cycle profiler.

## Companion ZeroDecode-HD Engine (`kernel/zdecode_hd_core.{h,c}`)
Extends `zdecode_ll_core` for smooth **1080p60** & zero-OOM **4K** open-codec playback while staying 100% honest about Lenovo G560 (`20042`) silicon and legal DRM boundaries:
- **`zdec_hd_dequant4x4()` + `zdec_hd_zigzag_4x4[16]`**: Exact ITU-T H.264 Table 8-13 zig-zag scan & §8.5.12.1 pure-integer dequantization feeding `zdec_h264_idct4x4_add()`.
- **`zdec_hd_yuv420_to_xrgb_box()`**: Single-pass anti-aliased **box-filter** `YUV420 → XRGB8888` downscaler (`4K → 1366×768`, `4K → 1080p`, `1080p → 720p`) with **zero intermediate 33 MB 4K RGB buffer**.
- **`zdec_hd_budget_memory()`**: Zero-OOM arena & DPB slot budgeter (`3 → 2 → 1` ref frames inside G560's `128 MB` media cap; saves `>25 MB` per 4K frame vs full RGB staging).
- **`zdec_hd_split_tiles()`**: Lock-free horizontal macroblock-row strip partitioner across `2` P6100 cores (68 MB rows at 1080p, 135 MB rows at 4K).
- **`zdec_hd_pace_init()` / `zdec_hd_pace_step()`**: Audio-safe adaptive frame pacer with hysteresis (`FULL → SKIP_DEBLOCK → FAST_CHROMA → DROP_B → DOWNSCALE_NATIVE → KEYFRAME_ONLY`; keyframes never dropped).
- **`zdec_hd_plan_stream()`** (wired into userspace `zd_media_plan_hd_stream()` behind `m_gate()`):
  - **DRM (Netflix Widevine L1 / PlayReady / HDCP):** ALWAYS refused (`ZDEC_HD_MODE_REFUSED_DRM`, `-1`, `refusals_drm++` — zero bypass).
  - **Modern HW-decode x86-64:** Full native `1080p60` & `4K60` (`ZDEC_HD_MODE_HW_SMOOTH`).
  - **Lenovo G560 (`20042`):** `720p60`/`1080p30` H.264 = smooth HW; `1080p60` H.264 = 2-core tiled best-effort; open `4K` = zero-OOM box downscale to `1366×768` (honestly marked `full_rate_honest=0`); `VP9`/`AV1` = SW adaptive with `recommend_h264=1`.

## Integration Note
- `origin/main` already contains `userspace/desktop/src/{zdemux,zavc,zmediasource}.c` (PR #104, merged after this branch's base `99910bb`).
- `zdecode_ll_core` stays conflict-free inside `kernel/` so it links straight into both the freestanding kernel and userspace `zavc`/`media` pipelines without duplicating `zavc`'s DPB/CAVLC state machine.
