#!/usr/bin/env bash
#
# ZEROOS guest network gate (Stage 4, "Ethernet/IP/TCP/DNS/DHCP paths are
# guest-tested").
#
# Boots the certification image built with ZEROOS_TEST_NET_PROBE on QEMU's
# user network (`-netdev user` + rtl8139, the same NIC the boot matrix
# uses). After the DHCP lease and gateway ARP complete, the driver task
# runs a bounded probe: a DNS A query to the user-network resolver at
# 10.0.2.3:53 and a TCP SYN to a closed port on the host alias 10.0.2.2.
# The serial log must show, in order, the lease, the first-hop ARP, the
# DNS reply validation, the TCP handshake answer (SYN-ACK from a listener
# or RST-ACK from the closed port) and the probe completion line.
#
# The guest stays running (interactive session), so QEMU is stopped by the
# timeout with -no-shutdown, exactly like the boot matrix: status 124/137
# plus GNU timeout's own TERM marker is the expected stop, and any other
# exit (or a missing marker) fails the gate.
#
# Usage:
#   tools/net_guest_test.sh [--build-dir DIR] [--timeout S] [--smp N]
#   tools/net_guest_test.sh --serial-log FILE   # assert a captured log only
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir=build-netprobe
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
    *) echo "net_guest_test: unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

# dump_net0_lines <log>
#   Emit every net0 serial line as a CI annotation (capped). The raw log
#   tail is useless for diagnosis because the periodic timer-tick line
#   floods it; the net0 lines show exactly how far bring-up/probe got.
dump_net0_lines() {
  local log="$1"
  local lines
  lines=$(grep "ZEROOS: net0:" "$log" 2>/dev/null | tr '\r\n' ' ' | cut -c1-4500)
  echo "::error title=net0 serial lines::${lines:-none}" >&2
}

# assert_log <log> <label>
#   Verifies the ordered guest-network probe evidence in a serial log.
assert_log() {
  local log="$1" label="$2"
  local missing=0 line
  local -a required=(
    "ZEROOS: net0: dhcp bound address="
    "ZEROOS: net0: first hop 10.0.2.2 resolved to"
    "ZEROOS: net0: dns probe passed"
    "ZEROOS: net0: tcp probe passed"
    "ZEROOS: net0: guest network probe complete dns=1 tcp=1."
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
      echo "::error title=net_guest_test missing marker::$line" >&2
      missing=$((missing + 1))
    fi
  done
  if [ "$missing" -gt 0 ]; then
    echo "$label: FAIL - $missing required guest-network marker(s) absent" >&2
    dump_net0_lines "$log"
    tail -25 "$log" >&2 || true
    return 1
  fi

  # The TCP answer must be a handshake response: SYN-ACK from a listener
  # or RST-ACK refusing the closed probe port. A bare ACK (or a reply
  # with neither flag) never reaches the passed line by construction.
  if ! grep -Eq "ZEROOS: net0: tcp probe passed peer=10\.0\.2\.2 port=[0-9]+ reply=(syn-ack|rst-ack) flags=0x[0-9a-f]+" "$log"; then
    echo "$label: FAIL - tcp probe passed line carries no SYN-ACK/RST-ACK reply word" >&2
    dump_net0_lines "$log"
    return 1
  fi
  # A failed probe step must never coexist with the completion line.
  if grep -Eq "ZEROOS: net0: (dns|tcp) probe failed" "$log"; then
    echo "$label: FAIL - a probe step reported failure" >&2
    dump_net0_lines "$log"
    return 1
  fi

  # Ordering: lease -> ARP -> DNS -> TCP -> completion.
  local bound resolved dns tcp complete
  bound=$(grep -nF "ZEROOS: net0: dhcp bound address=" "$log" | head -1 | cut -d: -f1)
  resolved=$(grep -nF "ZEROOS: net0: first hop 10.0.2.2 resolved to" "$log" | head -1 | cut -d: -f1)
  dns=$(grep -nF "ZEROOS: net0: dns probe passed" "$log" | head -1 | cut -d: -f1)
  tcp=$(grep -nF "ZEROOS: net0: tcp probe passed" "$log" | head -1 | cut -d: -f1)
  complete=$(grep -nF "ZEROOS: net0: guest network probe complete dns=1 tcp=1." "$log" | head -1 | cut -d: -f1)
  if [ -z "$bound" ] || [ -z "$resolved" ] || [ -z "$dns" ] || [ -z "$tcp" ] || [ -z "$complete" ] ||
     [ "$bound" -ge "$resolved" ] || [ "$resolved" -ge "$dns" ] ||
     [ "$dns" -ge "$tcp" ] || [ "$tcp" -ge "$complete" ]; then
    echo "$label: FAIL - guest-network evidence out of order (bound=$bound resolved=$resolved dns=$dns tcp=$tcp complete=$complete)" >&2
    dump_net0_lines "$log"
    return 1
  fi

  echo "$label: PASS - ordered guest-network evidence present (dns=line $dns tcp=line $tcp)"
}

if [ -n "$serial_log" ]; then
  assert_log "$serial_log" "net_guest_test (offline log check)"
  exit 0
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  echo "net_guest_test: qemu-system-x86_64 not found; cannot execute the guest network gate." >&2
  exit 1
fi

iso="$build_root/zeroos.iso"
[ -f "$iso" ] || { echo "net_guest_test: image not found: $iso (run: make iso-net-probe)" >&2; exit 1; }

rm -f "$build_root/serial.log" "$build_root/debug.log" "$build_root/qemu.log" "$build_root/timeout.log"

# With -no-shutdown a healthy guest remains alive until the timeout, which
# is the stop condition (the same contract as tools/boot_test.sh). The
# verbose timeout log proves the deadline, not an external kill, ended
# the run.
set +e
LC_ALL=C timeout --verbose --kill-after=5s "${timeout_s}s" qemu-system-x86_64 \
  -smp "$smp" \
  -cdrom "$iso" \
  -netdev user,id=net0 -device rtl8139,netdev=net0 \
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
  echo "net_guest_test: FAIL - QEMU exited unexpectedly (status=$qemu_status; expected timeout 124 or forced-kill status 137)" >&2
  tail -40 "$build_root/timeout.log" 2>/dev/null || true
  tail -40 "$build_root/serial.log" 2>/dev/null || true
  exit 1
fi
if ! grep -Fq "timeout: sending signal TERM to command" "$build_root/timeout.log"; then
  echo "net_guest_test: FAIL - QEMU returned a timeout-like status without the timeout supervisor sending TERM at the requested deadline (status=$qemu_status)" >&2
  tail -40 "$build_root/timeout.log" 2>/dev/null || true
  exit 1
fi

assert_log "$build_root/serial.log" "net_guest_test"

# boot/boot.S writes 'B' at the 32-bit entry and 'L' in long mode; require
# both on the debug port like the boot matrix does.
[ -f "$build_root/debug.log" ] || {
  echo "net_guest_test: FAIL - debug log not produced: $build_root/debug.log" >&2
  exit 1
}
for marker in B L; do
  grep -q "$marker" "$build_root/debug.log" || {
    echo "net_guest_test: FAIL - debug port marker '$marker' missing from $build_root/debug.log" >&2
    exit 1
  }
done

echo "net_guest_test: PASS - guest DNS and TCP probe evidence present (QEMU stopped by timeout as expected)"
