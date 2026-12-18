#!/usr/bin/env bash
#
# ZEROOS reboot-during-active-work gate (gap closure section AF).
#
# Boots the certification image built with ZEROOS_TEST_REBOOT_ACTIVE. Once
# every certification milestone finished, the kernel monitor arms one unit of
# active work in each class a power transition can interrupt (a queued block
# write on a paused ramdisk, an undelivered IPC message, an in-flight scanout
# present), runs the ordered shutdown and verifies the report records each
# class as abandoned, then requests a real platform reset.
#
# QEMU runs with -no-reboot, so the guest's reset request terminates the
# emulator (status 0). A timeout means the guest never issued the reset plan
# and is a FAILURE, exactly like the ACPI S5 gate.
#
# The serial log must show, in order:
#   - the reboot-during-active-work trigger fired after the milestone chain;
#   - the ordered shutdown quiesced every phase and recorded abandoned I/O,
#     IPC and GPU work;
#   - the gate verified that evidence;
#   - the platform reset request and the storage-quiesce line preceded the
#     reset write plan, which is the final serial output.
#
# Usage:
#   tools/reboot_active_test.sh [--build-dir DIR] [--timeout S] [--smp N]
#   tools/reboot_active_test.sh --serial-log FILE   # assert a captured log only
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir=build-reboot-active
timeout_s=60
smp=2
serial_log=""

while [ $# -gt 0 ]; do
  case "$1" in
    --build-dir)  build_dir="$2"; shift 2 ;;
    --timeout)    timeout_s="$2"; shift 2 ;;
    --smp)        smp="$2"; shift 2 ;;
    --serial-log) serial_log="$2"; shift 2 ;;
    -h|--help)    sed -n '2,27p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "reboot_active_test: unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

assert_log() {
  local log="$1" label="$2"
  local missing=0 line
  local -a required=(
    "ZEROOS: shutdown active-work core self-test passed."
    "ZEROOS: reboot during active work gate triggered."
    "ZEROOS: shutdown active-work quiesced: phases=8 escalations="
    "ZEROOS: reboot during active work evidence verified: io="
    "ZEROOS: platform reset requested ("
    "ZEROOS: power: storage quiesced; issuing reset write plan"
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
    echo "$label: FAIL - $missing required reboot-active marker(s) absent" >&2
    tail -25 "$log" >&2 || true
    return 1
  fi

  # The abandoned-work counters must all be non-zero: the gate exists to prove
  # a transition during active work retires exactly what it interrupted.
  if ! grep -Eq "ZEROOS: shutdown active-work quiesced: phases=8 escalations=[1-9][0-9]* io_abandoned=[1-9][0-9]* ipc_abandoned=[1-9][0-9]* gpu_abandoned=[1-9][0-9]* " "$log"; then
    echo "$label: FAIL - shutdown report does not record abandoned I/O, IPC and GPU work" >&2
    grep "shutdown active-work quiesced" "$log" >&2 || true
    return 1
  fi

  local triggered verified requested quiesced plan
  triggered=$(grep -nF "ZEROOS: reboot during active work gate triggered." "$log" | head -1 | cut -d: -f1)
  verified=$(grep -nF "ZEROOS: reboot during active work evidence verified: io=" "$log" | head -1 | cut -d: -f1)
  requested=$(grep -nF "ZEROOS: platform reset requested (" "$log" | head -1 | cut -d: -f1)
  quiesced=$(grep -nF "ZEROOS: power: storage quiesced; issuing reset write plan" "$log" | head -1 | cut -d: -f1)
  plan=$(grep -nF "ZEROOS: power: storage quiesced; issuing reset write plan" "$log" | tail -1 | cut -d: -f1)
  if [ -z "$triggered" ] || [ -z "$verified" ] || [ -z "$requested" ] || [ -z "$quiesced" ] ||
     [ "$triggered" -ge "$verified" ] || [ "$verified" -ge "$quiesced" ] ||
     [ "$requested" -ge "$quiesced" ]; then
    echo "$label: FAIL - reboot-active evidence out of order (trigger=$triggered verified=$verified requested=$requested quiesced=$quiesced)" >&2
    return 1
  fi
  local last_line
  last_line=$(tr -d '\r' < "$log" | grep -v '^[[:space:]]*$' | tail -1)
  if ! printf '%s\n' "$last_line" | grep -Fq "ZEROOS: power: storage quiesced; issuing reset write plan"; then
    echo "$label: FAIL - log does not end at the reset write plan (last line: $last_line)" >&2
    return 1
  fi

  echo "$label: PASS - ordered reboot-during-active-work evidence present (trigger=line $triggered)"
}

if [ -n "$serial_log" ]; then
  assert_log "$serial_log" "reboot_active_test (offline log check)"
  exit 0
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  echo "reboot_active_test: qemu-system-x86_64 not found; cannot execute the reboot gate." >&2
  exit 1
fi

iso="$build_root/zeroos.iso"
[ -f "$iso" ] || { echo "reboot_active_test: image not found: $iso (run: make iso-reboot-active)" >&2; exit 1; }

rm -f "$build_root/serial.log" "$build_root/debug.log" "$build_root/qemu.log"

# With -no-reboot the guest reset request ends QEMU (status 0). A timeout
# (124) means the reset plan was never issued and is a hard failure.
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
  echo "reboot_active_test: FAIL - QEMU had to be killed (status=$qemu_status); the guest never completed the platform reset." >&2
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi
if [ "$qemu_status" -ne 0 ]; then
  echo "reboot_active_test: FAIL - QEMU exited with status $qemu_status (expected 0 from a guest-initiated reset)." >&2
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  tail -40 "$build_root/qemu.log" 2>/dev/null || true
  exit 1
fi

assert_log "$build_root/serial.log" "reboot_active_test"

echo "reboot_active_test: PASS - QEMU exited on its own after the reboot during active work"
