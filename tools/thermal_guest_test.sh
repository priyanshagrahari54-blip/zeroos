#!/usr/bin/env bash
#
# ZEROOS guest thermal fault-injection gate (Stage 4, "thermal/power
# state transitions are fault-tested").
#
# Boots the certification image built with ZEROOS_TEST_THERMAL_PROBE.
# The probe injects synthetic thermal faults through the production
# thermal_report() path: a WARNING sample (75 C) must be handled with
# the system still running, then a CRITICAL sample (95 C) must drive
# the controlled ACPI S5 shutdown. The serial log must show, in order,
# the injection start, the warning transition, the warning-handled
# witness line, the critical transition, the shutdown initiation, the
# storage quiesce and the S5 plan issue — ending immediately after it.
#
# This gate is the opposite of the timeout gates: it boots WITHOUT
# the no-shutdown flag (like tools/poweroff_test.sh), because the guest must
# power itself off. QEMU exit status 0 is the pass condition; a
# timeout (124/137) means the critical fault never produced a
# shutdown and is a hard failure.
#
# Usage:
#   tools/thermal_guest_test.sh [--build-dir DIR] [--timeout S] [--smp N]
#   tools/thermal_guest_test.sh --serial-log FILE   # assert a captured log only
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir=build-thermalprobe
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
    *) echo "thermal_guest_test: unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

# dump_thermal0_lines <log>
#   Emit every thermal0 serial line as a CI annotation (capped). The raw
#   log tail is useless for diagnosis because the periodic timer-tick
#   line floods it; the thermal0 lines show exactly how far the probe got.
dump_thermal0_lines() {
  local log="$1"
  local lines
  lines=$(grep "ZEROOS: thermal0:" "$log" 2>/dev/null | tr '\r\n' ' ' | cut -c1-3500)
  echo "::error title=thermal0 serial lines::${lines:-none}" >&2
}

# assert_log <log> <label>
#   Verifies the ordered thermal fault-injection evidence in a serial log.
assert_log() {
  local log="$1" label="$2"
  local missing=0 line
  local -a required=(
    "ZEROOS: thermal0: fault injection probe started."
    "ZEROOS: thermal0: state warning temperature_mc=75000."
    "ZEROOS: thermal0: warning handled state=1 ticks="
    "ZEROOS: thermal0: state critical temperature_mc=95000."
    "ZEROOS: thermal0: critical; initiating controlled shutdown."
    "ZEROOS: power: storage quiesced; issuing S5 write plan"
    "ZEROOS: ACPI S5 power-off plan issued."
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
      echo "::error title=thermal_guest_test missing marker::$line" >&2
      missing=$((missing + 1))
    fi
  done
  if [ "$missing" -gt 0 ]; then
    echo "$label: FAIL - $missing required thermal marker(s) absent" >&2
    dump_thermal0_lines "$log"
    tail -25 "$log" >&2 || true
    return 1
  fi

  # The warning-handled line must carry a nonzero tick advance, and no
  # probe failure may coexist with the shutdown evidence.
  if ! grep -Eq "ZEROOS: thermal0: warning handled state=1 ticks=[1-9][0-9]*\\." "$log"; then
    echo "$label: FAIL - warning handled line carries no nonzero tick advance" >&2
    dump_thermal0_lines "$log"
    return 1
  fi
  if grep -Eq "ZEROOS: thermal0: probe failed" "$log"; then
    echo "$label: FAIL - a probe step reported failure" >&2
    dump_thermal0_lines "$log"
    return 1
  fi

  # Ordering: start -> warning -> handled -> critical -> initiating
  # -> quiesced -> issued.
  local started warning handled critical initiating quiesced issued
  started=$(grep -nF "ZEROOS: thermal0: fault injection probe started." "$log" | head -1 | cut -d: -f1)
  warning=$(grep -nF "ZEROOS: thermal0: state warning temperature_mc=75000." "$log" | head -1 | cut -d: -f1)
  handled=$(grep -nF "ZEROOS: thermal0: warning handled state=1" "$log" | head -1 | cut -d: -f1)
  critical=$(grep -nF "ZEROOS: thermal0: state critical temperature_mc=95000." "$log" | head -1 | cut -d: -f1)
  initiating=$(grep -nF "ZEROOS: thermal0: critical; initiating controlled shutdown." "$log" | head -1 | cut -d: -f1)
  quiesced=$(grep -nF "ZEROOS: power: storage quiesced; issuing S5 write plan" "$log" | head -1 | cut -d: -f1)
  issued=$(grep -nF "ZEROOS: ACPI S5 power-off plan issued." "$log" | head -1 | cut -d: -f1)
  if [ -z "$started" ] || [ -z "$warning" ] || [ -z "$handled" ] || [ -z "$critical" ] ||
     [ -z "$initiating" ] || [ -z "$quiesced" ] || [ -z "$issued" ] ||
     [ "$started" -ge "$warning" ] || [ "$warning" -ge "$handled" ] ||
     [ "$handled" -ge "$critical" ] || [ "$critical" -ge "$initiating" ] ||
     [ "$initiating" -ge "$quiesced" ] || [ "$quiesced" -ge "$issued" ]; then
    echo "$label: FAIL - thermal evidence out of order (started=$started warning=$warning handled=$handled critical=$critical initiating=$initiating quiesced=$quiesced issued=$issued)" >&2
    dump_thermal0_lines "$log"
    return 1
  fi

  # The guest powers off inside the S5 plan, so the log must end
  # immediately after the plan-issued line (same contract as the
  # poweroff gate).
  local last_line
  last_line=$(tr -d '\r' < "$log" | grep -v '^[[:space:]]*$' | tail -1)
  if ! printf '%s\n' "$last_line" | grep -Fq "ZEROOS: ACPI S5 power-off plan issued."; then
    echo "$label: FAIL - log does not end immediately after the S5 plan (last line: $last_line)" >&2
    dump_thermal0_lines "$log"
    return 1
  fi

  echo "$label: PASS - ordered thermal fault evidence present (warning=line $warning critical=line $critical)"
}

if [ -n "$serial_log" ]; then
  assert_log "$serial_log" "thermal_guest_test (offline log check)"
  exit 0
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  echo "thermal_guest_test: qemu-system-x86_64 not found; cannot execute the guest thermal gate." >&2
  exit 1
fi

iso="$build_root/zeroos.iso"
[ -f "$iso" ] || { echo "thermal_guest_test: image not found: $iso (run: make iso-thermal-probe)" >&2; exit 1; }

rm -f "$build_root/serial.log" "$build_root/debug.log" "$build_root/qemu.log"

# No no-shutdown flag: the guest's SLP_EN write ends QEMU. A
# timeout (124/137) means the critical fault never produced a shutdown
# and is a hard failure (the opposite contract of the timeout gates).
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
  echo "thermal_guest_test: FAIL - QEMU had to be killed (status=$qemu_status); the guest never completed the controlled shutdown." >&2
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi
if [ "$qemu_status" -ne 0 ]; then
  echo "thermal_guest_test: FAIL - QEMU exited with status $qemu_status (expected 0 from a guest-requested S5 power-off)" >&2
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi

assert_log "$build_root/serial.log" "thermal_guest_test"

[ -f "$build_root/debug.log" ] || {
  echo "thermal_guest_test: FAIL - debug log not produced: $build_root/debug.log" >&2
  exit 1
}
for marker in B L; do
  grep -q "$marker" "$build_root/debug.log" || {
    echo "thermal_guest_test: FAIL - debug port marker '$marker' missing from $build_root/debug.log" >&2
    exit 1
  }
done

echo "thermal_guest_test: PASS - guest thermal fault evidence present (QEMU exited on the guest-requested shutdown)"
