#!/usr/bin/env bash
#
# ZEROOS standalone recovery boot gate (Stage 6, "recovery boots independently
# of the normal desktop").
#
# Boots the normal production kernel from an image baked with
# grub/grub-recovery.cfg, so GRUB selects the `ZEROOS recovery` entry and
# passes `zeroos.recovery=1 zeroos.recovery.poweroff=1` on the Multiboot2
# command line. The kernel skips the entire desktop bring-up (no scheduler
# probe chain, no storage manager, no network, no desktop session) and one
# kernel task probes the storage controllers, maps GPT, checks the ZJFS
# partitions and powers the guest off.
#
# This gate is the sibling of the ACPI S5 gate: QEMU runs WITHOUT
# -no-shutdown, so the guest's SLP_EN write is what terminates the emulator.
# A timeout (124/137) means the recovery run never reached the power-off and
# is a hard failure. The serial log must show the recovery milestones in
# order and must NOT contain any desktop bring-up milestone.
#
# Usage:
#   tools/recovery_boot_test.sh [--build-dir DIR] [--timeout S] [--smp N]
#   tools/recovery_boot_test.sh --serial-log FILE   # assert a captured log only
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir=build-recovery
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
    *) echo "recovery_boot_test: unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

# assert_log <log> <label>
#   Verifies the ordered standalone recovery evidence in a serial log.
assert_log() {
  local log="$1" label="$2"
  local missing=0 line
  local -a required=(
    "ZEROOS: boot mode: standalone recovery (desktop skipped)."
    "ZEROOS: recovery boot requested by the bootloader command line"
    "ZEROOS: recovery boot started (standalone; desktop not started)."
    "ZEROOS: recovery boot complete."
  )
  # Milestones that belong to the normal desktop bring-up. A standalone
  # recovery boot must never reach any of them.
  local -a forbidden=(
    "ZEROOS: scheduler certification passed."
    "ZEROOS: storage Stage 3 certification complete."
    "ZEROOS: interactive desktop session ready."
    "ZEROOS: session shell process reaped cleanly."
    "ZEROOS: storage discovery: sata_disks="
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
    echo "$label: FAIL - $missing required recovery marker(s) absent" >&2
    tail -25 "$log" >&2 || true
    return 1
  fi
  for line in "${forbidden[@]}"; do
    if grep -Fq "$line" "$log"; then
      echo "$label: FAIL - recovery boot started the normal desktop bring-up ($line)" >&2
      return 1
    fi
  done

  # Ordering: the mode decision precedes the request record, which precedes
  # the recovery task, which precedes completion and the power-off plan.
  local requested started complete triggered quiesced issued
  requested=$(grep -nF "ZEROOS: recovery boot requested by the bootloader command line" "$log" | head -1 | cut -d: -f1)
  started=$(grep -nF "ZEROOS: recovery boot started (standalone; desktop not started)." "$log" | head -1 | cut -d: -f1)
  complete=$(grep -nF "ZEROOS: recovery boot complete." "$log" | head -1 | cut -d: -f1)
  triggered=$(grep -nF "ZEROOS: ACPI S5 shutdown requested (" "$log" | head -1 | cut -d: -f1)
  quiesced=$(grep -nF "ZEROOS: power: storage quiesced; issuing S5 write plan" "$log" | head -1 | cut -d: -f1)
  issued=$(grep -nF "ZEROOS: ACPI S5 power-off plan issued." "$log" | head -1 | cut -d: -f1)
  if [ -z "$requested" ] || [ -z "$started" ] || [ -z "$complete" ] ||
     [ -z "$triggered" ] || [ -z "$quiesced" ] || [ -z "$issued" ] ||
     [ "$requested" -ge "$started" ] || [ "$started" -ge "$complete" ] ||
     [ "$complete" -ge "$triggered" ] || [ "$triggered" -ge "$quiesced" ] ||
     [ "$quiesced" -ge "$issued" ]; then
    echo "$label: FAIL - recovery evidence out of order (requested=$requested started=$started complete=$complete triggered=$triggered quiesced=$quiesced issued=$issued)" >&2
    return 1
  fi
  local last_line
  last_line=$(tr -d '\r' < "$log" | grep -v '^[[:space:]]*$' | tail -1)
  if ! printf '%s\n' "$last_line" | grep -Fq "ZEROOS: ACPI S5 power-off plan issued."; then
    echo "$label: FAIL - log does not end immediately after the S5 plan (last line: $last_line)" >&2
    return 1
  fi

  echo "$label: PASS - ordered standalone recovery evidence present (started=line $started)"
}

if [ -n "$serial_log" ]; then
  assert_log "$serial_log" "recovery_boot_test (offline log check)"
  exit 0
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  echo "recovery_boot_test: qemu-system-x86_64 not found; cannot execute the recovery gate." >&2
  exit 1
fi

iso="$build_root/zeroos.iso"
[ -f "$iso" ] || { echo "recovery_boot_test: image not found: $iso (run: make iso-recovery)" >&2; exit 1; }

# The gate is meaningless if the image was built with the desktop grub.cfg:
# GRUB would select the desktop entry and the guest would never enter the
# recovery branch. `make iso-recovery` stages the GRUB config under
# $build_root/iso/boot/grub/grub.cfg before packing the image, so verify that
# staged config asks GRUB for the recovery entry and the recovery token.
staged_cfg="$build_root/iso/boot/grub/grub.cfg"
if [ ! -f "$staged_cfg" ]; then
  echo "recovery_boot_test: FAIL - staged GRUB config missing: $staged_cfg (run: make iso-recovery)" >&2
  exit 1
fi
if ! grep -Fq 'zeroos.recovery=1' "$staged_cfg" ||
   ! grep -Fq 'menuentry "ZEROOS recovery"' "$staged_cfg" ||
   ! grep -Fq 'set default=1' "$staged_cfg"; then
  echo "recovery_boot_test: FAIL - staged GRUB config does not default to the ZEROOS recovery entry (built with the desktop grub.cfg?)" >&2
  exit 1
fi

rm -f "$build_root/serial.log" "$build_root/debug.log" "$build_root/qemu.log"

# No -no-shutdown: the guest's SLP_EN write is what terminates QEMU. A timeout
# (124) means the recovery run never powered off and is a hard failure.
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
  echo "recovery_boot_test: FAIL - QEMU had to be killed (status=$qemu_status); the guest never completed the recovery power-off." >&2
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi
if [ "$qemu_status" -ne 0 ]; then
  echo "recovery_boot_test: FAIL - QEMU exited with status $qemu_status (expected 0 from a guest-initiated recovery power-off)." >&2
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  tail -40 "$build_root/qemu.log" 2>/dev/null || true
  exit 1
fi

assert_log "$build_root/serial.log" "recovery_boot_test"

echo "recovery_boot_test: PASS - QEMU exited on its own after the standalone recovery boot"
