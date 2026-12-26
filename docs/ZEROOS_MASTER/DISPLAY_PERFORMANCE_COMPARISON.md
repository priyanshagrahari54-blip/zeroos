# Display performance: ZEROOS vs Windows 7 / Windows 10

## Executive result

There is **no valid same-machine Windows comparison yet**. The available run
measures only ZEROOS's hosted C compositor microbenchmark on a virtual Xeon
runner. It does not boot ZEROOS on a Lenovo G560, submit to a physical panel,
measure kernel/syscall/present latency, or run Windows 7/10. Windows numbers are
therefore marked **not measured**, rather than estimated or copied from
unmatched machines.

This is an early software-framebuffer path, not a replacement for the mature
Intel/NVIDIA display drivers and desktop composition stacks shipped with
Windows. ZEROOS's strengths today are small, inspectable software paths and
bounded work; Windows' likely advantage is the mature hardware driver stack,
but its size on this device depends on the exact G560 GPU and driver and must be
measured on that same hardware.

## ZEROOS measurement (actual hosted run)

Command: `make display-bench`

| Workload, 1366×768 destination | Median compositor time | Observed range | Destination pixel rate |
|---|---:|---:|---:|
| Full opaque primary, tight stride | 0.655 ms | 0.643–0.727 ms | 1,601.8 Mpix/s |
| Full opaque primary, padded source stride | 0.654 ms | 0.637–0.681 ms | 1,604.3 Mpix/s |
| Primary + 192×128 alpha overlay | 0.803 ms | 0.782–0.834 ms | 1,306.6 Mpix/s |
| Primary + full-screen alpha overlay | 6.846 ms | 6.818–7.602 ms | 153.2 Mpix/s |
| Full primary + identity software gamma LUT | 7.073 ms | 7.019–7.191 ms | 148.3 Mpix/s |
| Black + 256×256 rotated alpha plane | 0.797 ms | 0.775–0.890 ms | 1,316.3 Mpix/s |

**Runner:** Linux x86_64, KVM virtual machine, 2 vCPUs, Intel Xeon Processor
@ 2.60 GHz, GCC 12.2.0. The benchmark uses 9 samples × 3 repetitions after a
warm-up; values are wall-clock medians per compose call. These timings cover
only `zd_display_compose`, not event dispatch, kernel syscalls, framebuffer
copy/present, physical scanout, input-to-photon latency, or power draw. The
numbers are useful for regressions on this runner, not a G560 performance
claim.

For context only, 60 Hz has a 16.67 ms frame interval. The measured full-frame
software gamma and full-screen alpha cases consume about 42% and 41% of that
interval, respectively, on this runner; this is **not** a measured whole-system
CPU percentage or a guarantee of 60 fps.

## Honest feature and trade-off comparison

| Perspective | ZEROOS current implementation | Windows 7 | Windows 10 |
|---|---|---|---|
| Same-G560 frame time / input-to-photon latency | **Not measured on G560.** Hosted compositor figures above only. | **Not measured.** | **Not measured.** |
| Display backend | Software compositor + Multiboot framebuffer; an Intel 8086:0046 read-only pipe probe and unverified hardware gamma-palette write path now exist, but there is still no KMS modeset/DRM driver. | Vendor GPU driver / Windows display stack; exact G560 model, driver, mode and acceleration state need inventory. | Vendor GPU driver / Windows display stack; same inventory needed; available driver branch may differ. |
| 1366×768 @ 60 Hz contract | G560 policy cap is 60 Hz and native target is 1366×768. The current build's verified boot framebuffer is **1024×768×32**, so native-panel operation is not yet demonstrated. | Hardware/driver capability-dependent; not tested. | Hardware/driver capability-dependent; not tested. |
| GPU acceleration / video decode / HDR | Composition/blending stays software; hardware gamma write path is compile-tested but unverified on the machine. No real BLT/render offload, modesetting, decode or HDR support is established. | May use hardware acceleration if the exact device and driver support it; unverified here. | May use hardware acceleration if the exact device and driver support it; unverified here. |
| Idle CPU / power / battery | No reliable physical-device measurement. Current session tick hook returns zero; don't infer zero CPU or energy from the policy flags. | Not measured. | Not measured. |
| Memory footprint | No apples-to-apples resident-set measurement yet; compositor frame buffers are caller-owned. | Not measured on the same image/workload. | Not measured on the same image/workload. |
| Compatibility / driver coverage | Narrow and transparent prototype surface; substantially less device coverage than Windows. | Mature legacy driver ecosystem, but exact device/driver support must be checked. | Mature broad driver ecosystem; exact support and performance for this G560 variant must be checked. |
| Reproducibility / auditability | Small C paths and deterministic host tests are inspectable; `make display-bench` provides repeatable local microbench. | More mature stack, but less of its source is directly inspectable by this project. | More mature stack, but less of its source is directly inspectable by this project. |

### Pros and cons

**ZEROOS — pros**
- Small, testable software path with explicit G560 limits; no fabricated GPU,
  HDR, high-refresh, or decode capability claims.
- Fast opaque copy and sparse-overlay paths are inexpensive in the hosted
  microbench; transparent work is skipped and alpha arithmetic is exact.
- Build/test behavior is reproducible with repository targets.

**ZEROOS — cons / blockers**
- No real G560 KMS/modeset or GPU BLT/render offload yet; complex overlays and
  full-screen blending remain software paths. An Intel hardware-gamma write
  path is present but has not been exercised on physical hardware.
- Current verified framebuffer is 1024×768, not the panel's 1366×768 native
  mode. Physical EDID, refresh, scanout, power, input latency and stability
  remain unvalidated.
- No same-device comparison, and no evidence yet for whole-system FPS, battery
  life, idle load, app compatibility, or heavy 3D/video performance.

**Windows 7 / Windows 10 — comparison limits**
- Their mature driver stacks are an architectural advantage, not a measured
  result for this G560. Exact hardware SKU, GPU selection, driver version,
  resolution, power profile and composition mode can materially change results.
- No Windows installation or Windows benchmark run exists in this workspace;
  assigning frame-time, CPU, RAM or battery numbers would be invented data.

## Reproducible comparison plan

To get an exact, fair result, run all three systems on the **same physical G560
unit**, identify the exact GPU(s) and driver versions, connect AC power, set
1366×768 at 60 Hz, use the same static and moving XRGB test scenes, and record:

1. compositor CPU time and complete present-call time (p50/p95/p99, 10k+ frames);
2. input-to-photon latency (high-speed camera or photodiode; repeated trials);
3. dropped frames and frame pacing over a 10-minute animation/overlay run;
4. idle CPU, resident RAM, and wall power after a fixed 5-minute idle period;
5. full-screen alpha, gamma, resize, rotation, video, and multi-window workloads;
6. cold/warm boot, sleep/resume, external HDMI hotplug, visual correctness, and
   failure recovery.

Windows results must be collected with Windows-native tracing/tools and
reported beside ZEROOS results from an equivalent workload. This repo currently
has no Windows runner, no physical G560 access, and no QEMU binary in the
sandbox, so those portions remain explicitly pending.
