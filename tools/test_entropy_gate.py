#!/usr/bin/env python3
"""Regression tests for the entropy readiness/health evidence (Section O).

Pins the three Section O closures so they cannot silently regress:

  * the CSPRNG and the fast non-cryptographic PRNG stay separate layers
    (the fast layer is never wired to ZEROOS_SYS_RANDOM, and kernel-internal
    jitter uses the fast layer so it cannot consume the CSPRNG stream);
  * entropy starvation fails closed (the pure gate lives in the core, the
    kernel module calls it, the kernel panics without a usable seed, and a
    certification-only fault injection plus CI gate prove the panic on a
    real boot);
  * the host suite covers both (random-core-test in `check:` and in the
    hardware-core-test target).
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
RANDOM_H = ROOT / "kernel/random.h"
RANDOM_C = ROOT / "kernel/random.c"
RANDOM_CORE = ROOT / "kernel/random_core.c"
SYSCALL_C = ROOT / "kernel/syscall.c"
BRIDGE_C = ROOT / "kernel/net_socket_bridge.c"
KERNEL_C = ROOT / "kernel/kernel.c"
TEST_C = ROOT / "tests/random_core_test.c"
MAKEFILE = ROOT / "Makefile"
WORKFLOW = ROOT / ".github/workflows/build.yml"
DOC = ROOT / "docs/ZEROOS_MASTER/ENTROPY_AND_TIME.md"


def fail(message):
    print(f"test_entropy_gate: FAIL: {message}")
    sys.exit(1)


def require(target, needle, why):
    text = target.read_text(encoding="utf-8") if isinstance(target, Path) else target
    label = (target.relative_to(ROOT) if isinstance(target, Path) else "source")
    if needle not in text:
        fail(f"{label}: {why} (missing {needle!r})")


def main():
    random_h = RANDOM_H.read_text(encoding="utf-8")
    random_c = RANDOM_C.read_text(encoding="utf-8")
    random_core = RANDOM_CORE.read_text(encoding="utf-8")
    syscall_c = SYSCALL_C.read_text(encoding="utf-8")
    bridge = BRIDGE_C.read_text(encoding="utf-8")
    kernel_c = KERNEL_C.read_text(encoding="utf-8")
    makefile = MAKEFILE.read_text(encoding="utf-8")
    workflow = WORKFLOW.read_text(encoding="utf-8")
    doc = DOC.read_text(encoding="utf-8")

    # 1. Fast PRNG is a distinct layer.
    for needle in ("struct zeroos_fast_prng",
                   "zeroos_fast_prng_seed",
                   "zeroos_fast_prng_next",
                   "zeroos_fast_prng_bytes",
                   "fast_random_u64",
                   "fast_random_ready"):
        require(RANDOM_H, needle, "fast PRNG declaration disappeared")
    if not re.search(r"NEVER exposed\s+\* through ZEROOS_SYS_RANDOM|never exposed through ZEROOS_SYS_RANDOM", random_h):
        fail("random.h must state the fast PRNG is not a syscall surface")
    require(RANDOM_CORE, "zeroos_fast_prng_seed",
            "fast PRNG implementation disappeared from the core")
    if "fast_random_" in syscall_c:
        fail("kernel/syscall.c wires the fast PRNG: ZEROOS_SYS_RANDOM must "
             "use the CSPRNG only")
    require(syscall_c, "random_fill(buffer,length)",
            "ZEROOS_SYS_RANDOM no longer draws from the CSPRNG")
    if re.search(r"\brandom_u64\s*\(", bridge):
        fail("net_socket_bridge.c draws from the CSPRNG for ephemeral ports; "
             "kernel jitter must use fast_random_u64()")
    require(BRIDGE_C, "fast_random_u64()",
            "ephemeral-port hints must come from the fast PRNG")
    require(RANDOM_C, "fast_random_u64",
            "kernel fast PRNG module state disappeared from random.c")
    require(RANDOM_C, "zeroos_fast_prng_seed",
            "random_init() must seed the fast layer")

    # 2. Entropy starvation fails closed.
    for needle in ("ZEROOS_RANDOM_MIN_SOURCES",
                   "struct zeroos_entropy_samples",
                   "zeroos_entropy_build_seed",
                   "zeroos_entropy_source_mask",
                   "zeroos_random_source_gate"):
        require(RANDOM_H, needle, "entropy gate declaration disappeared")
    require(RANDOM_CORE, "zeroos_entropy_build_seed",
            "entropy seed derivation must live in the pure core")
    require(RANDOM_C, "zeroos_entropy_build_seed(&samples",
            "random.c must delegate the fail-closed decision to the core")
    require(KERNEL_C, 'kernel_panic("kernel entropy source unavailable")',
            "the kernel must still panic on a starved boot")
    if "random_self_test()!=0" not in kernel_c:
        fail("the boot entropy self-test gate disappeared")
    require(KERNEL_C, "ZEROOS_TEST_ENTROPY_STARVATION",
            "certification-only starvation fault injection disappeared")
    require(RANDOM_C, "#ifdef ZEROOS_TEST_ENTROPY_STARVATION",
            "random.c must carry the starvation fault injection")
    require(WORKFLOW, "-DZEROOS_TEST_ENTROPY_STARVATION",
            "CI must boot the entropy-starvation fault image")
    require(WORKFLOW, "injected entropy starvation for fail-closed validation",
            "CI must assert the starvation injection marker")
    require(WORKFLOW, "ZEROOS PANIC: kernel entropy source unavailable",
            "CI must assert the fail-closed panic record")
    if re.search(r"ZEROOS_TEST_ENTROPY_STARVATION", makefile):
        fail("the starvation injection must stay an EXTRA_CFLAGS opt-in, "
             "never a Makefile default")

    # 3. Host coverage.
    test_c = TEST_C.read_text(encoding="utf-8")
    for needle in ("zeroos_random_source_gate",
                   "zeroos_entropy_build_seed",
                   "zeroos_entropy_source_mask",
                   "zeroos_fast_prng_seed",
                   "zeroos_fast_prng_next",
                   "zeroos_fast_prng_bytes"):
        require(TEST_C, needle, "random-core-test lost coverage")
    if "random-core-test" not in makefile:
        fail("Makefile lost the random-core-test target")
    check_line = next((line for line in makefile.splitlines()
                       if line.startswith("check:") and " iso " in line), "")
    if "hardware-core-test" not in check_line:
        fail("`check:` lost hardware-core-test (which runs random-core-test)")
    if "tests/random_core_test.c" not in makefile:
        fail("hardware-core-test no longer builds tests/random_core_test.c")

    # 4. Docs carry the Section O evidence.
    for needle in ("Section O", "fast PRNG", "entropy-starvation"):
        if needle not in doc:
            fail(f"ENTROPY_AND_TIME.md lost the Section O note ({needle!r})")

    print("test_entropy_gate: PASS")


if __name__ == "__main__":
    main()
