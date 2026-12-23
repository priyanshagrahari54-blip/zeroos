#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=cert_lib.sh
source "$repo_root/tools/cert_lib.sh"

# Build tree to certify; passed by the Makefile so BUILD= overrides are honored.
build_dir="${1:-build}"
build_root="$(cert_resolve_build "$build_dir")"

required_patterns=(
  "zpe_validate"
  "zpe_parse_imports"
  "zpe_bind_imports"
  "zcompat_translate_path"
  "zcompat_reg_resolve"
  "zcompat_dll_load"
  "zcompat_bind_imports"
  "zcompat_thread_create"
  "zcompat_thread_suspend"
  "zcompat_thread_resume"
  "zcompat_thread_exit"
  "zcompat_thread_terminate"
  "zcompat_thread_wait"
  "zandroid_runtime_wake"
  "zandroid_install_apk"
  "zandroid_translate_path"
  "zandroid_grant_permission"
  "zd_gaming_init"
)

for pattern in "${required_patterns[@]}"; do
  if ! grep -rnF "$pattern" "$repo_root/userspace" >/dev/null; then
    echo "stage8-compat-cert: missing required marker: $pattern" >&2
    exit 1
  fi
done

# The compat markers must be linked into the binary that is actually executed
# (audit D-61), not merely appear as text in a header or comment.
compat_tests="$build_root/compat-tests"
require_symbols "stage8-compat-cert" "$compat_tests" \
  zpe_validate zpe_parse_imports zpe_bind_imports \
  zcompat_translate_path zcompat_reg_resolve zcompat_dll_load \
  zcompat_bind_imports zcompat_thread_create zcompat_thread_suspend \
  zcompat_thread_resume zcompat_thread_exit zcompat_thread_terminate \
  zcompat_thread_wait \
  zandroid_runtime_wake zandroid_install_apk zandroid_translate_path \
  zandroid_grant_permission

# Guest controller capability probe (Stage 8): the
# ZEROOS_TEST_CONTROLLER_PROBE task in controller_probe.c exercises
# the kernel controller driver core claim gate: a controller is
# claimed only when registered AND tested AND connected, input
# reports from unclaimed devices are refused, and zero controllers
# are claimed (no gamepad device is bound in the gate machine). The
# guest run itself is proven by tools/controller_guest_test.sh (CI
# step Guest controller capability certification).
require_marker "stage8-compat-cert" \
  "$repo_root/kernel/controller_probe.c" "$repo_root/kernel/controller_core.c" -- \
  "ZEROOS: ctrl0: capability controllers_registered=" \
  "ZEROOS: ctrl0: untested controller refused vendor=" \
  "ZEROOS: ctrl0: input report policy verified" \
  "ZEROOS: ctrl0: controller capability probe complete" \
  "controller_device_claimed" \
  "controller_submit_report" \
  "controller_apply_deadzone"

# Run Windows and Android compatibility test suite
require_binary "stage8-compat-cert" "$build_dir" compat-tests

echo "stage8-windows-android-gaming-cert: PASS"
