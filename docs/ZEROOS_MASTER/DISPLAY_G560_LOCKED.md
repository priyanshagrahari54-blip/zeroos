# G560 display path — current status, not yet a KMS driver

## Acceptance status: hardware KMS/GPU acceleration is NOT implemented

This repository has a userspace display service and a kernel boot-framebuffer
path, plus an initial Intel-specific hardware path. The Ironlake probe reads live
pipe/plane state and exposes a read-only snapshot syscall; a new gamma operation
writes the 256-entry 8-bit palette on already-active, supported pipes and tells
userspace to avoid applying the LUT a second time. These hardware write paths
are compile-tested but **not yet physically validated**. The register snapshot
is read-only; hardware gamma writes and vblank IRQ setup are further gated to
subsystem `17AA:3920`, revision `02`. The vblank counter sums acknowledged events from enabled pipes, so it is
not a unique-frame count on a multi-pipe setup. A blocking wait API now waits
for a later IRQ event (with optional scheduler-tick timeout), avoiding user
polling when the interrupt path is armed. Full GPU ownership, KMS modesetting,
accelerated blending, vblank-synchronized page-flip completion and safe
modeset/recovery are still unimplemented. `fb_edid` synthesizes an
EDID-like blob from boot framebuffer geometry; DPMS still gates software
presents; the flip counter still counts successful present syscalls, not
hardware vblank. Do not represent those APIs as KMS capabilities.

The user supplied PCI ID `VEN_8086&DEV_0046&SUBSYS_392017AA&REV_02`: Intel
first-generation HD Graphics (Arrandale/Ironlake, Gen5), Lenovo subsystem
`17AA:3920`. This supersedes the earlier, incorrect GMA 4500M identification in
this document. PCI enumeration currently avoids destructive sizing of active
display BARs. `pci_init()` runs in the storage task, not during framebuffer boot.
The new
`intel_ironlake_probe()` matches this PCI ID and, if firmware already enabled
memory decoding, maps the first 512 KiB of BAR0 read-only/UC and snapshots
active pipe/plane control, source dimensions, timing totals, stride and surface
registers. For the exact target variant it also decodes live PGETBL_CTL and
maps the Gen5 GGTT alias at BAR0+2 MiB read-only, checks the PTE span implied
by each active plane's stride and source height, and records valid/required PTE
counts plus the first physical page. The snapshot phase
performs no writes; after it, an exact-variant MSI/vblank path may arm interrupt
registers. Gamma updates use a separate bounded writable map only for supported
active 8-bit LUT pipes. Syscall 62 exposes the pipe/plane and GGTT snapshot to
userspace. See `INTEL_IRONLAKE_REFERENCE_NOTES.md`. Neither gamma nor IRQ setup
is a functional KMS/modesetting driver.
No physical G560 boot or GPU-register result has been observed in this workspace.

The existing APIs (`userspace/desktop/src/display.c` and
`userspace/desktop/include/zeroos/desktop/display.h`) are a software compositor
and policy model. They remain useful for host tests and firmware-framebuffer
fallback, but command rings, BO/context tables, page-flip accounting, connector
objects and clock tiers in that service are **not** Intel hardware resources or
proof of KMS. This document records current behavior and the gaps to the strict
hardware-driver acceptance criteria; it is not a claim of driver completion.

## Hardware target and constraints

Target GPU: Intel `8086:0046`, subsystem `17AA:3920`. Hardware capabilities,
connectors, supported modes and video-decode features must be established from
the exact device/firmware and tested on the machine; do not infer them from the
userspace policy constants. The current kernel build verifies a 1024×768×32
Multiboot framebuffer, not the panel's alleged native mode. No expanded mode,
refresh rate, decode, HDR, or acceleration capability is enabled until detected
and validated on hardware.

## Current software-policy surface (not hardware guarantees)

| Area | What current code actually does | Hardware/KMS status |
|---|---|---|
| Mode target | Defaults policy fields to 1366×768@60; kernel boot framebuffer in this build is 1024×768×32. | No physical panel mode discovery or KMS modeset. |
| Mode limits | Userspace rejects some dimensions and clamps requested refresh values. | Does not prove the GPU/connector can drive those modes. |
| PCI graphics | Device enumeration captures subsystem IDs; matched 8086:0046 probe snapshots pipe/plane registers and, on exact variant, the PGETBL_CTL-declared GGTT surface PTEs through read-only BAR0 mappings. Syscall 62 exposes the snapshot. | KMS modeset writes, BAR sizing, GTT allocation/mutation, GEM and GPU command submission are absent; gamma/IRQ writes are unvalidated on hardware. |
| EDID/connectors | Kernel synthesizes 128 bytes from the boot framebuffer geometry; userspace also has policy connector records. | No DDC/AUX EDID read, connector hotplug detection, or real connector enumeration. |
| Gamma | On active Ironlake pipes in supported 8-bit LUT mode, kernel writes the hardware palette and signals userspace to skip software gamma; otherwise software fallback remains. | Register programming compiles but has no physical-hardware validation yet. |
| DPMS | Kernel rejects presents when its software DPMS state is off. | Does not power down the physical panel or transmitter. |
| Flip/vsync | Successful present syscalls increment a software flip counter; exact-subsystem/revision-gated MSI path counts acknowledged active-pipe vblank events, and a blocking wait API can await a later event. | IRQ/wait path unvalidated on hardware; counts pipe events (not unique frames); no scanout page flip or completion. |
| Decode/HDR/deep color | Capability fields and policy helpers are conservative software flags. | Actual hardware support is not established by these fields. |

The following API inventory describes **userspace model behavior only**. Names
such as BO, context, command ring, page-flip, clock governor, connector and
vsync are software data structures/policies; they do not allocate Intel GPU
memory, submit GPU commands, change CPU frequency, switch scanout buffers, or
measure physical vblank. The real Intel KMS/GPU acceptance criteria remain open.

- **Initialization / validation** — `zd_display_service_init` rejects a null
  service, null ops, or an ops struct missing `query_info` / `present` / `ticks`.
  G560 defaults: native 1366×768@60, software backend, always-full-power,
  render-ahead depth 1.
- **Probe + connectors** — `probe` queries the real display info; on failure the
  service degrades (`ZD_DISPLAY_DEGRADED`) and refuses presents. Built-in is
  always connected and reports deep-color; HDMI is modeled disconnected and does
  not report deep-color (`zd_display_service_supports_deep_color`).
- **Hotplug scan** — `hotplug_scan` reconciles connector state and returns a
  change count; it does not fabricate connect/disconnect events.
- **Mode / reset** — `set_mode` validates geometry and bpp (8/16/24/30/32) and
  rejects anything beyond 1080p. `reset` re-runs probe and re-opens a
  suspension circuit.
- **Buffer objects + contexts** — `bo_alloc`/`bo_free` use an O(1) free-list
  (max `ZD_DISPLAY_MAX_BO = 32`, tracked byte usage in `stats.bo_bytes_used`);
  double-free is rejected. `ctx_create` allocates up to `ZD_DISPLAY_MAX_CTX = 16`
  contexts.
- **Command ring + coalescing** — `cmd_fill`/`cmd_blit`/`cmd_flip` hash a command
  into the `cmd_keys` ring (cap 64) and drop identical in-flight commands
  (`commands_coalesced`); the ring head advances (`ring_head`) and the ring
  capacity is capped.
- **Damage merge + clip** — `mark_dirty` records a pending rectangle, unions
  overlapping rects when `ZD_DISPLAY_OPT_DAMAGE_MERGE` is set
  (`damage_merged`), and clips out-of-bounds marks without fabricating damage.
- **Presentation contract** — `present` clips to the dirty band, computes a
  per-rect source pointer (`frame_base + y*stride + x*bpp`), and forwards a
  sub-rectangle to the backend `present` op. `mark_dirty`+`present` is the
  exact call contract the session probe and tests rely on.
- **Presentation accounting and vblank alignment** — legacy
  `ZD_DISPLAY_OPT_PAGE_FLIP` and `ZD_DISPLAY_OPT_COMPRESS` are reserved/ignored;
  they cannot claim savings without real hardware flips or a compression
  transport. `bytes_moved` records the dirty pixels actually passed to the
  software backend. `ZD_DISPLAY_OPT_VBLANK_ALIGN` optionally performs a bounded
  wait for a later hardware vblank before the software copy and falls back to
  copying on timeout. It may reduce tearing but is not an atomic flip and does
  not guarantee tear-free presentation.
- **Pacing / render-ahead** — `min_present_interval_ticks = tick_rate_hz /
  target_hz` paces presents; sub-budget presents coalesce (`frames_coalesced`)
  so a 120fps app never produces more than 60 discrete frames — stable 60Hz with
  0 missed vsyncs (`frames_missed`). `set_render_ahead` sets the headroom and
  the `ZD_DISPLAY_OPT_RENDER_AHEAD` flag (`frames_buffered`).
- **Mailbox low-latency** — `present_mailbox` shows every submitted frame and
  drops only stale frames within the same tick (`frames_stale_dropped`,
  `frames_mailbox_presented`). The opt-in `ZD_DISPLAY_PERF_MAX` profile uses
  newest-frame-per-vsync coalescing, bounded to one in-flight frame; this lowers
  queue latency and redundant submits without claiming hardware clock control
  or bypassing the 60Hz pacing limit. `ZD_DISPLAY_PERF_BALANCED` restores the
  one-frame default and disables that profile path.
- **Compositor fast paths** — one opaque, untransformed, full-frame XRGB primary
  with no gamma skips output clear, transform, blend, and per-pixel gamma
  branches. Opaque untransformed planes also clip once and copy rows (including
  padded source strides), skipping per-pixel transform/bounds/alpha work. Both
  normalize the output's unused top byte to opaque to preserve XRGB semantics.
  A full-screen opaque primary also seeds output directly when later overlay or
  cursor planes exist, skipping the otherwise redundant framebuffer clear pass.
  Other layouts retain the general compositor. Fully transparent planes are
  skipped before source access; alpha blending uses an exact bounded integer
  divide-by-255 identity (exhaustively tested across every 8-bit source,
  destination, and alpha combination).
- **Urgent fast-path** — `present_urgent` bypasses pacing and is recorded in
  `frames_urgent` and `urgent_latency_saved` (ticks; `latency_p50`/`latency_p95`
  are kept in ticks with `latency_p50_us`/`latency_p95_us` derived once a tick rate
  is known).
- **Priority queue** — `set_priority` selects `INTERACTIVE`/`BACKGROUND`.
- **Idle no-op skip** — when nothing is dirty, `present` returns `-ZD_EAGAIN`
  without touching the backend (`frames_idle_skipped`, `presents_refused_empty`).
- **Failure circuit + recovery** — consecutive present failures trip a
  suspension (`ZD_DISPLAY_SUSPENDED`) after `failure_limit` strikes; presents are
  refused (`presents_refused_suspended`) until `reset` re-opens the circuit.
- **Eco / always-full-power + clock governor** — `set_power_mode(1)` locks to
  full power and forbids `set_eco`. `set_clock_hz` picks a CPU-clock tier and
  scales render-ahead (LOW<1G→1, MED 1–2G→2, HIGH 2–3G→4, TURBO≥3G→8) while the
  refresh target stays clamped at 60Hz.
- **Real EDID parsing** — `zd_display_edid_parse` parses a 128-byte blob into a
  vendor/product/serial/version record plus up to 16 detailed/established
  timings; an invalid header or truncated blob returns `-ZD_EINVAL`. The kernel
  backend (`fb_edid`) derives the blob from the real framebuffer geometry; the
  service also synthesises the G560 panel EDID when no backend `edid` op is
  supplied (NULL-safe — never claims hardware it lacks).
- **Connector enumeration + multi-monitor** — `scan_connectors` discovers the
  built-in eDP (always present, 1366×768) and HDMI (present only when the backend
  reports an EDID), populates `connector_count`, and builds a G560-clipped mode
  list per connector (`connector_info`). `hotplug_scan` now reconciles against the
  real backend and returns the true change count.
- **Plane stack + compositor** — `plane_set`/`plane_disable` register up to
  `ZD_DISPLAY_MAX_PLANES` planes (PRIMARY/OVERLAY/CURSOR); `zd_display_compose`
  blends enabled planes in z-order into an XRGB8888 frame with integer scale,
  rotation (0/90/180/270), global alpha, and the gamma LUT. `present_planes`
  composites into a caller-owned scanout buffer and submits it.
- **Colour management** — `set_gamma` uploads a 256-entry LUT. When the
  read-only Ironlake probe found an active pipe in supported 8-bit mode, the
  kernel writes its hardware palette and returns 1 so userspace skips the
  software LUT; otherwise the compositor applies the LUT in software. The MMIO
  write path compiles but still needs physical G560 verification.
- **DPMS power** — `set_dpms` moves a connector between ON/STANDBY/SUSPEND/OFF;
  the built-in panel leaving ON disables scanout, routed to the kernel
  `fb_set_dpms` backend when present.
- **Vsync flip accounting** — `flip_count` returns the authoritative monotonic
  vsync tally (kernel `fb_flip_count`, incremented on every completed present);
  the service also tracks its own `stats.flips` for the synthesized path.
- **Pressure / adaptive resolution** — `set_pressure(1)` drops the target to
  720p (`ZD_DISPLAY_ECO_W/H`) under load and restores native on release.
- **Deep-color** — `set_deep_color(1)` sets `deep_color` but leaves `hdr_capable=0`
  (SDR panel).
- **Metrics integration** — `set_metrics` binds a `zd_metrics` sink; presented
  frames, failures, and refused frames are counters (`ZD_METRIC_FRAMES_PRESENTED`,
  `ZD_METRIC_PRESENT_FAILURES`, `ZD_METRIC_FRAMES_REFUSED`). `metrics()` snapshots
  the live `zd_display_stats`.

## Tests

All in `test_display.c` (`zd_test_display_suite`):

- `test_init_validation` — null/partial ops rejected; G560 defaults.
- `test_probe_live_and_degraded` — probe reaches LIVE on valid info; degrades on
  query error or missing PRESENT flag.
- `test_connectors_and_deep_color` — built-in deep-color, HDMI not.
- `test_hotplug_scan` — no fabricated changes.
- `test_edid_parse` — real 128-byte blob parses (vendor/product/native res); bad
  header and short blobs rejected.
- `test_connector_enumeration` — built-in discovered with a G560-clipped mode list
  (≤1366×768, 60Hz, preferred native); HDMI stays disconnected without a backend.
- `test_ops_edid_ingestion` — a real `edid` op is ingested for both connectors.
- `test_plane_compositor` — rotation 180, 2× integer scale, and gamma on the
  pure `zd_display_compose` path.
- `test_plane_present_path` — a registered plane composites into the caller-owned
  scanout and is submitted via the present op.
- `test_gamma_application` — white → gamma[255]≈127 in the compositor.
- `test_dpms_states` — built-in powers down; HDMI rejects power changes while
  disconnected.
- `test_vsync_flip_count` — flip counter advances per presented frame.
- `test_hotplug_detection` — connect/disconnect transitions detected across
  backend `edid` changes.
- `test_set_mode_validation` — bpp/geometry validation; 4K rejected.
- `test_reset_recovers` — reset re-probes and restores mode.
- `test_ctx_and_bo_freelist` — BO alloc/free O(1) free-list, double-free
  rejected, slot reuse; context allocation.
- `test_cmd_coalesce` — identical in-flight commands dropped.
- `test_damage_merge_and_clip` — union merge + out-of-bounds clip.
- `test_present_contract` — exact sub-rect source pointer/stride, actual raw
  byte accounting, successful vblank alignment, and timeout fallback to copy.
- `test_pacing` — sub-budget presents coalesce; a frame later shows.
- `test_failure_suspension_and_recovery` — failure circuit trips then `reset`
  re-opens it.
- `test_metrics_integration` — frames presented/failures flow into the metrics
  sink and `stats` snapshot.
- `test_render_ahead_stable_60` — 120fps app into 60Hz display: every frame
  absorbed, 0 missed vsync.
- `test_mailbox_lowest_latency` — every mailbox frame shown, stale dropped.
- `test_urgent_fast_path` — urgent bypasses the pacing budget.
- `test_idle_present_skip` — nothing dirty ⇒ idle no-op, no backend call.
- G560-LOCKED: `test_g560_default_target`, `test_g560_refresh_capped_at_60hz`,
  `test_g560_always_full_power_and_eco`, `test_g560_clock_governor`,
  `test_g560_deep_color_software_only`, `test_g560_hw_decode_unsupported`,
  `test_g560_pressure_adaptive_res`.

## Verification

- `make desktop-check` → PASS (incl. the G560 suite above, host + freestanding).
- `make build/session_probe.elf` → `display.c` and `session.c` compile
  freestanding `-Werror -O2` (no INTERP segment).
- `make elf` → kernel links and the Multiboot2 header verifies (framebuffer
  1024×768×32 matches `grub.cfg`); display syscalls dispatch to EDID, DPMS,
  gamma, software flip count, Ironlake vblank event counter, blocking vblank
  wait syscall and read-only hardware-state snapshot syscall. `make elf` passed
  after the wait-queue and hardware-state paths were added.
- `make userspace-abi-consistency` / `make userspace-abi-check` → the public and
  kernel syscall ABIs match, including syscall 60 for the event counter, 61 for
  blocking wait and 62 for read-only pipe/plane state. Hosted desktop checks passed with fake vblank callback
  and wait/hardware-state hook coverage (`129,333` checks, zero failures); this is API/logic
  validation, not physical IRQ/wakeup validation.
- `make stage7-gpu-media-cert` → PASS.
