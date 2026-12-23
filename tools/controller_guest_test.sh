#!/usr/bin/env bash
#
# ZEROOS guest controller capability gate (Stage 8, controller scope
# re-authorized 2026-12-17 as a tested-only claim gate).
#
# Boots the certification image built with ZEROOS_TEST_CONTROLLER_PROBE.
# The probe exercises the kernel controller driver core in the guest and
# proves the claim discipline: the explicit capability report shows zero
# claimed controllers, a synthetic registration marked untested (but
# connected) is refused by the claimed lookup, its input reports are
# refused at the report gate, and the deadzone policy validates. No
# device is bound and no bus is touched: the gate machine binds no
# gamepad driver and exposes no controller to test one against, so the
# honest claim is empty by construction until a controller is tested.
#
# The guest stays running (interactive session), so QEMU is stopped by
# the timeout with the no-shutdown flag, exactly like the boot matrix:
# status 124/137 plus GNU timeout's own TERM marker is the expected
# stop, and any other exit (or a missing marker) fails the gate.
#
# Usage:
#   tools/controller_guest_test.sh [--build-dir DIR] [--timeout S] [--smp N]
#   tools/controller_guest_test.sh --serial-log FILE   # assert a captured log only
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir=build-controllerprobe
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
    *) echo "controller_guest_test: unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

# dump_ctrl0_lines <log>
#   Emit every ctrl0 serial line as a CI annotation (capped). The raw
#   log tail is useless for diagnosis because the periodic timer-tick
#   line floods it; the ctrl0 lines show exactly how far the probe got.
dump_ctrl0_lines() {
  local log="$1"
  local lines
  lines=$(grep "ZEROOS: ctrl0:" "$log" 2>/dev/null | tr '\r\n' ' ' | cut -c1-3500)
  echo "::error title=ctrl0 serial lines::${lines:-none}" >&2
}

# assert_log <log> <label>
#   Verifies the ordered guest controller capability evidence in a serial log.
assert_log() {
  local log="$1" label="$2"
  local missing=0 line
  local -a required=(
    "ZEROOS: ctrl0: capability controllers_registered=0 controllers_claimed=0."
    "ZEROOS: ctrl0: untested controller refused vendor=0x45e device=0x28e claimed=0."
    "ZEROOS: ctrl0: input report policy verified accepted=0 refused=2 deadzone_axis=0."
    "ZEROOS: ctrl0: controller capability probe complete claimed=0 refused_untested=1."
  )

  [ -f "$log" ] || { echo "$label: serial log not produced: $log" >&2; return 1; }

  if grep -q "ZEROOS PANIC:" "$log"; then
    echo "$label: FAIL - panic marker present" >&2
    grep "ZEROOS PANIC:" "$log" >&2 || true
    return 1
  fi
  # The claim boundary must hold in the log itself: no nonzero claimed
  # count anywhere (checked first so a claimed controller is named, not
  # merely reported as a missing zero-claim marker).
  if grep -Eq "ZEROOS: ctrl0: (capability|controller capability probe complete) .*claimed=[1-9]" "$log"; then
    echo "$label: FAIL - a ctrl0 line claims a nonzero controller count" >&2
    dump_ctrl0_lines "$log"
    return 1
  fi
  for line in "${required[@]}"; do
    if ! grep -Fq "$line" "$log"; then
      echo "    missing: $line" >&2
      echo "::error title=controller_guest_test missing marker::$line" >&2
      missing=$((missing + 1))
    fi
  done
  if [ "$missing" -gt 0 ]; then
    echo "$label: FAIL - $missing required guest-controller marker(s) absent" >&2
    dump_ctrl0_lines "$log"
    tail -25 "$log" >&2 || true
    return 1
  fi

  if grep -Eq "ZEROOS: ctrl0: probe failed" "$log"; then
    echo "$label: FAIL - a probe step reported failure" >&2
    dump_ctrl0_lines "$log"
    return 1
  fi

  # Ordering: capability -> refused -> policy -> complete.
  local capability refused policy complete
  capability=$(grep -nF "ZEROOS: ctrl0: capability controllers_registered=0" "$log" | head -1 | cut -d: -f1)
  refused=$(grep -nF "ZEROOS: ctrl0: untested controller refused" "$log" | head -1 | cut -d: -f1)
  policy=$(grep -nF "ZEROOS: ctrl0: input report policy verified" "$log" | head -1 | cut -d: -f1)
  complete=$(grep -nF "ZEROOS: ctrl0: controller capability probe complete" "$log" | head -1 | cut -d: -f1)
  if [ -z "$capability" ] || [ -z "$refused" ] || [ -z "$policy" ] || [ -z "$complete" ] ||
     [ "$capability" -ge "$refused" ] || [ "$refused" -ge "$policy" ] ||
     [ "$policy" -ge "$complete" ]; then
    echo "$label: FAIL - guest-controller evidence out of order (capability=$capability refused=$refused policy=$policy complete=$complete)" >&2
    dump_ctrl0_lines "$log"
    return 1
  fi

  echo "$label: PASS - ordered guest-controller evidence present (refused=line $refused complete=line $complete)"
}

if [ -n "$serial_log" ]; then
  assert_log "$serial_log" "controller_guest_test (offline log check)"
  exit 0
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  echo "controller_guest_test: qemu-system-x86_64 not found; cannot execute the guest controller gate." >&2
  exit 1
fi

iso="$build_root/zeroos.iso"
[ -f "$iso" ] || { echo "controller_guest_test: image not found: $iso (run: make iso-controller-probe)" >&2; exit 1; }

rm -f "$build_root/serial.log" "$build_root/debug.log" "$build_root/qemu.log" "$build_root/timeout.log"

# With the no-shutdown flag a healthy guest remains alive until the
# timeout, which is the stop condition (the same contract as
# tools/boot_test.sh). The verbose timeout log proves the deadline,
# not an external kill, ended the run.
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
  echo "controller_guest_test: FAIL - QEMU exited unexpectedly (status=$qemu_status; expected timeout 124 or forced-kill status 137)" >&2
  tail -40 "$build_root/timeout.log" 2>/dev/null || true
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi
if ! grep -Fq "timeout: sending signal TERM to command" "$build_root/timeout.log"; then
  echo "controller_guest_test: FAIL - QEMU returned a timeout-like status without the timeout supervisor sending TERM at the requested deadline (status=$qemu_status)" >&2
  tail -40 "$build_root/timeout.log" 2>/dev/null || true
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi

assert_log "$build_root/serial.log" "controller_guest_test"

# boot/boot.S writes 'B' at the 32-bit entry and 'L' in long mode; require
# both on the debug port like the boot matrix does.
[ -f "$build_root/debug.log" ] || {
  echo "controller_guest_test: FAIL - debug log not produced: $build_root/debug.log" >&2
  exit 1
}
for marker in B L; do
  grep -q "$marker" "$build_root/debug.log" || {
    echo "controller_guest_test: FAIL - debug port marker '$marker' missing from $build_root/debug.log" >&2
    exit 1
  }
done

echo "controller_guest_test: PASS - guest controller capability evidence present (QEMU stopped by timeout as expected)"
