#!/usr/bin/env bash
#
# ZEROOS scheduler soak test (VALIDATION.md P1: 600-second/four-vCPU soak
# with fairness/latency, hot-offline and wakeup-race evidence).
#
# Unlike boot_test.sh - which proves the guest REACHES every milestone - this
# gate proves the guest STAYS HEALTHY after reaching them: it waits for the
# full boot milestone set on a four-vCPU run, then observes the live serial
# stream for a soak window and asserts that the kernel is still scheduling
# (periodic "timer tick 100" heartbeats inside the final minute), that the
# log never grew a failure marker, and that the scheduler evidence lines
# (fairness/latency, hot-offline, wakeup races) are present.
#
# Usage:
#   tools/soak_test.sh [--build-dir DIR] [--duration S] [--smp N]
#                      [--boot-wait S] [--serial-log FILE]
#                      [--kernel ELF --scheduler-only]
#
# Defaults: 600 second soak window, 4 vCPUs, 180s boot deadline. The optional
# direct-kernel mode is for scheduler isolation when the GRUB/ISO boot path is
# unavailable; it checks scheduler evidence/liveness only, not the full boot
# milestone set (which includes display and network integration).
# --serial-log asserts an existing log (milestones + evidence only; the
# liveness window needs a live run).
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
milestones="$repo_root/tools/boot_milestones.txt"

build_dir=build
duration_s=600
smp=4
boot_wait_s=180
serial_log=""
kernel_image=""
scheduler_only=0

while [ $# -gt 0 ]; do
  case "$1" in
    --build-dir)  build_dir="$2"; shift 2 ;;
    --duration)   duration_s="$2"; shift 2 ;;
    --smp)        smp="$2"; shift 2 ;;
    --boot-wait)  boot_wait_s="$2"; shift 2 ;;
    --serial-log) serial_log="$2"; shift 2 ;;
    --kernel)     kernel_image="$2"; shift 2 ;;
    --scheduler-only) scheduler_only=1; shift ;;
    -h|--help)    sed -n '2,24p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "soak_test: unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

[ -f "$milestones" ] || { echo "soak_test: milestone list missing: $milestones" >&2; exit 1; }

# check_milestones <log>
#   Prints one line per missing milestone / present failure marker and
#   returns non-zero if anything is wrong. Silent on success.
check_milestones() {
  local log="$1"
  local bad=0 line
  [ -f "$log" ] || { echo "soak_test: serial log not produced: $log" >&2; return 1; }
  while IFS= read -r line; do
    case "$line" in ''|'#'*) continue ;; esac
    if [ "${line#never:}" != "$line" ]; then
      if grep -q "${line#never:}" "$log"; then
        echo "    failure marker present: ${line#never:}" >&2
        bad=1
      fi
      continue
    fi
    if [ "${line#re:}" != "$line" ]; then
      grep -Eq "${line#re:}" "$log" || { echo "    missing: re: ${line#re:}" >&2; bad=1; }
    else
      grep -q "$line" "$log" || { echo "    missing: $line" >&2; bad=1; }
    fi
  done < "$milestones"
  return $bad
}

# Scheduler soak evidence: fairness/latency, hot-offline and wakeup races
# (VALIDATION.md: "fairness/latency, hot-offline and wakeup-race evidence").
check_evidence() {
  local log="$1"
  local bad=0 marker
  local -a required=(
    "ZEROOS: SMP CPU topology: discovered=4 online=4."
    "ZEROOS: scheduler fairness and latency stress passed."
    "ZEROOS: scheduler certification passed."
    "ZEROOS: per-CPU scheduler ownership verified."
    "ZEROOS: CPU hot-offline queue evacuation and parking passed."
    "ZEROOS: scheduler affinity/offline race self-test passed."
    "ZEROOS: event wake/timeout race stress passed."
    "ZEROOS: pipe close/timeout race stress passed."
    "ZEROOS: blocking event wait/wake path passed."
    "ZEROOS: blocking child wait/wakeup path passed."
  )
  for marker in "${required[@]}"; do
    grep -q "$marker" "$log" || { echo "    evidence missing: $marker" >&2; bad=1; }
  done
  return $bad
}

if [ -n "$serial_log" ]; then
  check_milestones "$serial_log" || { echo "soak_test (offline): FAIL" >&2; exit 1; }
  check_evidence "$serial_log" || { echo "soak_test (offline): FAIL" >&2; exit 1; }
  echo "soak_test (offline): PASS - milestones and soak evidence present"
  exit 0
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  echo "soak_test: qemu-system-x86_64 not found (install qemu-system-x86)" >&2
  exit 1
fi

iso="$build_root/zeroos.iso"
if [ -n "$kernel_image" ]; then
  case "$kernel_image" in
    /*) ;;
    *) kernel_image="$repo_root/$kernel_image" ;;
  esac
  [ -f "$kernel_image" ] || { echo "soak_test: kernel image not found: $kernel_image" >&2; exit 1; }
  [ "$scheduler_only" -eq 1 ] || {
    echo "soak_test: --kernel requires --scheduler-only (direct boot omits display/network milestones)" >&2
    exit 2
  }
else
  [ "$scheduler_only" -eq 0 ] || {
    echo "soak_test: --scheduler-only requires --kernel ELF" >&2
    exit 2
  }
  [ -f "$iso" ] || { echo "soak_test: image not found: $iso (run: make iso)" >&2; exit 1; }
fi

serial="$build_root/serial-soak.log"
qemu_log="$build_root/qemu-soak.log"
debug_log="$build_root/debug-soak.log"
timeout_log="$build_root/timeout-soak.log"
rm -f "$serial" "$qemu_log" "$debug_log" "$timeout_log"

if [ -n "$kernel_image" ]; then
  echo "soak_test: direct-booting $kernel_image with -smp $smp (scheduler-only) ..."
  boot_args=(-kernel "$kernel_image" -m 128M)
else
  echo "soak_test: booting $iso with -smp $smp ..."
  boot_args=(-cdrom "$iso" -netdev user,id=net0 -device rtl8139,netdev=net0)
fi
set +e
qemu-system-x86_64 \
  -smp "$smp" "${boot_args[@]}" \
  -serial "file:$serial" \
  -display none -no-reboot -no-shutdown \
  -debugcon "file:$debug_log" \
  -global isa-debugcon.iobase=0xe9 \
  -d int,guest_errors,cpu_reset \
  -D "$qemu_log" 2>"$timeout_log" &
qemu_pid=$!
set -e

cleanup() {
  if kill -0 "$qemu_pid" 2>/dev/null; then
    kill -TERM "$qemu_pid" 2>/dev/null || true
    for _ in $(seq 1 25); do
      kill -0 "$qemu_pid" 2>/dev/null || break
      sleep 0.2
    done
    kill -KILL "$qemu_pid" 2>/dev/null || true
    wait "$qemu_pid" 2>/dev/null || true
  fi
}
trap cleanup EXIT

fail() {
  echo "soak_test: FAIL - $1" >&2
  [ -f "$serial" ] && { echo "    --- last 30 lines of $serial ---" >&2; tail -30 "$serial" >&2 || true; }
  [ -f "$timeout_log" ] && tail -20 "$timeout_log" >&2 || true
  exit 1
}

# Phase 1: wait for the full boot milestone set (bounded).
echo "soak_test: waiting up to ${boot_wait_s}s for boot milestones ..."
boot_deadline=$((SECONDS + boot_wait_s))
booted=0
while [ "$SECONDS" -lt "$boot_deadline" ]; do
  if ! kill -0 "$qemu_pid" 2>/dev/null; then
    wait "$qemu_pid" 2>/dev/null || true
    fail "QEMU exited during boot"
  fi
  if [ -f "$serial" ]; then
    if [ "$scheduler_only" -eq 1 ]; then
      if check_evidence "$serial" 2>/dev/null; then
        booted=1
        break
      fi
    elif check_milestones "$serial" 2>/dev/null; then
      booted=1
      break
    fi
  fi
  sleep 2
done
[ "$booted" -eq 1 ] || fail "required boot/evidence markers not reached within ${boot_wait_s}s"
if [ "$scheduler_only" -eq 1 ]; then
  echo "soak_test: scheduler evidence present; SMP topology:"
else
  echo "soak_test: all boot milestones present; SMP evidence:"
fi
grep -F "SMP CPU topology" "$serial" | head -1 | sed 's/^/    /'

# Phase 2: soak window. The final 60 seconds are sampled separately so the
# liveness assertion can only be satisfied by heartbeats INSIDE that window.
liveness_window=60
[ "$duration_s" -gt "$liveness_window" ] || liveness_window=$((duration_s / 2))
pre_window=$((duration_s - liveness_window))
echo "soak_test: soaking ${duration_s}s at ${smp} vCPUs (liveness window: last ${liveness_window}s) ..."
sleep "$pre_window"
mid_offset=$(stat -c%s "$serial" 2>/dev/null || echo 0)
sleep "$liveness_window"

# Phase 3: assertions on a still-live guest.
kill -0 "$qemu_pid" 2>/dev/null || fail "QEMU exited during the soak window"
final_size=$(stat -c%s "$serial" 2>/dev/null || echo 0)
[ "$final_size" -gt "$mid_offset" ] || fail "serial log did not grow during the final ${liveness_window}s (guest stopped producing output)"
tail -c +"$((mid_offset + 1))" "$serial" | grep -q "ZEROOS: timer tick 100." \
  || fail "no 'timer tick 100' heartbeat inside the final ${liveness_window}s (scheduler stopped servicing the timer)"
ticks_in_window=$(tail -c +"$((mid_offset + 1))" "$serial" | grep -c "timer tick 100." || true)
echo "soak_test: liveness ok - $ticks_in_window timer heartbeats in the final ${liveness_window}s"

if [ "$scheduler_only" -eq 1 ]; then
  ! grep -q "ZEROOS PANIC:" "$serial" || fail "kernel panic marker present during scheduler-only soak"
else
  check_milestones "$serial" || fail "milestone/failure-marker check after soak"
fi
check_evidence "$serial" || fail "scheduler soak evidence check"

[ -f "$debug_log" ] || fail "debug log not produced: $debug_log"
for marker in B L; do
  grep -q "$marker" "$debug_log" || fail "debug port marker '$marker' missing (32-bit entry / long mode)"
done

cleanup
trap - EXIT
if [ "$scheduler_only" -eq 1 ]; then
  echo "soak_test: PASS - ${duration_s}s scheduler-only soak at ${smp} vCPUs, evidence + final-window liveness green"
else
  echo "soak_test: PASS - ${duration_s}s soak at ${smp} vCPUs, milestones + evidence + final-window liveness all green"
fi
echo "soak_test: retained evidence: $serial"
