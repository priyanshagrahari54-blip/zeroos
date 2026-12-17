#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"
build_dir="${1:-build-stage1-race}"
timeout_s="${2:-540}"

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

if [[ ! "$timeout_s" =~ ^[0-9]+$ ]] || [ "$timeout_s" -lt 60 ]; then
  echo "scheduler_race_stress_test: timeout must be an integer >= 60 seconds" >&2
  exit 2
fi
for artifact in "$build_root/zeroos.elf" "$build_root/zeroos.iso"; do
  [ -s "$artifact" ] || {
    echo "scheduler_race_stress_test: required build artifact missing: $artifact" >&2
    exit 1
  }
done
command -v qemu-system-x86_64 >/dev/null 2>&1 || {
  echo "scheduler_race_stress_test: qemu-system-x86_64 not found" >&2
  exit 1
}

run_id="$(date -u '+%Y%m%dT%H%M%S%NZ')"
evidence_dir="$build_root/race-evidence-$run_id"
mkdir -p "$evidence_dir"
started_at="$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
qemu_bin="$(command -v qemu-system-x86_64)"

for smp in 2 4; do
  run_dir="$evidence_dir/smp-$smp"
  mkdir -p "$run_dir"
  serial_log="$run_dir/serial.log"
  debug_log="$run_dir/debug.log"
  qemu_log="$run_dir/qemu.log"
  timeout_log="$run_dir/timeout.log"
  stdout_log="$run_dir/stdout.log"

  # The bootstrap ACPI reader can identity-map only the first GiB; at 2 GiB
  # QEMU places its XSDT above that bound and the guest falls back to BSP-only.
  qemu_args=(
    -smp "$smp"
    -m 512
    -cdrom "$build_root/zeroos.iso"
    -netdev user,id=net0
    -device rtl8139,netdev=net0
    -serial "file:$serial_log"
    -display none
    -no-reboot
    -no-shutdown
    -debugcon "file:$debug_log"
    -global isa-debugcon.iobase=0xe9
    -device isa-debug-exit,iobase=0xf4,iosize=0x04
    -d guest_errors,cpu_reset
    -D "$qemu_log"
  )

  echo "scheduler_race_stress_test: starting H4 guest with smp=$smp timeout=${timeout_s}s"
  set +e
  LC_ALL=C timeout --verbose --kill-after=5s "${timeout_s}s" \
    "$qemu_bin" "${qemu_args[@]}" >"$stdout_log" 2>"$timeout_log"
  qemu_status=$?
  set -e
  printf '\nZEROOS_QEMU_STATUS=%s\n' "$qemu_status" >>"$timeout_log"

  if [ "$qemu_status" -ne 33 ]; then
    echo "scheduler_race_stress_test: smp=$smp expected QEMU isa-debug-exit status 33, got $qemu_status" >&2
    tail -40 "$timeout_log" 2>/dev/null || true
    tail -60 "$serial_log" 2>/dev/null || true
    tail -40 "$qemu_log" 2>/dev/null || true
    exit 1
  fi
  if grep -Fq "timeout: sending signal TERM to command" "$timeout_log"; then
    echo "scheduler_race_stress_test: smp=$smp ended by the timeout supervisor" >&2
    exit 1
  fi
  [ -f "$debug_log" ] && grep -Fq B "$debug_log" && grep -Fq L "$debug_log" || {
    echo "scheduler_race_stress_test: smp=$smp missing 32-bit/long-mode debug markers" >&2
    exit 1
  }
  python3 "$repo_root/tools/check_scheduler_race_log.py" \
    --log "$serial_log" --smp "$smp"
  echo "scheduler_race_stress_test: smp=$smp completed through guest debug-exit"
done

python3 "$repo_root/tools/create_scheduler_race_manifest.py" \
  --build-dir "$build_root" \
  --evidence-dir "$evidence_dir" \
  --timeout "$timeout_s" \
  --started-at "$started_at"

echo "scheduler_race_stress_test: PASS - 2-vCPU and 4-vCPU H4 evidence retained in $evidence_dir"
