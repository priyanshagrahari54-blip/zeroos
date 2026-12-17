#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=cert_lib.sh
source "$repo_root/tools/cert_lib.sh"

build_dir="${1:-build-stage1-soak}"
kernel_elf="$(cert_resolve_build "$build_dir")/zeroos.elf"

require_marker "stage1-scheduler-soak-cert" \
  "$repo_root/kernel/scheduler_stress.c" "$repo_root/kernel/kernel.c" -- \
  "ZEROOS: scheduler SMP soak started" \
  "ZEROOS: scheduler SMP soak progress" \
  "ZEROOS: scheduler SMP soak passed." \
  "ZEROOS: scheduler SMP soak result elapsed_ticks="

require_symbols "stage1-scheduler-soak-cert" "$kernel_elf" \
  scheduler_stress_start scheduler_stress_poll

echo "stage1-scheduler-soak-cert: PASS"
