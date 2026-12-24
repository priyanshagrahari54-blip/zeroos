#!/usr/bin/env bash
#
# ZEROOS guest G560 measurement-probe gate.
#
# Boots the certification image built with ZEROOS_TEST_G560_MEASURE_PROBE.
# The probe waits for the kernel-side session-launch marker, prints the
# boot stamp and raw managed-page counts, samples zone-0 idle temperature
# once per second for 60 s (counting every unreadable tick as a gap),
# prints a settled-desktop page reading, then powers the guest off.
#
# This gate proves the probe EXECUTES and its serial arithmetic is
# coherent (used + free == total on both memory lines). It does not prove
# data quality: QEMU has no thermal sensor feed (and none in production
# yet), so the thermal line legitimately reports gaps here. The host
# collector (tools/g560_collect.py) refuses gap-ful data.
#
# Like the thermal gate, this boots WITHOUT the no-shutdown flag because
# the guest must power itself off; QEMU exit status 0 is the pass
# condition and a timeout is a hard failure.
#
# Usage:
#   tools/g560_guest_test.sh [--build-dir DIR] [--timeout S] [--smp N]
#   tools/g560_guest_test.sh --serial-log FILE   # assert a captured log only
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir=build-g560measure
timeout_s=180
smp=2
serial_log=""

while [ $# -gt 0 ]; do
  case "$1" in
    --build-dir)  build_dir="$2"; shift 2 ;;
    --timeout)    timeout_s="$2"; shift 2 ;;
    --smp)        smp="$2"; shift 2 ;;
    --serial-log) serial_log="$2"; shift 2 ;;
    -h|--help)    sed -n '2,25p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "g560_guest_test: unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

# dump_probe_lines <log>
#   Emit every g560measure0 serial line as a CI annotation (capped).
dump_probe_lines() {
  local log="$1"
  local lines
  lines=$(grep "ZEROOS: g560measure0:" "$log" 2>/dev/null | tr '\r\n' ' ' | cut -c1-3500)
  echo "::error title=g560measure0 serial lines::${lines:-none}" >&2
}

# line_no <log> <fixed-string>
line_no() {
  grep -nF "$2" "$1" | head -1 | cut -d: -f1
}

# field <log> <line-prefix> <key>
#   Print the integer value of key=... on the first line matching the
#   prefix, or nothing when absent.
field() {
  local log="$1" prefix="$2" key="$3"
  grep -F "$prefix" "$log" 2>/dev/null | head -1 \
    | sed -nE "s/.*${key}=(-?[0-9]+).*/\\1/p"
}

# assert_log <log> <label>
#   Verifies the ordered guest measurement-probe evidence in a serial log.
assert_log() {
  local log="$1" label="$2"

  [ -f "$log" ] || { echo "$label: serial log not produced: $log" >&2; return 1; }

  if grep -q "ZEROOS PANIC:" "$log"; then
    echo "$label: FAIL - panic marker present" >&2
    grep "ZEROOS PANIC:" "$log" >&2 || true
    return 1
  fi
  if grep -Eq "ZEROOS: g560measure0: probe failed" "$log"; then
    echo "$label: FAIL - a probe step reported failure" >&2
    dump_probe_lines "$log"
    return 1
  fi
  if grep -Fq "ZEROOS: g560measure0: session wait timeout" "$log"; then
    echo "$label: FAIL - session never launched (wait timeout)" >&2
    dump_probe_lines "$log"
    return 1
  fi

  # Numeric marker shapes (values vary per run; structure must not).
  local -a patterns=(
    "ZEROOS: g560measure0: session interactive boot_ms=[0-9]+ idle_used_pages=[0-9]+ total_pages=[0-9]+ free_pages=[0-9]+\\."
    "ZEROOS: g560measure0: thermal idle samples=[0-9]+ gaps=[0-9]+ mean_mc=-?[0-9]+ peak_mc=-?[0-9]+ min_mc=-?[0-9]+ state=[0-9]+\\."
    "ZEROOS: g560measure0: session desktop used_pages=[0-9]+ total_pages=[0-9]+ free_pages=[0-9]+\\."
  )
  local pattern
  for pattern in "${patterns[@]}"; do
    if ! grep -Eq "$pattern" "$log"; then
      echo "$label: FAIL - marker shape absent: $pattern" >&2
      dump_probe_lines "$log"
      return 1
    fi
  done

  # Ordering: begin -> interactive -> thermal -> desktop -> complete.
  local begin interactive thermal desktop complete
  begin=$(line_no "$log" "ZEROOS: g560measure0: measure probe begin.")
  interactive=$(line_no "$log" "ZEROOS: g560measure0: session interactive")
  thermal=$(line_no "$log" "ZEROOS: g560measure0: thermal idle")
  desktop=$(line_no "$log" "ZEROOS: g560measure0: session desktop")
  complete=$(line_no "$log" "ZEROOS: g560measure0: measure probe complete.")
  if [ -z "$begin" ] || [ -z "$interactive" ] || [ -z "$thermal" ] || [ -z "$desktop" ] || [ -z "$complete" ] ||
     [ "$begin" -ge "$interactive" ] || [ "$interactive" -ge "$thermal" ] ||
     [ "$thermal" -ge "$desktop" ] || [ "$desktop" -ge "$complete" ]; then
    echo "$label: FAIL - measurement evidence out of order (begin=$begin interactive=$interactive thermal=$thermal desktop=$desktop complete=$complete)" >&2
    dump_probe_lines "$log"
    return 1
  fi

  # Arithmetic coherence of the printed 64-bit counts.
  local i_used i_total i_free d_used d_total d_free
  i_used=$(field "$log" "g560measure0: session interactive" idle_used_pages)
  i_total=$(field "$log" "g560measure0: session interactive" total_pages)
  i_free=$(field "$log" "g560measure0: session interactive" free_pages)
  d_used=$(field "$log" "g560measure0: session desktop" used_pages)
  d_total=$(field "$log" "g560measure0: session desktop" total_pages)
  d_free=$(field "$log" "g560measure0: session desktop" free_pages)
  if [ -z "$i_used" ] || [ -z "$i_total" ] || [ -z "$i_free" ] ||
     [ -z "$d_used" ] || [ -z "$d_total" ] || [ -z "$d_free" ] ||
     [ "$d_total" -ne "$i_total" ] ||
     [ $((i_used + i_free)) -ne "$i_total" ] ||
     [ $((d_used + d_free)) -ne "$d_total" ]; then
    echo "$label: FAIL - page counts incoherent (idle used=$i_used free=$i_free total=$i_total; desktop used=$d_used free=$d_free total=$d_total)" >&2
    dump_probe_lines "$log"
    return 1
  fi

  echo "$label: PASS - ordered guest measurement evidence present (interactive=line $interactive thermal=line $thermal)"
}

if [ -n "$serial_log" ]; then
  assert_log "$serial_log" "g560_guest_test (offline log check)"
  exit 0
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  echo "g560_guest_test: qemu-system-x86_64 not found; cannot execute the guest measurement gate." >&2
  exit 1
fi

iso="$build_root/zeroos.iso"
[ -f "$iso" ] || { echo "g560_guest_test: image not found: $iso (run: make iso-g560-measure)" >&2; exit 1; }

rm -f "$build_root/serial.log" "$build_root/debug.log" "$build_root/qemu.log"

# No no-shutdown flag: the probe's S5 request ends QEMU. A timeout
# (124/137) means the probe never completed and is a hard failure.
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
  echo "g560_guest_test: FAIL - QEMU had to be killed (status=$qemu_status); the guest never completed the measurement run." >&2
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi
if [ "$qemu_status" -ne 0 ]; then
  echo "g560_guest_test: FAIL - QEMU exited with status $qemu_status (expected 0 from a guest-requested S5 power-off)" >&2
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi

assert_log "$build_root/serial.log" "g560_guest_test"

[ -f "$build_root/debug.log" ] || {
  echo "g560_guest_test: FAIL - debug log not produced: $build_root/debug.log" >&2
  exit 1
}
for marker in B L; do
  grep -q "$marker" "$build_root/debug.log" || {
    echo "g560_guest_test: FAIL - debug port marker '$marker' missing from $build_root/debug.log" >&2
    exit 1
  }
done

echo "g560_guest_test: PASS - guest measurement evidence present (QEMU exited on the guest-requested shutdown)"
