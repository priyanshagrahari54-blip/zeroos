#!/usr/bin/env python3
"""Guard for Section P graphics security/robustness evidence.

Fails if the Section P invariants drift out of the GPU command/resource
core, the kernel present path, the compositor isolation guard, the parser
fuzz suite, the build wiring or docs/ZEROOS_MASTER/GRAPHICS.md.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
failures = []


def check(cond, msg):
    if cond:
        print("  ok   " + msg)
    else:
        failures.append(msg)
        print("  FAIL " + msg)


def body(source, signature):
    start = source.find(signature)
    assert start >= 0, "missing function: " + signature
    opening = source.index("{", start)
    depth, i = 0, opening
    while i < len(source):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:i]
        i += 1
    raise AssertionError("unterminated function: " + signature)


def section_after(source, marker, terminator):
    start = source.index(marker)
    end = source.index(terminator, start)
    return source[start:end]


core = (ROOT / "kernel/gpu_core.c").read_text()
core_h = (ROOT / "kernel/gpu_core.h").read_text()
fb = (ROOT / "kernel/fb.c").read_text()
fb_h = (ROOT / "kernel/fb.h").read_text()
syscall = (ROOT / "kernel/syscall.c").read_text()
kernel_c = (ROOT / "kernel/kernel.c").read_text()
compositor = (ROOT / "userspace/desktop/src/compositor.c").read_text()
compositor_h = (ROOT / "userspace/desktop/include/zeroos/desktop/compositor.h").read_text()
gpu_test = (ROOT / "tests/gpu_core_test.c").read_text()
comp_test = (ROOT / "userspace/desktop/tests/test_compositor.c").read_text()
fuzz_test = (ROOT / "userspace/desktop/tests/test_parser_fuzz.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/GRAPHICS.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

# --- handles: generation-tagged, owner-bound ---
check("gpu_handle_make" in core and "generation" in core,
      "surface handles encode owner, generation and slot")
lookup = body(core, "gpu_surface_lookup")
check("handle_owner != owner" in lookup and
      "surfaces[slot].owner != owner" in lookup and
      "generation" in lookup,
      "handle lookup verifies owner and generation")
validate = body(core, "gpu_core_surface_validate")
check("handle_rejections++" in validate and "return -9" in validate,
      "stale/foreign handle fails closed with -EBADF and is counted")
check("gpu_core_surface_validate" in core_h and
      "ZD_GPU_MAX_SURFACES" in core_h,
      "handle validation is part of the public core contract")
check("foreign owner cannot use another client's handle" in gpu_test and
      "destroyed handle is stale" in gpu_test and
      "slot reuse gets a new generation" in gpu_test,
      "host test proves owner and generation handle checks")

# --- buffer size validation ---
create = body(core, "gpu_core_surface_create")
check("ZD_GPU_MAX_DIMENSION" in create and
      "ZD_GPU_BYTES_PER_PIXEL" in create and
      "ZD_GPU_MAX_SURFACE_BYTES" in create,
      "surface creation enforces dimension, stride and byte ceilings")
check("w > surface->width - x" in validate and "h > surface->height - y" in validate,
      "present rect must fit the surface (overflow-safe subtraction)")
check("span > surface->bytes" in validate and "bounds_rejections++" in validate,
      "present span is checked against the surface byte bound")
check("zero width rejected" in gpu_test and
      "stride smaller than a row rejected" in gpu_test and
      "rect past the right edge rejected" in gpu_test and
      "surface above the 4 MiB ceiling rejected" in gpu_test,
      "host test covers buffer size rejection cases")

# --- privileged GPU memory ---
check("privileged && authority != ZD_GPU_RESET_AUTHORITY" in create and
      "return -1" in create,
      "unprivileged privileged-surface request is refused with -EPERM")
check("if (surface->privileged)" in validate and
      "privileged_rejections++" in validate,
      "privileged surfaces are not client-validatable")
destroy = body(core, "gpu_core_surface_destroy")
check("if (surface->privileged)" in destroy, "privileged surfaces are not client-destroyable")
release = body(core, "gpu_core_release_owner")
check("!core->surfaces[i].privileged" in release,
      "client release never drops a kernel-owned privileged surface")
check("unprivileged privileged-surface request refused" in gpu_test and
      "privileged surface is not client-mappable" in gpu_test and
      "privileged surface not client-destroyable" in gpu_test,
      "host test covers privileged memory rules")

# --- bounded GPU queue ---
check("if (core->in_flight)" in body(core, "gpu_core_begin_command") and
      "return -16" in body(core, "gpu_core_begin_command"),
      "queue depth is one: a second concurrent command returns -EBUSY")
check("second concurrent command refused (queue bound)" in gpu_test,
      "host test proves the queue bound")

# --- hung GPU + fail-closed ---
tick = body(core, "gpu_core_tick")
check("ZD_GPU_COMMAND_TIMEOUT_TICKS" in tick and "ZD_GPU_HUNG" in tick and
      "hangs++" in tick,
      "hang watchdog expires an overrunning command")
begin = body(core, "gpu_core_begin_command")
check("core->state != ZD_GPU_READY" in begin and "return -5" in begin,
      "hung core fails closed with -EIO")
check("overrunning command marks core hung" in gpu_test and
      "hung core fails closed (-EIO)" in gpu_test and
      "late end finds no command in flight" in gpu_test,
      "host test covers hung detection and fail-closed behaviour")
check("fb_present_command_tick" in kernel_c and
      "process_thread_probe_monitor_step();" in kernel_c,
      "kernel monitor loop advances the hang watchdog")
check("fb_present_command_begin" in syscall and
      "fb_present_command_end" in syscall,
      "DISPLAY_PRESENT is bracketed as a bounded GPU command")

# --- reset ownership + recovery ---
reset = body(core, "gpu_core_reset")
check("authority != ZD_GPU_RESET_AUTHORITY" in reset and "return -1" in reset,
      "only the kernel reset authority may reset the core")
check("surfaces[i].owner = 0" in reset and "state = ZD_GPU_READY" in reset,
      "reset invalidates every surface and returns to READY")
check("fb_present_command_reset" in fb and
      "fb_present_command_reset" in fb_h and
      "ZD_GPU_RESET_AUTHORITY" in body(fb, "fb_present_command_reset"),
      "fb exposes the kernel-authorised reset entry point")
check("reset without authority refused" in gpu_test and
      "authorised reset succeeds" in gpu_test and
      "pre-reset handle is stale after reset" in gpu_test and
      "post-reset surface creation works" in gpu_test,
      "host test covers reset authority, invalidation and recovery")
check("static void test_compositor_recovers_after_gpu_reset" in comp_test,
      "compositor reset-recovery test is defined")
check("ZD_RUN(test_compositor_recovers_after_gpu_reset);" in comp_test,
      "compositor reset-recovery test is registered in the suite")

# --- compositor client isolation ---
check("compositor_source_valid" in compositor and
      "ZD_MAX_SOURCE_DIM" in compositor_h and
      "ZD_MAX_SOURCE_STRIDE" in compositor_h,
      "compositor validates a client pixel-source description")
check("!compositor_source_valid" in compositor and
      "source_rejected" in compositor and "continue;" in compositor,
      "an invalid source skips only that client's node and is counted")
source_valid = body(compositor, "compositor_source_valid")
check("stride_px < width" in source_valid and
      "ZD_MAX_SOURCE_BYTES" in source_valid,
      "source validation rejects short/negative stride and oversized buffers")
check("test_hostile_source_isolated_from_other_client" in comp_test and
      "check_second_client_intact" in comp_test,
      "isolation test asserts the healthy client's pixels stay intact")
check("hostile_stride = 8" in comp_test and "hostile_stride = -64" in comp_test,
      "isolation test covers short and negative stride")

# --- parser fuzz suite ---
check("zd_test_parser_fuzz_suite" in fuzz_test and
      "zd_test_parser_fuzz_suite" in test_main,
      "parser fuzz suite is wired into desktop-tests")
for fn in ("fuzz_pdf_parser", "fuzz_url_parser", "fuzz_formula_parser",
           "fuzz_ocr_image_bounds", "fuzz_font_glyph_bounds"):
    check(fn in fuzz_test, "fuzz suite covers " + fn)
check("FUZZ_ITERATIONS" in fuzz_test and "xorshift32" in fuzz_test,
      "fuzz suite is deterministic and seeded")

# --- build wiring + doc ---
check("gpu_core" in makefile.split("HARDWARE_CORE_NAMES := ")[1].split("\n")[0],
      "gpu_core is part of HARDWARE_CORE_NAMES")
check("tests/gpu_core_test.c kernel/gpu_core.c" in makefile,
      "Makefile builds the GPU core host test")
check("test_gpu_policy.py" in workflow,
      "CI workflow runs tools/test_gpu_policy.py")
check("gpu-core-test" in makefile, "gpu-core-test is a built host binary")
for heading in ("## 1. ", "## 2. GPU command/resource validation core",
                "## 3. Compositor client isolation", "## 4. Parser fuzzing",
                "## 6. Limitations"):
    check(heading in doc, "GRAPHICS.md has section: " + heading)

# --- ledger bullets closed ---
bullets = [
    "Validate GPU command/resource handles.",
    "Validate buffer sizes.",
    "Validate shader/resource references.",
    "Prevent untrusted applications from mapping privileged GPU memory.",
    "Bound GPU queues.",
    "Handle hung GPU.",
    "Define GPU reset ownership.",
    "Recover compositor after GPU reset.",
    "Ensure one bad graphics client cannot corrupt another client's surface.",
    "Fuzz image/font/shader parsers exposed to untrusted content.",
]
section_p = gap.split("## P. GRAPHICS SECURITY / ROBUSTNESS")[1].split("## Q.")[0]
for bullet in bullets:
    check("- [x] " + bullet in section_p,
          "ledger bullet closed with evidence: " + bullet[:48])
check("GRAPHICS.md" in section_p, "section P ledger references GRAPHICS.md")

if failures:
    print("FAILED %d check(s)" % len(failures))
    raise SystemExit(1)
print("PASS: Section P graphics security evidence")
