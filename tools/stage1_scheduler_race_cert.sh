#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=cert_lib.sh
source "$repo_root/tools/cert_lib.sh"

build_dir="${1:-build-stage1-race}"
kernel_elf="$(cert_resolve_build "$build_dir")/zeroos.elf"

require_marker "stage1-scheduler-race-cert" \
  "$repo_root/kernel/kernel.c" "$repo_root/kernel/scheduler_race_stress.c" -- \
  "ZEROOS: H4 scheduler race stress started vcpus=" \
  "ZEROOS: H4 remote wait prepare/commit race complete attempts=10000" \
  "ZEROOS: H4 timed sleep timeout/wake/cancel complete attempts=10000" \
  "ZEROOS: H4 timed-sleep timer wrap complete" \
  "ZEROOS: H4 concurrent task_wake callers complete attempts=1000" \
  "ZEROOS: H4 child exit/wait/reap complete attempts=10000" \
  "ZEROOS: H4 process/thread/task reuse complete attempts=10000" \
  "ZEROOS: H4 scheduler race certification PASSED vcpus=" \
  "ZEROOS: H4 QEMU debug-exit success code=0x10." \
  "ZEROOS: H4 precondition diagnostics cpu=" \
  "scheduler_race_qemu_exit_failure"

require_symbols "stage1-scheduler-race-cert" "$kernel_elf" \
  scheduler_race_stress_run

python3 "$repo_root/tools/test_scheduler_race_contract.py"
echo "stage1-scheduler-race-cert: PASS"
