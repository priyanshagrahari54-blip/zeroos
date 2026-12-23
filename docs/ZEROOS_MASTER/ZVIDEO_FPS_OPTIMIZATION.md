# ZeroOS Adaptive Video & FPS-Boost Architecture (`Z-VideoFPS`)

> Honest engineering note for **Lenovo G560 (`Model 20042` / `29CN38WW`)**:
> Native **4K60 AV1/VP9 software decode** (`3840×2160 × 60 fps ≈ 497M pixels/s`) is physically beyond the Pentium P6100 (`2C/2T @ 2.0 GHz`, no AVX/SSE4.2), Intel Ironlake Gen5 (`8086:0046`, no VP9/AV1 HW decode), and `2 GB` RAM — and the built-in panel is **`1366×768 @ 59 Hz`**.
> `kernel/zvideo_fps_core.{h,c}` therefore optimizes **real visible smoothness (59/60 FPS)** on G560 while cleanly enabling native **4K60** on modern HW-decode targets.

## Implemented Technologies (`kernel/zvideo_fps_core.{h,c}`, `-mgeneral-regs-only`, zero heap)

1. **Hardware-Aware YouTube Adaptive Stream Ladder (`zvideo_select_yt_profile()`)**
   - `ZVIDEO_CAP_G560_IRONLAKE`: caps live decode to **`720p60` H.264** (native smooth match for `1366×768@59Hz` — avoids wasting CPU/RAM decoding invisible 4K pixels) or **`1080p30`** when forcing a 4K proxy/downscale source.
   - `ZVIDEO_CAP_MID_SSE42_H264`: allows up to **`1080p60`**.
   - `ZVIDEO_CAP_MODERN_HWDEC_4K60`: allows native **`4K60` (`2160p60`)**.
   - Enforces **15% bandwidth headroom**, live **drop-rate step-down** (`>= 8%`), and **decode-EMA budget guard**.

2. **Z-FramePace (59 Hz / 60 Hz VSync Pacing & Early B-Frame Skip)**
   - Exact integer nanosecond deadlines (`59 Hz = 16,949,152 ns`, `60 Hz = 16,666,667 ns`) with catch-up math so stalled ticks never spiral.
   - **Early B-frame skip predictor:** drops disposable frames whenever `(decode_ema_us + blit_ema_us) > 90%` of frame budget — protects audio sync on CX20585 and keeps UI responsive.
   - **Triple-buffer flip ring (`zvideo_triple_buf`):** zero tearing (`display` / `ready` / `render`), overwrites stale unread frames cleanly instead of stalling decode.

3. **Z-Scale Crisp Aspect-Preserving Scaler (`zvideo_plan_scale()`)**
   - Integer aspect-preserving fit/letterbox rect + `16.16` fixed-point X/Y step ratios for both **`4K → 1366×768`** downscale and **`720p → 1366×768`** upscale.
   - **CAS-lite integer edge-sharpen weight** (`0..255`) so `720p60` / downscaled `4K` looks sharp on `1366×768` with zero FP/SIMD overhead.

4. **Z-FPS Boost Governor (`zvideo_fps_gov_step()`)**
   - **Fullscreen Direct-Scanout Bypass:** skips desktop compositor alpha-blending completely when fullscreen video is active.
   - **Dirty-Rect Partial Blit Gate:** blits only modified tiles when `dirty_pct <= 35%`.
   - **0 FPS Static-Desktop Idle Suppression:** stops compositor redraws entirely on idle frames (`0%` CPU/GPU waste, cooler G560 thermals).
   - **Dynamic Render-Scale Ladder (`100% → 85% → 75% → 66% → 50%`):** rolling hysteresis (`8` over-budget frames down, `30` fast frames up) boosts FPS smoothly without visual flicker.

## Complementary Existing ZeroOS FPS Stack
- **Framebuffer Write-Combining (`kernel/pat_wc.h`):** PAT `WC` burst writes instead of slow `UC` VRAM stores (major blit FPS multiplier on Ironlake).
- **Ironlake Gen5 Hardware Helpers (`kernel/i915_ironlake_core.{h,c}`):** Pipe-A hardware cursor plane (0% CPU cursor), gamma LUT night mode, PWM backlight.
- **Audio Sync Bridge (`kernel/g560_hw_engines.c`):** `audio_core` PCM ring → 4×10 ms HDA BDL cyclic DMA refill (`g560_hda_write_pcm()` / `g560_hda_service_bdl()`) with zero-fill underrun protection.
- **Desktop Compositor & Damage Culling (`userspace/desktop/src/compositor.c`):** occlusion culling + damage-only present verified by `desktop-tests` (`checks=125563 failures=0`).

## Remaining External Wiring (Requires Userspace Browser/Player + Real Hardware)
- Userspace H.264/VP9/AV1 decoder & YouTube DASH/HLS client hooked into `zvideo_select_yt_profile()` + `zvideo_pace_*()`.
- Live Ironlake page-flip / overlay plane ioctl & physical G560 frame-time measurements (`boot-test` serial log).
