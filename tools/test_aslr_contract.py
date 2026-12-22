#!/usr/bin/env python3
"""Source-level contract guard for Stage 6 address-space randomization (ASLR).

Pins the properties that make the ASLR landing real rather than a comment:

  * the placement core (kernel/aslr_core.c) stays pure and host-tested
    (`aslr-core-test` in `check:`, tests/aslr_core_test.c);
  * the kernel glue (kernel/aslr.c) draws entropy only from the kernel CSPRNG
    (random_u64) and arms only after the entropy core is ready; the boot path
    calls aslr_self_test() after random_init() and panics on failure;
  * the user window is split into an image window, an unmapped guard gap and a
    stack window (kernel/user.h), and thread_create_user() accepts a stack top
    anywhere in the stack window rather than one fixed page;
  * every user-process launcher (session, storage probe, init/service/manager
    probes, dynamic probe, exec) places its stack through aslr_plan_stack() /
    aslr_map_stack() instead of mapping ZEROOS_USER_STACK_PAGE directly;
  * ET_DYN images (kernel/elf.c) are biased inside the image window while
    ET_EXEC images keep bias 0, and the dynamic loader slides its object pair
    as one image while keeping slot 0 byte-identical to the legacy layout;
  * the guest-visible boot milestone and the stage/CI evidence are wired.
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
ASLR_H = (ROOT / "kernel/aslr.h").read_text(encoding="utf-8")
ASLR_C = (ROOT / "kernel/aslr.c").read_text(encoding="utf-8")
ASLR_CORE_H = (ROOT / "kernel/aslr_core.h").read_text(encoding="utf-8")
ASLR_CORE_C = (ROOT / "kernel/aslr_core.c").read_text(encoding="utf-8")
USER_H = (ROOT / "kernel/user.h").read_text(encoding="utf-8")
USER_C = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
SESSION_C = (ROOT / "kernel/session.c").read_text(encoding="utf-8")
STORAGE_C = (ROOT / "kernel/storage/storage.c").read_text(encoding="utf-8")
ELF_C = (ROOT / "kernel/elf.c").read_text(encoding="utf-8")
ELF_H = (ROOT / "kernel/elf.h").read_text(encoding="utf-8")
EXEC_C = (ROOT / "kernel/exec.c").read_text(encoding="utf-8")
DYNLOAD_C = (ROOT / "kernel/elf_dynload.c").read_text(encoding="utf-8")
THREAD_C = (ROOT / "kernel/thread.c").read_text(encoding="utf-8")
KERNEL_C = (ROOT / "kernel/kernel.c").read_text(encoding="utf-8")
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")
WORKFLOW = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
MILESTONES = (ROOT / "tools/boot_milestones.txt").read_text(encoding="utf-8")
STAGE6 = (ROOT / "tools/stage6_security_update_recovery_cert.sh").read_text(encoding="utf-8")
CORE_TEST = (ROOT / "tests/aslr_core_test.c").read_text(encoding="utf-8")
MARKER = "ZEROOS: address-space randomization self-test passed."


def body(source: str, signature: str) -> str:
    start = source.find(signature)
    assert start >= 0, "missing function: " + signature
    opening = source.index("{", start)
    depth, index = 0, opening
    while index < len(source):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:index]
        index += 1
    raise AssertionError("unterminated function: " + signature)


def strip_c_comments(source: str) -> str:
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.S)
    return re.sub(r"//[^\n]*", "", source)


# ---- 1. Layout split lives in one place (kernel/user.h) --------------------
for needle in ("ZEROOS_USER_IMAGE_LIMIT", "ZEROOS_USER_STACK_WINDOW_LOW",
               "ZEROOS_USER_STACK_WINDOW_HIGH"):
    assert needle in USER_H, f"user.h lost the ASLR layout constant {needle}"
assert USER_H.index("ZEROOS_USER_IMAGE_LIMIT") < \
       USER_H.index("ZEROOS_USER_STACK_WINDOW_LOW") < \
       USER_H.index("ZEROOS_USER_STACK_WINDOW_HIGH"), \
    "user.h must declare the image limit, guard gap and stack window in order"


# ---- 2. Pure core stays pure and host-tested --------------------------------
for forbidden in ("process_address_space_", "page_alloc", "random_u64",
                  "random_fill", "spin_lock", "vmm_space_"):
    assert forbidden not in ASLR_CORE_C, \
        f"aslr_core.c must stay pure (found {forbidden!r})"
assert "zeroos_aslr_region_slots" in ASLR_CORE_C
assert "zeroos_aslr_region_place" in ASLR_CORE_C
assert "zeroos_aslr_region_place_high" in ASLR_CORE_C
assert "zeroos_aslr_stack_span_plan" in ASLR_CORE_C
assert "zeroos_aslr_core_self_test" in ASLR_CORE_C
assert "zeroos_aslr_region_place" in ASLR_CORE_H
assert "zeroos_aslr_stack_span_plan" in ASLR_CORE_H
for needle in ("zeroos_aslr_region_place_high", "zeroos_aslr_region_slots",
               "zeroos_aslr_stack_span_plan", "zeroos_aslr_core_self_test"):
    assert needle in CORE_TEST, f"tests/aslr_core_test.c lost coverage of {needle}"
assert "aslr-core-test:" in MAKEFILE, "Makefile lost the aslr-core-test target"
assert "tests/aslr_core_test.c" in MAKEFILE, \
    "Makefile no longer compiles tests/aslr_core_test.c"
check_line = next((line for line in MAKEFILE.splitlines()
                   if line.startswith("check:") and " iso " in line), "")
assert "aslr-core-test" in check_line, \
    "`check:` must run aslr-core-test"
assert "aslr-core-test" in next((line for line in MAKEFILE.splitlines()
                                 if line.startswith("stage6-security-cert:")), ""), \
    "stage6-security-cert must depend on aslr-core-test"


# ---- 3. Kernel glue draws only from the CSPRNG and fails closed ------------
glue = strip_c_comments(ASLR_C)
assert "random_u64()" in glue, "kernel/aslr.c must draw from the kernel CSPRNG"
assert "fast_random" not in glue, \
    "ASLR placement is a security decision and must not use the fast PRNG"
assert "random_ready()" in glue, \
    "kernel/aslr.c must gate on CSPRNG readiness"
selftest = body(glue, "int aslr_self_test(void)")
assert "zeroos_aslr_core_self_test()" in selftest, \
    "aslr_self_test must check the pure core contract"
assert "ZEROOS_USER_STACK_PAGE" in selftest and "ZEROOS_USER_STACK_TOP" in selftest, \
    "aslr_self_test must prove slot 0 reproduces the deterministic stack layout"
assert "aslr_armed = 0;" in selftest, \
    "aslr_self_test must start from a disarmed state"
assert "if (!random_ready())" in selftest, \
    "aslr_self_test must refuse to arm without CSPRNG readiness"
assert selftest.index("if (!random_ready())") < selftest.index("aslr_armed = 1;"), \
    "aslr_armed must not be set before the CSPRNG readiness gate"
assert "ZEROOS_USER_IMAGE_LIMIT" in selftest, \
    "aslr_self_test must prove the image window bound"
draw = body(glue, "static uint64_t aslr_draw(void)")
assert "aslr_armed" in draw and "random_ready()" in draw and "random_u64()" in draw, \
    "aslr_draw must return 0 when randomization is unarmed or the CSPRNG is not ready"
assert "atomic_u64_fetch_add" in glue and "atomic_u64_load" in glue, \
    "placement counter must be atomic"
plan_stack = body(glue, "int aslr_plan_stack(")
for needle in ("ZEROOS_USER_STACK_WINDOW_LOW", "ZEROOS_USER_STACK_WINDOW_HIGH",
               "zeroos_aslr_stack_span_plan", "aslr_draw()"):
    assert needle in plan_stack, f"aslr_plan_stack lost {needle}"
map_stack = body(glue, "int aslr_map_stack(")
assert "page_alloc_zero()" in map_stack and "VMM_NO_EXECUTE" in map_stack
assert "process_address_space_map_page" in map_stack
assert "plan->base + page * VMM_PAGE_SIZE" in map_stack, \
    "aslr_map_stack must map the planned span page by page from its planned base"
place = body(glue, "uint64_t aslr_place_image(")
assert "zeroos_aslr_region_place" in place and "aslr_draw()" in place


# ---- 4. Boot path arms ASLR after entropy init, fatal on failure -----------
boot = KERNEL_C
assert '#include "aslr.h"' in boot
assert "if (aslr_self_test()!=0)" in boot and \
       'kernel_panic("address-space randomization self-test failed")' in boot, \
    "kernel_main must panic when ASLR fails to arm"
random_at = boot.index("if (random_init()!=0)")
aslr_at = boot.index("aslr_self_test()")
assert random_at < aslr_at, \
    "aslr_self_test must run after random_init()"
assert MARKER in boot, "boot path lost the ASLR milestone"

# ---- 5. Window validation accepts a randomized stack top -------------------
thread_user = body(strip_c_comments(THREAD_C), "int thread_create_user(")
assert "ZEROOS_USER_STACK_WINDOW_LOW" in thread_user and \
       "ZEROOS_USER_STACK_WINDOW_HIGH" in thread_user, \
    "thread_create_user must accept any stack top inside the stack window"
assert "ZEROOS_USER_STACK_PAGE" not in thread_user, \
    "thread_create_user must not accept only the one deterministic stack page"
validate = body(strip_c_comments(USER_C), "int userspace_debug_validate(void)")
assert "ZEROOS_USER_STACK_WINDOW_LOW" in validate and \
       "ZEROOS_USER_STACK_WINDOW_HIGH" in validate, \
    "userspace_debug_validate must validate the stack window constants"

# ---- 6. Every launcher places its stack through the ASLR plan --------------
FIXED_STACK_PAGE = re.compile(r"\bZEROOS_USER_STACK_PAGE\b")
for name, source in (("session.c", SESSION_C), ("storage.c", STORAGE_C),
                     ("elf_dynload.c", DYNLOAD_C)):
    assert "aslr_plan_stack" in source and "aslr_map_stack" in source, \
        f"kernel/{name} must place user stacks through aslr_plan_stack/aslr_map_stack"
    assert not FIXED_STACK_PAGE.search(strip_c_comments(source)), \
        f"kernel/{name} still maps the fixed stack page directly"
assert "aslr_plan_stack" in USER_C and "aslr_map_stack" in USER_C, \
    "kernel/user.c must place user stacks through aslr_plan_stack/aslr_map_stack"
# In user.c the fixed stack-page constant may only survive as a constant sanity
# check inside userspace_debug_validate(); no launcher may map it.
user_code = strip_c_comments(USER_C)
validate_start = user_code.index("int userspace_debug_validate(void)")
assert not FIXED_STACK_PAGE.search(user_code[:validate_start]), \
    "a userspace launcher in kernel/user.c still maps the fixed stack page"
assert not FIXED_STACK_PAGE.search(user_code[user_code.index("}", validate_start):]), \
    "a userspace helper after userspace_debug_validate still maps the fixed stack page"
assert "aslr_plan_stack(1," in STORAGE_C, \
    "the storage probe must place a one-page stack"
session_body = strip_c_comments(SESSION_C)
assert "aslr_plan_stack(ZEROOS_USER_STACK_PAGES" in session_body, \
    "the session launcher must place a ZEROOS_USER_STACK_PAGES span"
assert "stack_plan.top" in session_body, \
    "the session launcher must start the thread at the planned stack top"
exec_body = strip_c_comments(EXEC_C)
assert "aslr_plan_stack(1,&stack_plan)" in exec_body, \
    "exec_spawn must place a randomized one-page stack"
spawn_only = exec_body[:exec_body.index("int exec_debug_validate(void)")]
assert not FIXED_STACK_PAGE.search(spawn_only), \
    "exec_spawn still uses the fixed stack page"
assert "ZEROOS_USER_STACK_WINDOW_LOW" in exec_body, \
    "exec_debug_validate must validate the ASLR stack window constants"
assert "aslr_unmap_stack" in exec_body, \
    "exec_spawn failure path must unmap the planned stack span"
assert "elf_unload_image(child,exec_workspace.image,image_size," in exec_body and \
       "&load_result)" in exec_body, \
    "exec_spawn must unload the image with its placement result"


# ---- 7. ET_DYN bias with ET_EXEC fixed --------------------------------------
elf = strip_c_comments(ELF_C)
assert '#include "aslr.h"' in ELF_C
collect_sig = elf[elf.index("static int elf_collect("):elf.index("{", elf.index("static int elf_collect("))]
assert "uint64_t slide" in collect_sig and "uint16_t *type_out" in collect_sig, \
    "elf_collect must take an ASLR slide and report the image type"
collect = body(elf, "static int elf_collect(")
assert "if (range_end(load_bias,slide,&load_bias)!=0)" in collect, \
    "the slide must only ever be applied to an ET_DYN load_bias"
assert "header->type==ZEROOS_ELF_ET_DYN" in collect, \
    "the collected type must be the ELF header type"
load = body(elf, "int elf_load_image(")
assert "aslr_place_image" in load, \
    "elf_load_image must randomize ET_DYN images through aslr_place_image"
assert "ZEROOS_USER_IMAGE_LIMIT" in load and "ZEROOS_USER_BASE" in load, \
    "elf_load_image must randomize inside the image window"
assert "image_type==ZEROOS_ELF_ET_DYN" in load, \
    "only ET_DYN images may be slid"
assert "placed-lowest" in load, \
    "the second collect pass must apply the slide relative to slot 0"
assert "elf_collect(image,image_size,segments,&segment_count,0," in load, \
    "the first collect pass must measure the slot-0 layout"
# ET_EXEC stays pinned: only the ET_DYN branch calls aslr_place_image, and the
# second collect pass is the only place a non-zero slide is passed in.
assert "if (image_type==ZEROOS_ELF_ET_DYN)" in load
assert load.count("aslr_place_image(") == 1, \
    "only one placement decision per image load"
unload_sig = "int elf_unload_image(struct process *process, const void *image,"
assert unload_sig in ELF_H and unload_sig in ELF_C
unload_head = ELF_C[ELF_C.index(unload_sig):ELF_C.index("{", ELF_C.index(unload_sig))]
assert "const struct zeroos_elf_load_result *placement" in unload_head, \
    "elf_unload_image must take the placement used at load time"
unload = body(elf, unload_sig)
assert "placement->lowest_address-ZEROOS_USER_BASE" in unload, \
    "elf_unload_image must recover the slide from the placement"


# ---- 8. Dynamic loader slides the object pair as one image -----------------
dyn = strip_c_comments(DYNLOAD_C)
assert "aslr_place_image" in dyn, \
    "elf_dynload_apply must randomize the ET_DYN object pair"
apply_head = dyn.index("uint64_t placed = aslr_place_image(")
assert "ZEROOS_USER_BASE" in dyn[apply_head:apply_head + 300], \
    "the dynamic loader must place the pair inside the image window"
assert "uint64_t slide = placed - ZEROOS_DYN_LOAD_BASE;" in dyn, \
    "slot 0 (placed == ZEROOS_DYN_LOAD_BASE) must give slide 0 for a byte-identical default layout"
slide_at = dyn.index("uint64_t slide = placed - ZEROOS_DYN_LOAD_BASE;")
seg = dyn[slide_at:slide_at + 500]
assert "biases[i] += slide;" in seg, \
    "the slide must shift both object biases together"
assert "ZEROOS_DYN_LOAD_BASE" in DYNLOAD_C, \
    "the legacy base must remain the slot-0 anchor"
probe = body(dyn, "int elf_dynload_run_probe(void)")
assert "aslr_plan_stack(1" in probe and "stack_plan.top" in probe, \
    "the dynamic probe launcher must use a randomized stack"
# default layout untouched: zeroos_dyn_plan_layout still lays out from the base
DYN_CORE_C = (ROOT / "kernel/elf_dynamic.c").read_text(encoding="utf-8")
assert "uint64_t cursor = ZEROOS_DYN_LOAD_BASE;" in DYN_CORE_C, \
    "zeroos_dyn_plan_layout must keep ZEROOS_DYN_LOAD_BASE as its slot-0 layout"


# No caller may still use the old three-argument unload shape.
stale = re.findall(r"elf_unload_image\([^;]*\)", "\n".join([USER_C, EXEC_C, SESSION_C, STORAGE_C, DYNLOAD_C]))
for call in stale:
    assert call.count(",") >= 3, f"elf_unload_image caller still uses 3 arguments: {call}"
assert "elf_unload_image(" in USER_C and "elf_unload_image(" in EXEC_C

# ---- 9. Boot-gate and certification evidence --------------------------------
assert MARKER in MILESTONES, "ASLR boot milestone missing from tools/boot_milestones.txt"
assert MILESTONES.count(MARKER) == 1, "ASLR boot milestone must be required exactly once"
assert MARKER in STAGE6, "stage6 cert must require the ASLR milestone"
assert "aslr_self_test" in STAGE6 and "zeroos_aslr_stack_span_plan" in STAGE6, \
    "stage6 cert must require the ASLR symbols"
assert "require_symbols" in STAGE6
stage6_symbols = STAGE6[STAGE6.index('require_symbols "stage6-security-cert" "$kernel_elf"'):
                        STAGE6.index('require_symbols "stage6-security-cert" "$kernel_elf"') + 900]
assert "aslr_self_test" in stage6_symbols and "aslr_place_image" in stage6_symbols
assert "aslr-core-test" in STAGE6, "stage6 cert must require the aslr-core-test binary"
invocation = "python3 tools/test_aslr_contract.py"
assert WORKFLOW.count(invocation) == 1, \
    "the ASLR contract guard must run in Build exactly once"
assert WORKFLOW.index(invocation) < WORKFLOW.index("- name: Install build and QEMU tools"), \
    "the ASLR contract guard must run before build tools are installed"
assert "aslr-contract-test:" in MAKEFILE, "Makefile lost the aslr-contract-test target"

print("ASLR contract: PASS")
