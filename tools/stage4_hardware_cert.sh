#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=cert_lib.sh
source "$repo_root/tools/cert_lib.sh"

# Build tree to certify; the Makefile passes $(BUILD) so BUILD= overrides work.
build_dir="${1:-build}"
kernel_elf="$(cert_resolve_build "$build_dir")/zeroos.elf"

require_marker "stage4-hardware-cert" \
  "$repo_root/kernel/kernel.c" "$repo_root/kernel/input.c" \
  "$repo_root/kernel/interrupts.c" "$repo_root/kernel/smp.c" \
  "$repo_root/kernel/power.c" "$repo_root/kernel/acpi.c" \
  "$repo_root/kernel/net_nic.c" -- \
  "ZEROOS: ACPI routing discovery:" \
  "ZEROOS: ACPI power core self-test passed." \
  "ZEROOS: ACPI power management initialized" \
  "ZEROOS: IRQ controller capability:" \
  "ZEROOS: IRQ ownership layer initialized." \
  "ZEROOS: LAPIC/IOAPIC timer routing activated." \
  "ZEROOS: user fault containment policy armed." \
  "ZEROOS: PS/2 keyboard input stack ready." \
  "ZEROOS: PS/2 mouse pointer ready." \
  "ZEROOS: net0: rtl8139 attached at " \
  "ZEROOS: SMP CPU topology:" \
  "ZEROOS: foundation milestone reached."

# Guest network probe (Stage 4): the ZEROOS_TEST_NET_PROBE driver-task
# state machine in net_nic.c sends a DNS query and a TCP SYN after the
# lease/ARP bring-up and validates both replies with the pure builders
# and classifiers in net_probe_core.c. The guest run itself is proven by
# tools/net_guest_test.sh (CI step Guest network probe certification).
require_marker "stage4-hardware-cert" \
  "$repo_root/kernel/net_nic.c" "$repo_root/kernel/net_probe_core.c" -- \
  "ZEROOS: net0: dns probe passed" \
  "ZEROOS: net0: tcp probe passed" \
  "ZEROOS: net0: guest network probe complete" \
  "net_probe_build_dns_query" \
  "net_probe_build_tcp_syn" \
  "net_probe_classify_dns_reply" \
  "net_probe_classify_tcp_reply"

# Guest audio probe (Stage 4): the ZEROOS_TEST_AUDIO_PROBE task in
# audio_ac97.c programs stereo 48 kHz buffers into the QEMU AC97
# playback DMA engine and grades consumption with the pure core in
# audio_probe_core.c. The guest run itself is proven by
# tools/audio_guest_test.sh (CI step Guest audio probe certification).
require_marker "stage4-hardware-cert" \
  "$repo_root/kernel/audio_ac97.c" "$repo_root/kernel/audio_probe_core.c" -- \
  "ZEROOS: audio0: playback measured samples=" \
  "ZEROOS: audio0: guest audio probe complete rate=" \
  "audio_probe_measured_rate" \
  "audio_probe_error_permille" \
  "audio_probe_rate_passes" \
  "audio_probe_bd_ctl"

require_marker "stage4-hardware-cert" "$repo_root/userspace/desktop" -- \
  "zd_bt_init" "zd_wifi_init"

require_symbols "stage4-hardware-cert" "$kernel_elf" \
  fb_init display_mode_valid fb_present_active \
  power_init power_shutdown zeroos_power_parse_fadt zeroos_power_resolve_s5 \
  zeroos_power_plan_s5 \
  net_probe_build_dns_query net_probe_build_tcp_syn \
  net_probe_classify_dns_reply net_probe_classify_tcp_reply \
  net_probe_tcp_reply_accepted \
  audio_probe_measured_rate audio_probe_error_permille \
  audio_probe_rate_passes audio_probe_bd_ctl

# Runtime evidence (audit D-04): these literals must be compiled into the linked
# image, and tools/boot_test.sh asserts each one against the guest serial log of
# a real QEMU boot (tools/boot_milestones.txt).
require_compiled "stage4-hardware-cert" "$kernel_elf" -- \
  "ZEROOS: ACPI power core self-test passed." \
  "ZEROOS: ACPI power management initialized" \
  "ZEROOS: ACPI routing discovery:" \
  "ZEROOS: LAPIC/IOAPIC timer routing activated." \
  "ZEROOS: PS/2 keyboard input stack ready." \
  "ZEROOS: PS/2 mouse pointer ready."

# Real executable checks over the hardware core suites.
require_binary "stage4-hardware-cert" "$build_dir" \
  display-core-test input-core-test usb-core-test driver-core-test dma-test \
  power-core-test net-socket-bridge-test net-probe-test audio-probe-test

echo "stage4-hardware-cert: PASS"
