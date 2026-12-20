#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${1:-build-stage1-soak}"
timeout_s="${2:-900}"

if [ "$timeout_s" != "900" ]; then
  echo "scheduler_soak_test: the audited Stage 1 wall-clock budget is 900 seconds" >&2
  exit 2
fi

cd "$repo_root"
bash tools/boot_test.sh --build-dir "$build_dir" --iterations 1 \
  --smp 4 --timeout "$timeout_s" \
  --milestones tools/stage1_scheduler_soak_milestones.txt

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac
serial_log="$build_root/serial-iteration-1.log"
[ -s "$serial_log" ] || {
  echo "scheduler_soak_test: QEMU serial evidence missing: $serial_log" >&2
  exit 1
}
python3 tools/check_scheduler_soak_log.py "$serial_log"
