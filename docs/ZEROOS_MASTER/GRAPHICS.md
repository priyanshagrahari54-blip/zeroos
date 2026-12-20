# ZEROOS — Graphics Security and Robustness

This document maps `docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md`
section P to the code and tests that implement it.

## 1. What graphics exists in ZEROOS

ZEROOS has **no accelerated GPU driver, no command queue in hardware, no
shader engine and no GPU memory manager**. The live graphics path is:

```
Ring-3 session / display service            userspace/desktop/src/display.c
  zd_display_service_present(_rect)          geometry + damaged-rect contract
        | int 0x80 ZEROOS_SYS_DISPLAY_PRESENT
kernel/syscall.c                             session-cap check, bounds via display_core,
        |                                    GPU command gate, row-chunk copy
kernel/fb.c                                  linear scanout, present lock, hang watchdog
        +-- kernel/gpu_core.c                command/resource validation core (this section)
kernel/display_core.c                        display mode / present-request arithmetic
Ring-3 compositor (software raster)          userspace/desktop/src/compositor.c
```

Because there is no shader compiler, no shader bytecode and no programmable
command stream anywhere in the tree, "validate shader/resource references"
has no parser to harden: the answer is documented as **not applicable** here
and below rather than satisfied by a fabricated decoder. The resources a
graphics client actually hands the kernel are the scanout rectangles and
(statically) the compiled-in 8x8 font table; both are covered.

## 2. GPU command/resource validation core

`kernel/gpu_core.{h,c}` is a pure, host-testable policy core. It is linked
into the kernel through the `HARDWARE_CORE_NAMES` list in the `Makefile`
(alongside `display_core`) and host-tested by `tests/gpu_core_test.c` built
in `hardware-core-test`.

### 2.1 Handles

Every surface is a non-zero handle encoding `{owner, generation, slot}`:

- `owner` is the client id (process pid) that created it;
- `generation` advances on every allocation, so a reused slot always
  produces a different handle;
- `slot` is the index into the fixed `ZD_GPU_MAX_SURFACES` (8) table.

`gpu_core_surface_validate()`, `gpu_core_surface_destroy()` and
`gpu_core_release_owner()` accept a handle only when the slot is live, the
owner matches **and** the generation matches. A stale handle (after destroy,
owner release or reset), a handle presented by a different owner, a
malformed/zero handle, and a handle fetched from a slot with a newer
generation are all refused with `-EBADF` and counted in
`stats.handle_rejections`. Handles are never aliased between clients.

### 2.2 Buffer sizes

`gpu_core_surface_create()` validates, before any pixel copy can reference a
surface:

- width and height non-zero and at most `ZD_GPU_MAX_DIMENSION` (8192);
- stride at least `width * 4` (XRGB8888, `ZD_GPU_BYTES_PER_PIXEL`);
- total `stride * height` in `1 .. ZD_GPU_MAX_SURFACE_BYTES` (4 MiB).

`gpu_core_surface_validate()` additionally rejects a present rect that is
empty, that starts at or past the width/height, that extends past either
edge (`w > width - x`, `h > height - y`, overflow-safe subtraction), or whose
computed span `(h-1)*stride + w*4` exceeds the surface's owned bytes. All of
these are counted in `stats.bounds_rejections` and return `-EINVAL`.

The live `DISPLAY_PRESENT` path already enforces its own bounds in
`kernel/display_core.c` (`display_present_request_valid` /
`display_present_admissible`) and streams pixels in 256-byte row chunks;
the core's bounds model is the same contract and is what a future
accelerated surface owner must satisfy.

### 2.3 Privileged GPU memory

The scanout surface belongs to the kernel. A surface can be created with the
privileged flag only when the caller presents the kernel authority token
`ZD_GPU_RESET_AUTHORITY`; an unprivileged client requesting privileged
memory receives `-EPERM` and `stats.privileged_rejections` increments.

A privileged surface is **never** client-mappable or client-validatable:
`gpu_core_surface_validate()` refuses it with `-EBADF` for any caller, and
`gpu_core_surface_destroy()` refuses client destruction with `-EPERM`.
`gpu_core_release_owner()` skips privileged surfaces entirely so a client
exit can never drop a kernel-owned scanout resource. Userspace cannot map
the framebuffer at all in this tree: `ZEROOS_SYS_DISPLAY_INFO` returns
geometry only and `DISPLAY_PRESENT` copies pixels from a user buffer
(`kernel/syscall.c`), so no user page table entry ever points at scanout.

### 2.4 Bounded GPU queues

The core's command queue has depth **one**. `gpu_core_begin_command()`
returns `-EBUSY` if a command is already in flight and `-EIO` if the core is
hung; `COMMAND_TIMEOUT_TICKS` (50 ticks) bounds how long it may stay in
flight. `stats.commands_rejected` counts refused commands. Because there is
no hardware submission ring, the present path is the only command producer
and is now bracketed by the core:

- `ZEROOS_SYS_DISPLAY_PRESENT` (`kernel/syscall.c`) calls
  `fb_present_command_begin()` before the scanout copy and
  `fb_present_command_end(success)` after it;
- `fb_present_command_begin()` (`kernel/fb.c`) maps `-EBUSY` to
  `-ZEROOS_EBUSY` and `-EIO` to `-ZEROOS_EIO` for Ring-3.

### 2.5 Hung GPU

`gpu_core_tick(now)` implements the hang watchdog: an in-flight command whose
age exceeds `ZD_GPU_COMMAND_TIMEOUT_TICKS` is abandoned, the core enters
`ZD_GPU_HUNG`, and `stats.hangs` increments. The kernel monitor loop
(`kernel/kernel.c`, right after `process_thread_probe_monitor_step()`) calls
`fb_present_command_tick()` every turn.

While hung:

- `gpu_core_begin_command()` fails closed with `-EIO`, so every new present
  is refused (`ZEROOS_EIO` to Ring-3) instead of blocking forever;
- a late `gpu_core_end_command()` from the stuck command is accounted but
  cannot clear the hung state.

### 2.6 Reset ownership

Reset is a kernel-only operation: `gpu_core_reset(core, authority)` succeeds
only when `authority == ZD_GPU_RESET_AUTHORITY`. Any other caller (a client
pid, zero, a guessed token) receives `-EPERM` and the core stays hung, so a
client cannot reset the GPU to invalidate other clients' surfaces or to
bypass fail-closed. A successful reset returns the core to `ZD_GPU_READY`,
clears the in-flight command and advances generations so **every**
outstanding handle is stale.

`fb_present_command_reset()` is the kernel entry point; it refuses with
`-ZEROOS_EINVAL` while a power transition has stopped presentation
(`fb_presentation_stopped()`).

### 2.7 Recovering the compositor after a GPU reset

Recovery is layered:

1. Kernel: after the hang watchdog marks the core hung, the kernel (and only
   the kernel) calls `fb_present_command_reset()` to return the present path
   to READY.
2. Display service (`userspace/desktop/src/display.c`): each failed present
   increments `consecutive_failures`; at `failure_limit` (default 3) the
   service moves to `ZD_DISPLAY_SUSPENDED` and refuses further presents with
   `-ZD_ESTATE` without touching the syscall. An explicit
   `zd_display_service_attach()` re-attaches, resets failure counters and
   returns the service to `ZD_DISPLAY_LIVE`; callers re-damage on attach.
3. Compositor (`userspace/desktop/src/compositor.c`): a stale resource cache
   and scene after a reset are rebuilt from the window manager on the next
   `zd_compositor_damage*`/`zd_compositor_present` call
   (`scene_valid == 0` triggers `zd_compositor_sync_scene()`), and the fresh
   client buffer is composited normally.

Tests: `tests/gpu_core_test.c` (reset authorization, handle invalidation and
recovery), `userspace/desktop/tests/test_display.c` (suspend + explicit
re-attach), `userspace/desktop/tests/test_compositor.c`
(`test_compositor_recovers_after_gpu_reset`).

## 3. Compositor client isolation

`zd_compositor_present()` asks a `zd_pixel_source_fn` for each window's
pixels (`width`, `height`, `stride_px`). A hostile or buggy client could
describe a negative stride, a stride shorter than its width, or absurd
dimensions; the old `blit_rect()` indexed `source[src_y*stride + src_x]`
with only per-pixel bounds on `src_x/src_y`, so a short or negative stride
would read outside the client's buffer into whatever memory followed it, and
could write that data into another window's pixels.

`compositor_source_valid()` (`userspace/desktop/src/compositor.c`) now checks
the description before any pixel is read:

- `width > 0`, `height > 0`;
- `width <= ZD_MAX_SOURCE_DIM` (8192), `height <= ZD_MAX_SOURCE_DIM`;
- `width <= stride_px <= ZD_MAX_SOURCE_STRIDE` (32768);
- `stride_px * height * 4 <= ZD_MAX_SOURCE_BYTES` (32 MiB).

An invalid description increments `stats.source_rejected` and skips **only
that node**; every other node still composites normally, and the rejected
region keeps the compositor's background fill. `test_hostile_source_
isolated_from_other_client` in `userspace/desktop/tests/test_compositor.c` presents with a
short stride, a negative stride, oversized dimensions and zero dimensions
while a second client's window is healthy, and asserts after each case that
the healthy client's pixels are byte-exact.

Client teardown is already owner-scoped: `zd_compositor_drop_client()` drops
only that client's cache entries and pending damage and marks the scene
stale (`test_crash_drops_buffers_and_damage`).

## 4. Parser fuzzing

`userspace/desktop/tests/test_parser_fuzz.c` (`zd_test_parser_fuzz_suite`,
run by `desktop-check`) is a deterministic xorshift32-seeded fuzz and
malformed-input suite over every parser an untrusted graphics/desktop client
can feed to the platform core:

| Parser | Function | Fuzz cases |
| --- | --- | --- |
| PDF structure/text | `zd_pdf_open`, `zd_pdf_extract` | 4 seeds, 512 seeded mutations (bit flips, byte substitutions, truncation), 128 pure-random buffers, whitespace/backslash/paren/NUL floods, bad arguments; asserts only `0`/`-22`/`-95`, bounded `page_count`, NUL-terminated `text` within `ZD_PDF_TEXT_CAP` |
| URL | `zd_url_parse` | 9 seeds incl. `javascript:`/`data:`/malformed host/port/escapes, 512 alphabet-and-binary inputs, NULL input; asserts `0`/`-22` and a valid reject string |
| Formula | `zd_formula_parse`, `zd_formula_eval` | 12 seeds, 512 mutated inputs, NULL; asserts `0`/`-22` parse and `0`/`-22`/`-2` eval, `node_count <= ZD_FORMULA_NODES` |
| OCR | `zd_ocr_recognize` | image/dimension/language/output argument matrix (`-22`) and `-95` with no engine linked; never fabricated text |
| Font | `font8x8_glyph` | every printable code point has a non-blank glyph (space excepted); 256 random code points clamp out-of-range to `?` and never index past `font8x8_basic` |

**Honesty note:** ZEROOS ships no font *file* parser (only the compiled-in
8x8 bitmap table in `userspace/include/zeroos/font8x8.h`) and no image
decoder in the kernel or desktop core, and no shader parser exists at all.
The fuzzing covers the parsers that exist; "image/font/shader parser" in
section P is satisfied for PDF/URL/formula/OCR/font-lookup and explicitly
not-applicable for shaders, with no stub added.

## 5. Verification

| Gate | Command |
| --- | --- |
| GPU core host test + all hardware cores | `make BUILD=build hardware-core-test` (runs `build/gpu-core-test`) |
| Desktop core, compositor isolation, reset recovery, parser fuzz | `make BUILD=build desktop-check` |
| Section P evidence tripwire | `python3 tools/test_gpu_policy.py` |
| Kernel build | `make BUILD=build -j8 elf` |

## 6. Limitations

- No GPU driver, command ring, shader engine or GPU virtual memory: the
  command core gates the single present command today and is the policy a
  future accelerated driver must reuse.
- Surfaces created through `gpu_core_surface_create()` are not exposed to
  Ring-3 by a syscall; the live path validates scanout rects directly. The
  core's handle/owner/generation model exists as the tested contract for
  that future surface syscall.
- Dynamic display renegotiation/first GPU attach after boot are not
  performed by the kernel; recovery is the display service's explicit
  re-attach plus the compositor's scene rebuild.
- Font rendering has no fallback chain (fixed 8x8 table; glyph indices clamp
  to `?`); that bullet belongs to section Q and is not claimed here.
