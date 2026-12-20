#!/usr/bin/env bash
#
# ZEROOS ACPI S5 power-off gate.
#
# Boots the certification image built with ZEROOS_TEST_POWER_OFF, WITHOUT
# QEMU's -no-shutdown flag. Every other boot gate deliberately passes
# -no-shutdown and accepts a timeout as success; this one proves the opposite:
# the guest must write the ACPI S5 plan and QEMU must exit on its own.
#
# A QEMU timeout (exit status 124) is a FAILURE here: it means the guest never
# reached SLP_EN (or the platform ignored it), which is exactly the defect the
# gate exists to catch. Exit status 0 means QEMU shut down because the guest
# requested it.
#
# The serial log must also show, in order:
#   - the ACPI power layer parsed the FADT and resolved the DSDT _S5 package;
#   - the shutdown trigger fired after the full certification milestone chain;
#   - storage was quiesced (page-cache sync + filesystem clean commit) before
#     the SLP_TYP/SLP_EN writes were issued.
#
# Usage:
#   tools/poweroff_test.sh [--build-dir DIR] [--timeout S] [--smp N]
#   tools/poweroff_test.sh --serial-log FILE   # assert a captured log only
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir=build-poweroff
timeout_s=60
smp=2
serial_log=""

while [ $# -gt 0 ]; do
  case "$1" in
    --build-dir)  build_dir="$2"; shift 2 ;;
    --timeout)    timeout_s="$2"; shift 2 ;;
    --smp)        smp="$2"; shift 2 ;;
    --serial-log) serial_log="$2"; shift 2 ;;
    -h|--help)    sed -n '2,26p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "poweroff_test: unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

# assert_log <log> <label>
#   Verifies the ordered S5 evidence in a serial log. Reports every missing
#   line so a failed boot shows how far the kernel got.
assert_log() {
  local log="$1" label="$2"
  local missing=0 line
  local -a required=(
    "ZEROOS: ACPI power management initialized (fadt=1 s5=1"
    "ZEROOS: ACPI S5 certification shutdown triggered."
    "ZEROOS: power: storage quiesced; issuing S5 write plan"
    "ZEROOS: ACPI S5 power-off plan issued."
    "ZEROOS: scheduler certification passed."
    "ZEROOS: storage Stage 3 certification complete."
    "ZEROOS: session shell process reaped cleanly."
  )

  [ -f "$log" ] || { echo "$label: serial log not produced: $log" >&2; return 1; }

  if grep -q "ZEROOS PANIC:" "$log"; then
    echo "$label: FAIL - panic marker present" >&2
    grep "ZEROOS PANIC:" "$log" >&2 || true
    return 1
  fi
  for line in "${required[@]}"; do
    if ! grep -Fq "$line" "$log"; then
      echo "    missing: $line" >&2
      missing=$((missing + 1))
    fi
  done
  if [ "$missing" -gt 0 ]; then
    echo "$label: FAIL - $missing required S5 marker(s) absent" >&2
    tail -25 "$log" >&2 || true
    return 1
  fi

  # Ordering: the shutdown trigger follows the full milestone chain, and the
  # quiesce line precedes the plan-issued line.
  local triggered quiesced issued
  triggered=$(grep -nF "ZEROOS: ACPI S5 certification shutdown triggered." "$log" | head -1 | cut -d: -f1)
  quiesced=$(grep -nF "ZEROOS: power: storage quiesced; issuing S5 write plan" "$log" | head -1 | cut -d: -f1)
  issued=$(grep -nF "ZEROOS: ACPI S5 power-off plan issued." "$log" | head -1 | cut -d: -f1)
  if [ -z "$triggered" ] || [ -z "$quiesced" ] || [ -z "$issued" ] ||
     [ "$triggered" -ge "$quiesced" ] || [ "$quiesced" -ge "$issued" ]; then
    echo "$label: FAIL - S5 evidence out of order (trigger=$triggered quiesce=$quiesced issued=$issued)" >&2
    return 1
  fi
  local last_line
  last_line=$(tr -d '\r' < "$log" | grep -v '^[[:space:]]*$' | tail -1)
  if ! printf '%s\n' "$last_line" | grep -Fq "ZEROOS: ACPI S5 power-off plan issued."; then
    echo "$label: FAIL - log does not end immediately after the S5 plan (last line: $last_line)" >&2
    return 1
  fi

  echo "$label: PASS - ordered ACPI S5 evidence present (trigger=line $triggered)"
}

if [ -n "$serial_log" ]; then
  assert_log "$serial_log" "poweroff_test (offline log check)"
  exit 0
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  echo "poweroff_test: qemu-system-x86_64 not found; cannot execute the S5 gate." >&2
  exit 1
fi

iso="$build_root/zeroos.iso"
[ -f "$iso" ] || { echo "poweroff_test: image not found: $iso (run: make iso-poweroff)" >&2; exit 1; }

rm -f "$build_root/serial.log" "$build_root/debug.log" "$build_root/qemu.log"

# No -no-shutdown: the guest's SLP_EN write is what terminates QEMU. A timeout
# (124) means the guest never powered off and is a hard failure.
set +e
timeout --kill-after=5s "${timeout_s}s" qemu-system-x86_64 \
  -smp "$smp" \
  -cdrom "$iso" \
  -serial "file:$build_root/serial.log" \
  -display none -no-reboot \
  -debugcon "file:$build_root/debug.log" \
  -global isa-debugcon.iobase=0xe9 \
  -d int,guest_errors,cpu_reset \
  -D "$build_root/qemu.log"
qemu_status=$?
set -e

if [ "$qemu_status" -eq 124 ] || [ "$qemu_status" -eq 137 ]; then
  echo "poweroff_test: FAIL - QEMU had to be killed (status=$qemu_status); the guest never completed an ACPI S5 power-off." >&2
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi
if [ "$qemu_status" -ne 0 ]; then
  echo "poweroff_test: FAIL - QEMU exited with status $qemu_status (expected 0 from a guest-initiated ACPI power-off)." >&2
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  tail -40 "$build_root/qemu.log" 2>/dev/null || true
  exit 1
fi

assert_log "$build_root/serial.log" "poweroff_test"

echo "poweroff_test: PASS - QEMU exited on its own after the ACPI S5 power-off request"
