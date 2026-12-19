# Display service — G560-LOCKED honest model

This document describes the **Lenovo G560-only** honest configuration of the
`userspace/desktop/src/display.c` scanout presentation service
(`userspace/desktop/include/zeroos/desktop/display.h`).

## Why "G560-LOCKED"

The driver targets **only the Lenovo G560**: a 2010 laptop with Intel
**integrated** graphics (GMA 4500M), a fixed **1366×768 WLED panel at 60Hz**,
VGA + HDMI connectors, and **no hardware video decode** (no Quick Sync on that
generation). Every measured number comes from the unit tests
(`userspace/desktop/tests/test_display.c`); there is no hardware pixel-throughput
claim.

The policy layer in the service reports `ZD_DISPLAY_BACKEND_SOFTWARE` — this is a
**software** display pipeline. There is no Vulkan, OpenGL, hardware overlay, or
hardware video-decode backend, and the service never claims 4K or high-refresh.

## Honest guarantees enforced by the service

| Property | G560 reality | What the code does |
|---|---|---|
| Native resolution | 1366×768 (WXGA) | Default `target_w/h = ZD_DISPLAY_G560_W/H` |
| Refresh | fixed 60Hz panel | `ZD_DISPLAY_MAX_HZ = 60`; `set_target()` clamps any hz > 60 to 60 |
| 4K | cannot present 4K | `set_target()` rejects any resolution wider than `ZD_DISPLAY_G560_MAX_W` (1920) or taller than 1080 |
| External HDMI | valid 1080p@60 mode | `set_target(1920,1080,60)` is accepted; still paced at 60Hz |
| HW video decode | none on G560 integrated | `zd_display_service_hw_decode_supported()` always returns 0 |
| HDR | 2010 SDR panel | `hdr_capable` stays 0 even when deep-color is enabled |
| Deep-color | built-in 10-bit (SW-rendered) | `set_deep_color(1)` sets `deep_color=1`; it is reported + software-rendered, not a HW scan-out claim |

## Power + clock policy (no battery → always full power)

The G560 has **no battery**, so the service defaults to **always-full-power**
(`power_mode = 1`):

- `zd_display_service_set_eco(1)` returns `-ZD_EPERM` while the power lock is held.
- Releasing the lock (`set_power_mode(0)`) is the only way to opt into the
  low-resource mode; re-locking restores the G560-native 1366×768@60 target.
- **Clock governor** (`zd_display_service_set_clock_hz`): picks a CPU-clock tier
  and scales **render-ahead depth** — `LOW(<1G)→1, MED(1–2G)→2, HIGH(2–3G)→4,
  TURBO(≥3G)→8`. Because the panel is 60Hz, the refresh target is *always* clamped
  to 60Hz; the clock only changes how much render-ahead headroom the driver keeps
  (lower latency, not higher refresh).

## Tests

All in `test_display.c` (`zd_test_display_suite`):

- `test_g560_default_target_is_native_60hz` — defaults 1366×768@60, software
  backend, `hw_decode=0`, `hdr_capable=0`.
- `test_g560_refresh_capped_at_60hz` — 144Hz/500Hz clamped to 60; 4K rejected.
- `test_g560_always_full_power_and_eco` — `set_eco` forbidden while locked;
  release→720p@30; re-lock→native restored.
- `test_g560_clock_governor_scales_render_ahead` — tier→render-ahead depth
  (1/2/4/8); refresh stays capped at 60Hz.
- `test_g560_deep_color_software_only` — `deep_color=1` but `hdr_capable=0`.
- `test_g560_hw_decode_unsupported` — `hw_decode_supported` returns 0 for any codec.

## Verification

- `make desktop-check` → PASS (incl. the G560 tests above, host + freestanding).
- `make build/session_probe.elf` → `display.c` compiles freestanding `-Werror -O2`.
- `make stage7-gpu-media-cert` → PASS.
