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

# Guest driver isolation probe (Stage 4): the ZEROOS_TEST_DRIVER_ISOLATION
# supervisor in driver_probe.c owns a driver_core instance; injected
# worker failure is heartbeat-stall detected, isolated to FAILED with
# resource cleanup, and restarted, while a witness task keeps beating.
# The guest run itself is proven by tools/driver_guest_test.sh (CI step
# Guest driver isolation certification).
require_marker "stage4-hardware-cert" \
  "$repo_root/kernel/driver_probe.c" "$repo_root/kernel/driver_probe_core.c" \
  "$repo_root/kernel/driver_core.c" -- \
  "ZEROOS: driver0: serving heartbeat=" \
  "ZEROOS: driver0: isolated resources_released=" \
  "ZEROOS: driver0: driver isolation probe complete" \
  "driver_probe_heartbeat_stalled" \
  "driver_probe_verdict" \
  "driver_cleanup"

# Guest thermal fault probe (Stage 4): the ZEROOS_TEST_THERMAL_PROBE task
# injects WARNING (system keeps running) and CRITICAL (controlled S5)
# faults through the production thermal_report() path in thermal.c,
# applying the pure policy in thermal_core.c. The guest run itself is
# proven by tools/thermal_guest_test.sh (CI step Guest thermal fault
# certification).
require_marker "stage4-hardware-cert" \
  "$repo_root/kernel/thermal_probe.c" "$repo_root/kernel/thermal.c" \
  "$repo_root/kernel/thermal_core.c" -- \
  "ZEROOS: thermal0: fault injection probe started." \
  "ZEROOS: thermal0: warning handled state=%d" \
  "ZEROOS: thermal0: critical; initiating controlled shutdown." \
  "thermal_zone_update" \
  "thermal_report"

# Guest Wi-Fi capability probe (Stage 4): the ZEROOS_TEST_WIFI_PROBE task
# in wifi_probe.c exercises the kernel Wi-Fi driver core claim gate: an
# adapter is claimed only when registered AND tested, the capability
# report is explicit, and zero adapters are claimed (no WLAN device
# model exists in QEMU 8.2-10.0 to test one against). The guest run
# itself is proven by tools/wifi_guest_test.sh (CI step Guest Wi-Fi
# capability certification).
require_marker "stage4-hardware-cert" \
  "$repo_root/kernel/wifi_probe.c" "$repo_root/kernel/wifi_core.c" -- \
  "ZEROOS: wifi0: capability adapters_registered=" \
  "ZEROOS: wifi0: untested adapter refused vendor=" \
  "ZEROOS: wifi0: wifi capability probe complete" \
  "wifi_adapter_claimed" \
  "wifi_capability_report" \
  "wifi_assoc_next"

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
  audio_probe_rate_passes audio_probe_bd_ctl \
  driver_probe_heartbeat_stalled driver_probe_advance \
  driver_probe_witness_ok driver_probe_verdict \
  driver_transition driver_cleanup \
  thermal_zone_init thermal_zone_update thermal_report \
  thermal_zone0_state thermal_zone0_temp_mc \
  wifi_register_adapter wifi_claimed_count wifi_adapter_claimed \
  wifi_capability_report wifi_assoc_next wifi_reconnect_backoff_ms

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
  power-core-test net-socket-bridge-test net-probe-test audio-probe-test \
  driver-probe-test thermal-core-test wifi-core-test

echo "stage4-hardware-cert: PASS"
