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
  "zcompat_translate_path"
  "zcompat_reg_resolve"
  "zcompat_dll_load"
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
  zpe_validate zcompat_translate_path zcompat_reg_resolve zcompat_dll_load \
  zandroid_runtime_wake zandroid_install_apk zandroid_translate_path \
  zandroid_grant_permission

# Run Windows and Android compatibility test suite
require_binary "stage8-compat-cert" "$build_dir" compat-tests

echo "stage8-windows-android-gaming-cert: PASS"
