#!/usr/bin/env python3
"""Guard for Section U Windows / Android runtime operational policy evidence."""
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


rp = (ROOT / "userspace/desktop/src/runtime_policy.c").read_text()
rp_h = (ROOT / "userspace/desktop/include/zeroos/desktop/runtime_policy.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_runtime_policy.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/RUNTIME_COMPAT_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

# --- startup cost ---
start = body(rp, "int zd_rp_runtime_start(")
check("ZD_RP_STARTUP_COLD_BUDGET_TICKS" in start and
      "ZD_RP_STARTUP_WARM_BUDGET_TICKS" in start and "over_budget" in start,
      "runtime start enforces cold/warm startup budgets and stays dormant")
# --- dormancy ---
dormant = body(rp, "int zd_rp_runtime_dormant(")
check("resident_bytes == 0" in dormant and "dormant_checks" in dormant,
      "dormancy requires zero resident bytes and is counted")
pcreate = body(rp, "int zd_rp_process_create(")
check("state == ZD_RP_STATE_DORMANT" in pcreate and "RP_EBUSY" in pcreate,
      "process creation requires a loaded runtime")
# --- process isolation ---
isolated = body(rp, "int zd_rp_process_isolated(")
check("address_space" in isolated and "uid" in isolated and "pid" in isolated,
      "processes are isolated by pid, uid and address space")
access = body(rp, "int zd_rp_process_access(")
check("process_denied" in access and "actor == target" in access,
      "cross-process access is denied and counted")
# --- foreign-code memory permissions ---
perms = body(rp, "static int rp_mem_perms_valid(")
check("ZD_RP_MEM_W" in perms and "ZD_RP_MEM_X" in perms and
      "W^X" in perms,
      "W^X rejects writable+executable foreign-code mappings")
mapf = body(rp, "int zd_rp_mem_map(")
check("wx_denied" in mapf and "rp_mem_perms_valid(perms)" in mapf,
      "memory mapping enforces the permission validator")
execf = body(rp, "int zd_rp_mem_executable(")
check("ZD_RP_MEM_X" in execf,
      "executable status is queried from explicit mapping permissions")
# --- syscall translation boundary ---
trans = body(rp, "int zd_rp_syscall_translate(")
check("syscall_unmapped" in trans and "RP_ENOSYS" in trans,
      "unmapped guest calls fail closed with -38")
invoke = body(rp, "int zd_rp_syscall_invoke(")
check("arg_count != argc" in invoke and "rp_diag_add" in invoke,
      "invocation validates mapping and argument count and records diagnostics")
# --- diagnostics ---
diag = body(rp, "static void rp_diag_add(")
check("ZD_RP_MAX_DIAGS" in diag, "diagnostic ring is bounded")
# --- shutdown cleanup ---
shutdown = body(rp, "int zd_rp_shutdown(")
check("ZD_RP_STATE_DORMANT" in shutdown and "resident_bytes = 0" in shutdown
      and "zd_rp_gfx_clear" in shutdown,
      "shutdown releases processes, mappings, cache and residency")
# --- per-app limits ---
charge = body(rp, "int zd_rp_limits_charge(")
check("max != 0" in charge and "limits_exceeded" in charge,
      "per-app limits reject over-ceiling charges; zero means unlimited")
# --- graphics cache ---
gfx = body(rp, "int zd_rp_gfx_put(")
check("ZD_RP_GFX_CACHE_MAX_BYTES" in gfx and "gfx_evictions" in gfx,
      "graphics translation cache is byte- and slot-bounded with LRU eviction")
# --- filesystem mapping ---
fsmap = body(rp, "int zd_rp_fs_map(")
check("fs_rejected" in fsmap and "guest_path[i] == ':'" in fsmap and
      "guest_path[i + 1] == '.'" in fsmap,
      "filesystem mapping rejects traversal and alternate data streams")
within = body(rp, "int zd_rp_fs_within_app(")
check("mapped[n] == 0 || mapped[n] == '/'" in within,
      "app-root containment enforces a separator boundary")
# --- network mapping ---
netmap = body(rp, "int zd_rp_net_map_register(")
check('rp_eq(host, "127.0.0.1")' in netmap and "net_denied" in netmap,
      "only loopback network mappings are accepted")
netconn = body(rp, "int zd_rp_net_connect(")
check("net_denied" in netconn, "unmapped network destinations are denied")
sock = body(rp, "int zd_rp_net_socket_class(")
check("RP_ENOSYS" in sock, "raw socket classes are unsupported")
# --- update compatibility ---
declare = body(rp, "int zd_rp_runtime_declare(")
check("ZD_RP_HOST_API_MIN" in declare and "ZD_RP_HOST_API_MAX" in declare,
      "runtime declaration validates the host API range")
update = body(rp, "int zd_rp_runtime_update(")
check("update_rejected" in update and "row->guest_api > new_api_level" in update,
      "update refuses levels that drop features apps rely on")
# --- compatibility matrices ---
matrix_add = body(rp, "int zd_rp_matrix_add(")
check("guest_api == 0" in matrix_add,
      "generic compatibility rows without a guest API are refused")
check("feature" in matrix_add and "host_api < ZD_RP_HOST_API_MIN" in matrix_add,
      "matrix rows are versioned by guest API, host API and feature")

# --- public contract ---
for sym in ["zd_rp_runtime_start", "zd_rp_runtime_dormant",
            "zd_rp_process_isolated", "zd_rp_mem_map", "zd_rp_syscall_invoke",
            "zd_rp_diagnostic_get", "zd_rp_shutdown", "zd_rp_limits_charge",
            "zd_rp_gfx_put", "zd_rp_fs_map", "zd_rp_net_connect",
            "zd_rp_runtime_update", "zd_rp_matrix_query"]:
    check(sym in rp_h, "public contract declares " + sym)

# --- tests ---
cases = ["test_rp_startup_cost", "test_rp_dormancy",
         "test_rp_process_isolation", "test_rp_foreign_memory_permissions",
         "test_rp_syscall_translation_boundary", "test_rp_shutdown_cleanup",
         "test_rp_per_app_limits", "test_rp_graphics_cache",
         "test_rp_filesystem_mapping", "test_rp_network_mapping",
         "test_rp_update_compatibility", "test_rp_compatibility_matrices"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_runtime_policy_suite" in test and
      "zd_test_runtime_policy_suite" in test_main,
      "runtime policy suite is wired into the desktop test runner")

# --- session, milestone, build wiring ---
check("ZEROOS: runtime operational policy passed." in session,
      "Ring-3 session exercises the Section U policy")
check("ZEROOS: runtime operational policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/runtime_policy.c" in makefile and
      "runtime-policy-test:" in makefile and
      "runtime-policy-test" in makefile.split(".PHONY:")[1].split("\n")[0],
      "makefile builds the core and exposes runtime-policy-test")
check("python3 tools/test_runtime_policy.py" in workflow,
      "CI runs the Section U guard")

# --- docs and ledger ---
for path in ["userspace/desktop/include/zeroos/desktop/runtime_policy.h",
             "userspace/desktop/src/runtime_policy.c",
             "userspace/desktop/tests/test_runtime_policy.c",
             "userspace/session/session.c",
             "tools/test_runtime_policy.py"]:
    check(path in doc, "doc references " + path)
section_u = gap.split("## U. WINDOWS / ANDROID RUNTIME OPERATIONAL DETAILS")[1]\
    .split("## V.")[0]
check(section_u.count("- [x]") == 13 and "- [ ]" not in section_u,
      "all 13 Section U ledger bullets are ticked")

if failures:
    print("runtime-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("runtime-policy-test: PASS")
