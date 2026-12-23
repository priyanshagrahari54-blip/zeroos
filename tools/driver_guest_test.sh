#!/usr/bin/env bash
#
# ZEROOS guest driver-isolation gate (Stage 4, "driver failure is
# isolated from unrelated services").
#
# Boots the certification image built with ZEROOS_TEST_DRIVER_ISOLATION.
# A supervisor task owns a simulated serving driver (worker task +
# driver_core instance); the probe injects a worker failure and the
# supervisor must detect the stalled heartbeat, isolate the instance
# (FAILED + cleanup releasing every resource), restart a fresh serving
# instance, and prove an unrelated witness task kept advancing across
# the fault window. The serial log must show the ordered driver0
# evidence and no probe-failure line.
#
# The guest stays running (interactive session), so QEMU is stopped by
# the timeout with -no-shutdown, exactly like the boot matrix: status
# 124/137 plus GNU timeout's own TERM marker is the expected stop, and
# any other exit (or a missing marker) fails the gate.
#
# Usage:
#   tools/driver_guest_test.sh [--build-dir DIR] [--timeout S] [--smp N]
#   tools/driver_guest_test.sh --serial-log FILE   # assert a captured log only
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir=build-driverprobe
timeout_s=60
smp=2
serial_log=""

while [ $# -gt 0 ]; do
  case "$1" in
    --build-dir)  build_dir="$2"; shift 2 ;;
    --timeout)    timeout_s="$2"; shift 2 ;;
    --smp)        smp="$2"; shift 2 ;;
    --serial-log) serial_log="$2"; shift 2 ;;
    -h|--help)    sed -n '2,30p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "driver_guest_test: unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

# dump_driver0_lines <log>
#   Emit every driver0 serial line as a CI annotation (capped). The raw
#   log tail is useless for diagnosis because the periodic timer-tick
#   line floods it; the driver0 lines show exactly how far the probe got.
dump_driver0_lines() {
  local log="$1"
  local lines
  lines=$(grep "ZEROOS: driver0:" "$log" 2>/dev/null | tr '\r\n' ' ' | cut -c1-3500)
  echo "::error title=driver0 serial lines::${lines:-none}" >&2
}

# assert_log <log> <label>
#   Verifies the ordered guest driver-isolation evidence in a serial log.
assert_log() {
  local log="$1" label="$2"
  local missing=0 line
  local -a required=(
    "ZEROOS: driver0: serving heartbeat="
    "ZEROOS: driver0: fault injected."
    "ZEROOS: driver0: isolated resources_released=3 witness_advanced="
    "ZEROOS: driver0: restarted serving heartbeat="
    "ZEROOS: driver0: driver isolation probe complete isolated=1 restarted=1 witness_ok=1."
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
      echo "::error title=driver_guest_test missing marker::$line" >&2
      missing=$((missing + 1))
    fi
  done
  if [ "$missing" -gt 0 ]; then
    echo "$label: FAIL - $missing required guest-driver marker(s) absent" >&2
    dump_driver0_lines "$log"
    tail -25 "$log" >&2 || true
    return 1
  fi

  # The isolation line must carry the released-resource count (3) and a
  # nonzero witness advance; the completion line's witness_ok=1 verdict
  # (computed in the guest against the >=20 floor) is asserted above.
  if ! grep -Eq "ZEROOS: driver0: isolated resources_released=3 witness_advanced=[1-9][0-9]*\\." "$log"; then
    echo "$label: FAIL - isolated line carries no nonzero witness advance" >&2
    dump_driver0_lines "$log"
    return 1
  fi
  # A failed probe step must never coexist with the completion line.
  if grep -Eq "ZEROOS: driver0: probe failed" "$log"; then
    echo "$label: FAIL - a probe step reported failure" >&2
    dump_driver0_lines "$log"
    return 1
  fi

  # Ordering: serving -> fault -> isolated -> restarted -> complete.
  local serving fault isolated restarted complete
  serving=$(grep -nF "ZEROOS: driver0: serving heartbeat=" "$log" | head -1 | cut -d: -f1)
  fault=$(grep -nF "ZEROOS: driver0: fault injected." "$log" | head -1 | cut -d: -f1)
  isolated=$(grep -nF "ZEROOS: driver0: isolated resources_released=3" "$log" | head -1 | cut -d: -f1)
  restarted=$(grep -nF "ZEROOS: driver0: restarted serving heartbeat=" "$log" | head -1 | cut -d: -f1)
  complete=$(grep -nF "ZEROOS: driver0: driver isolation probe complete" "$log" | head -1 | cut -d: -f1)
  if [ -z "$serving" ] || [ -z "$fault" ] || [ -z "$isolated" ] || [ -z "$restarted" ] || [ -z "$complete" ] ||
     [ "$serving" -ge "$fault" ] || [ "$fault" -ge "$isolated" ] ||
     [ "$isolated" -ge "$restarted" ] || [ "$restarted" -ge "$complete" ]; then
    echo "$label: FAIL - guest-driver evidence out of order (serving=$serving fault=$fault isolated=$isolated restarted=$restarted complete=$complete)" >&2
    dump_driver0_lines "$log"
    return 1
  fi

  echo "$label: PASS - ordered guest-driver evidence present (isolated=line $isolated complete=line $complete)"
}

if [ -n "$serial_log" ]; then
  assert_log "$serial_log" "driver_guest_test (offline log check)"
  exit 0
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  echo "driver_guest_test: qemu-system-x86_64 not found; cannot execute the guest driver gate." >&2
  exit 1
fi

iso="$build_root/zeroos.iso"
[ -f "$iso" ] || { echo "driver_guest_test: image not found: $iso (run: make iso-driver-probe)" >&2; exit 1; }

rm -f "$build_root/serial.log" "$build_root/debug.log" "$build_root/qemu.log" "$build_root/timeout.log"

# With -no-shutdown a healthy guest remains alive until the timeout, which
# is the stop condition (the same contract as tools/boot_test.sh). The
# verbose timeout log proves the deadline, not an external kill, ended
# the run.
set +e
LC_ALL=C timeout --verbose --kill-after=5s "${timeout_s}s" qemu-system-x86_64 \
  -smp "$smp" \
  -cdrom "$iso" \
  -serial "file:$build_root/serial.log" \
  -display none -no-reboot -no-shutdown \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
  -debugcon "file:$build_root/debug.log" \
  -global isa-debugcon.iobase=0xe9 \
  -d int,guest_errors,cpu_reset \
  -D "$build_root/qemu.log" 2>"$build_root/timeout.log"
qemu_status=$?
set -e

if [ "$qemu_status" -ne 124 ] && [ "$qemu_status" -ne 137 ]; then
  echo "driver_guest_test: FAIL - QEMU exited unexpectedly (status=$qemu_status; expected timeout 124 or forced-kill status 137)" >&2
  tail -40 "$build_root/timeout.log" 2>/dev/null || true
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi
if ! grep -Fq "timeout: sending signal TERM to command" "$build_root/timeout.log"; then
  echo "driver_guest_test: FAIL - QEMU returned a timeout-like status without the timeout supervisor sending TERM at the requested deadline (status=$qemu_status)" >&2
  tail -40 "$build_root/timeout.log" 2>/dev/null || true
  exit 1
fi

assert_log "$build_root/serial.log" "driver_guest_test"

# boot/boot.S writes 'B' at the 32-bit entry and 'L' in long mode; require
# both on the debug port like the boot matrix does.
[ -f "$build_root/debug.log" ] || {
  echo "driver_guest_test: FAIL - debug log not produced: $build_root/debug.log" >&2
  exit 1
}
for marker in B L; do
  grep -q "$marker" "$build_root/debug.log" || {
    echo "driver_guest_test: FAIL - debug port marker '$marker' missing from $build_root/debug.log" >&2
    exit 1
  }
done

echo "driver_guest_test: PASS - guest driver isolation evidence present (QEMU stopped by timeout as expected)"
