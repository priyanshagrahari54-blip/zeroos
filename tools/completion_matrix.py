#!/usr/bin/env python3
"""Generate the authoritative ZEROOS completion matrix from the built tree.

Section 58 of the G560 master prompt asks for one authoritative completion
matrix, and section 57 requires documentation to match implementation. A
hand-written matrix cannot satisfy either: it drifts the moment the code moves,
and nothing stops a row from claiming a state the build does not back.

So this tool derives every row from artifacts instead:

  * the kernel ELF's symbol table  -> what is actually linked into the kernel
  * tools/boot_milestones.txt      -> what the CI boot gate asserts
  * the host test binaries         -> what is covered by executable tests
  * docs/ZEROOS_MASTER/hardware/   -> what has been validated on real hardware

Statuses follow the ladder defined by the master prompt:

  SPEC_ONLY < FOUNDATION < PARTIAL < IMPLEMENTED < INTEGRATED
            < TESTED < QEMU_CERTIFIED < G560_VALIDATED

The tool is fail-closed: --strict exits non-zero if any row's computed state is
below the floor declared for it, so a regression in the build shows up as a
failed gate rather than as a quietly downgraded document.

Static milestone declarations and host test binaries are not execution evidence.
QEMU_CERTIFIED requires a current manifest, revalidated per-run raw logs, and a
verified GitHub artifact attestation. G560_VALIDATED is never inferred by this
tool; a target pass remains unvalidated until a trusted certification process
reviews the physical report and signs off independently.
"""

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

from evidence_common import ROOT, EvidenceError
from g560_benchmark import validate_measurement_file
from qemu_manifest import MANIFEST_NAME, validate_manifest

REPO = str(ROOT)

LADDER = [
    "SPEC_ONLY",
    "FOUNDATION",
    "PARTIAL",
    "IMPLEMENTED",
    "INTEGRATED",
    "TESTED",
    "QEMU_CERTIFIED",
    "G560_VALIDATED",
]

# Each area: what has to be true for each rung of the ladder.
#
#   sources   files whose existence is the difference between SPEC_ONLY and
#             FOUNDATION. A module that is only described in docs is SPEC_ONLY.
#   linked    symbol fragments that must appear in the kernel ELF. A module
#             that exists but is not linked into the kernel is host-side logic,
#             which is FOUNDATION, not an implementation in the running OS.
#   host      host test binary that exercises the module.
#   reach     symbol prefixes that the boot path (kernel/kernel.c) must
#             actually call. Being linked into the image is not the same as
#             being reached: the 23 hardware-* core modules are all linked but
#             none of them is called from kernel.c, so they ship in the image
#             without being part of the running boot sequence.
#   boot      plain keywords that must appear in tools/boot_milestones.txt for
#             the module to count as covered by the QEMU boot gate. Keywords,
#             not regexes: that file's own lines are regex syntax, so matching
#             them with a regex double-escapes and fails silently.
#   docs      documentation that must exist.
AREA = [
    dict(area="Boot",
         sources=["boot/boot.S", "boot/isr.S", "boot/ap_trampoline.S"],
         linked=["kernel_main"],
         boot=["foundation milestone reached"],
         host=[],
         docs=["docs/ZEROOS_MASTER/BUILD.md"]),
    dict(area="Kernel",
         sources=["kernel/kernel.c", "kernel/cpu.c", "kernel/interrupts.c",
                  "kernel/gdt.c", "kernel/driver_core.c",
                  "kernel/driver_probe.c", "kernel/driver_probe_core.c",
                  "tools/driver_guest_test.sh"],
         linked=["kernel_main"],
         boot=["CPU capabilities detected", "bootstrap stack guard verified"],
         host=["driver-core-test", "driver-probe-test"],
         docs=["docs/ZEROOS_MASTER/HARDWARE.md"],
         implementation_note="driver failure isolation is proven in the guest by the ZEROOS_TEST_DRIVER_ISOLATION boot (`make iso-driver-probe`, `tools/driver_guest_test.sh`, CI step Guest driver isolation certification): a simulated serving driver whose worker fails is heartbeat-stall detected, isolated through `driver_core` (FAILED + resource cleanup), and restarted while an unrelated witness task keeps advancing. Bounded to the cooperative failure contract; no force-termination of a wedged kernel task or MMIO/DMA fault containment is claimed"),
    dict(area="Memory",
         sources=["kernel/memory.c", "kernel/vmm.c", "kernel/tlb.c"],
         linked=["pmm_", "vmm_"],
         reach=['pmm_', 'vmm_'],
         boot=["physical page allocator initialized",
               "TLB shootdown boundary self-test passed"],
         host=[],
         docs=[]),
    dict(area="Syscall ABI",
         sources=["kernel/abi_policy.h", "kernel/abi_policy.c",
                  "tests/abi_policy_test.c",
                  "userspace/tests/abi_consistency.py",
                  "tools/test_abi_compatibility.py"],
         linked=["abi_handshake_check", "abi_copy_size",
                 "abi_flags_allowed", "abi_optional_field_present"],
         reach=["abi_policy_self_test"],
         boot=["syscall ABI version, padding and flag policy self-test passed"],
         host=["abi-policy-test"],
         docs=["docs/ZEROOS_MASTER/ABI.md"]),
    dict(area="Reclamation",
         sources=["kernel/deferred_work.h", "kernel/deferred_work.c",
                  "kernel/deferred_reclaim.h", "kernel/deferred_reclaim.c",
                  "tests/deferred_work_test.c"],
         linked=["deferred_reclaim_enqueue", "deferred_reclaim_quiescent",
                 "deferred_reclaim_shutdown"],
         reach=["deferred_reclaim_init", "deferred_reclaim_self_test"],
         boot=["deferred reclamation core self-test passed"],
         host=["deferred-work-test"],
         docs=["docs/ZEROOS_MASTER/RECLAMATION.md"]),
    dict(area="Lock policy",
         sources=["kernel/lock_core.h", "kernel/sync.c", "kernel/ksync.c",
                  "tests/lock_core_test.c", "tools/lock_inventory.py"],
         linked=["spinlock_rank_policy_self_test", "spinlock_set_diagnostics",
                 "spinlock_metrics", "spinlock_bind_tracker"],
         reach=["spinlock_rank_policy_self_test",
                "spinlock_set_diagnostics"],
         boot=["lock rank policy self-test passed",
               "weak-order SMP message-passing test passed"],
         host=["lock-core-test"],
         docs=["docs/ZEROOS_MASTER/LOCKING.md"]),
    dict(area="Scheduler",
         sources=["kernel/scheduler.c", "kernel/scheduler_stress.c"],
         linked=["scheduler_"],
         reach=['scheduler_'],
         boot=["scheduler certification passed",
               "scheduler deterministic trace"],
         host=[],
         docs=[]),
    dict(area="IPC",
         sources=["kernel/ipc.c", "kernel/shmem.c", "kernel/ksync.c"],
         linked=["ipc_"],
         reach=['ipc_'],
         boot=["interrupt-frame ownership invariant verified"],
         host=["ipc-fuzz-test"],
         docs=["docs/ZEROOS_MASTER/STAGE_6_IDENTITY_ACCESS.md"]),
    dict(area="Process",
         sources=["kernel/process.c", "kernel/task.c", "kernel/thread.c",
                  "kernel/wait.c"],
         linked=["process_", "thread_"],
         reach=['process_', 'thread_'],
         boot=["userspace init process published"],
         host=[],
         docs=[]),
    dict(area="ELF",
         sources=["kernel/elf.c", "kernel/exec.c"],
         linked=["elf_"],
         reach=['elf_'],
         boot=["userspace init process published"],
         host=[],
         docs=[]),
    dict(area="Dynamic linker",
         sources=["kernel/elf_dynamic.c", "kernel/elf_dynload.c"],
         linked=["zeroos_dyn_parse", "elf_dynload_apply"],
         reach=["elf_dynload_"],
         boot=["dynamic loader probe passed"],
         host=["elf-dynamic-test"],
         docs=["docs/ZEROOS_MASTER/USERSPACE.md"]),
    dict(area="Storage",
         sources=["kernel/storage/block.c", "kernel/storage/ahci.c",
                  "kernel/storage/gpt.c"],
         linked=["block_", "ahci_"],
         reach=['block_', 'ahci_'],
         boot=["storage Stage 3 certification complete",
               "storage block layer scheduler/fault/timeout self-test passed"],
         host=[],
         docs=[]),
    dict(area="Storage reliability",
         sources=["kernel/storage/block_health.h",
                  "kernel/storage/block.c",
                  "tests/block_health_test.c",
                  "tools/storage/reliability_test.py"],
         linked=["block_device_health"],
         boot=["storage block reliability health/degraded/flush-ordering passed",
               "block health ",
               "storage fragmentation workload:",
               "storage sparse file: 2 MiB hole",
               "storage metadata exhaustion:",
               "storage directory scale:",
               "storage device health: degraded served I/O"],
         host=["block-health-test"],
         docs=["docs/ZEROOS_MASTER/STORAGE.md"]),
    dict(area="Filesystem",
         sources=["kernel/storage/zjfs.c", "kernel/storage/test_fs_malicious.c"],
         linked=["zjfs_", "storage_selftest_malicious"],
         reach=['zjfs_'],
         reach_from="kernel/storage/storage.c",
         boot=["storage VFS/ZJFS/page-cache self-test passed",
               "storage malicious-image metadata self-test passed"],
         host=[],
         docs=["docs/ZEROOS_MASTER/ZJFS.md"]),
    dict(area="VFS",
         sources=["kernel/storage/vfs.c"],
         linked=["vfs_"],
         reach=['vfs_'],
         reach_from="kernel/storage/storage.c",
         boot=["storage VFS/ZJFS/page-cache self-test passed",
               "storage malicious-image metadata self-test passed",
               "VFS forced unmount refuses live references"],
         host=[],
         docs=["docs/ZEROOS_MASTER/VFS.md"]),
    dict(area="PCI",
         sources=["kernel/pci.c"],
         linked=["pci_"],
         reach=['pci_'],
         reach_from="kernel/storage/storage.c",
         boot=["session pci enumeration visible to Ring-3"],
         host=[],
         docs=[]),
    dict(area="USB",
         sources=["kernel/usb_core.c"],
         linked=["usb_"],
         reach=['usb_'],
         boot=[],
         host=["usb-core-test"],
         docs=[]),
    dict(area="Input",
         sources=["kernel/input.c", "kernel/input_core.c",
                  "kernel/scancode_core.c", "kernel/mouse_core.c"],
         linked=["input_"],
         reach=['input_'],
         boot=["input blocking wait/wake path passed",
               "session input routing passed"],
         host=["input-core-test", "scancode-core-test", "mouse-core-test"],
         docs=[]),
    dict(area="Display",
         sources=["kernel/fb.c", "kernel/display_core.c"],
         linked=["fb_"],
         reach=['fb_'],
         boot=["display present contract verified",
               "session compositor frame path passed"],
         host=["display-core-test"],
         docs=[]),
    dict(area="Graphics",
         sources=["kernel/fb.c", "kernel/gpu_core.c",
                  "userspace/desktop/src/compositor.c"],
         linked=["fb_", "gpu_core_"],
         reach=['fb_present_command_'],
         boot=["scanout"],
         host=["gpu-core-test", "desktop-tests"],
         docs=["docs/ZEROOS_MASTER/GRAPHICS.md"]),
    dict(area="UI",
         sources=["userspace/desktop/src/ui.c", "userspace/desktop/src/bar.c",
                  "userspace/desktop/src/capsule.c",
                  "userspace/desktop/src/ux.c",
                  "userspace/desktop/src/budgets.c",
                  "userspace/desktop/src/reliability.c",
                  "userspace/desktop/src/filemgr.c",
                  "userspace/desktop/src/pkg_policy.c",
                 "userspace/desktop/src/browser_policy.c"],
         linked=[],
         boot=["session desktop painted across the full panel",
               "session display and input UX policy passed",
               "session desktop reliability policy passed",
               "session package and sandbox policy passed",
               "browser untrusted content policy passed",
               "session background work cancellable passed"],
         host=["desktop-tests"],
         implementation_note="in-flight background work is cancellable and suspendable (begin/step/suspend/resume/cancel tokens on zd_bp_background with optional tick budgets; unregister-to-zero cancels its items), guest-proven by the session self-test; registration caps and timer throttling unchanged",
         docs=["docs/ZEROOS_MASTER/DISPLAY_INPUT_UX.md",
               "docs/ZEROOS_MASTER/DESKTOP_RELIABILITY.md",
               "docs/ZEROOS_MASTER/PACKAGE_SANDBOX_POLICY.md",
               "docs/ZEROOS_MASTER/BROWSER_UNTRUSTED_CONTENT.md"]),
    dict(area="Networking",
         sources=["kernel/net_core.c", "kernel/net_stack.c",
                  "kernel/net_transport.c", "kernel/net_socket.c",
                  "kernel/net_socket_bridge.c", "kernel/netif.c",
                  "kernel/net_nic.c", "kernel/net_probe_core.c",
                  "kernel/dns_core.c", "tools/net_guest_test.sh"],
         linked=["net_", "netif_", "net_socket_bridge_"],
         reach=['net_', 'netif_', 'net_socket_bridge_'],
         boot=["net0: rtl8139 attached",
               "session clock, entropy and UDP socket syscalls passed"],
         host=["net-core-test", "net-stack-test", "netif-test",
               "net-socket-test", "net-socket-bridge-test", "net-route-test",
               "net-transport-test", "net-l2-test",
               "net-arp-test", "net-ipv6-test",
               "net-conntrack-test", "net-probe-test"],
         docs=["docs/ZEROOS_MASTER/NETWORKING.md"],
         implementation_note="guest Ethernet/IP/TCP/DNS/DHCP evidence is proven by the ZEROOS_TEST_NET_PROBE boot (`make iso-net-probe`, `tools/net_guest_test.sh`, CI step Guest network probe certification), not by the desktop boot milestone list; production builds compile the probe out"),
    dict(area="Entropy",
         sources=["kernel/random_core.c", "kernel/random.c"],
         linked=["zeroos_random_", "random_init"],
         reach=['random_init', 'random_self_test'],
         boot=["entropy core self-test passed"],
         host=["random-core-test"],
         docs=["docs/ZEROOS_MASTER/ENTROPY_AND_TIME.md"]),
    dict(area="Wi-Fi",
         sources=["kernel/wifi_core.c", "kernel/wifi_probe.c",
                  "tools/wifi_guest_test.sh",
                  "userspace/desktop/src/wifi.c"],
         linked=["wifi_"],
         reach=['wifi_'],
         boot=[],
         host=["wifi-core-test", "desktop-tests"],
         docs=["docs/ZEROOS_MASTER/HARDWARE.md"],
         implementation_note="the kernel Wi-Fi driver core (`wifi_core`) implements the tested-only claim gate with explicit capability reporting, guest-proven by the ZEROOS_TEST_WIFI_PROBE boot (`make iso-wifi-probe`, `tools/wifi_guest_test.sh`, CI step Guest Wi-Fi capability certification): `adapters_claimed=0` and an untested registration is refused. ZERO adapters are claimed or bound: QEMU 8.2/9.0/10.0 `hw/net` contains no WLAN device model to test one against, and `userspace/desktop/src/wifi.c` remains a service-model policy core above the driver core"),
    dict(area="Audio",
         sources=["kernel/audio_core.c", "kernel/audio_probe_core.c",
                  "kernel/audio_ac97.c", "tools/audio_guest_test.sh"],
         linked=["audio_"],
         reach=['audio_'],
         boot=[],
         host=["audio-core-test", "audio-probe-test"],
         docs=["docs/ZEROOS_MASTER/HARDWARE.md"],
         implementation_note="AC97 playback DMA consumption is measured in the guest by the ZEROOS_TEST_AUDIO_PROBE boot (`make iso-audio-probe`, `tools/audio_guest_test.sh`, CI step Guest audio probe certification): eight stereo 48 kHz buffers timed against the PIT tick and graded within 200 permille of nominal. Production builds compile the probe out; the bounded audio ring (`audio_core`) is host-tested only and no production audio device driver or capture path is claimed"),
    dict(area="Bluetooth",
         sources=["userspace/desktop/src/bluetooth.c"],
         linked=[],
         boot=[],
         host=["desktop-tests"],
         docs=[],
         implementation_note="host-tested policy/state model only; no real HCI transport, secure pairing, A2DP audio data path, or physical earbuds test"),
    dict(area="Video",
         sources=["userspace/desktop/src/media.c"],
         linked=[],
         boot=[],
         host=[],
         docs=[],
         implementation_note="media.c is a source/rights policy gate, not a codec decoder or playback pipeline"),
    dict(area="Browser",
         sources=["userspace/desktop/src/browser.c"],
         linked=[],
         boot=[],
         host=["desktop-tests"],
         docs=[],
         implementation_note="tab lifecycle/policy only; not a browser engine"),
    dict(area="Windows compatibility",
         sources=["userspace/compat/src",
                  "userspace/desktop/src/runtime_policy.c"],
         linked=[],
         boot=["runtime operational policy passed"],
         host=["desktop-tests", "compat-tests"],
         implementation_note=("PE import-directory parser + registry binder "
                              "(zpe_parse_imports/zcompat_bind_imports, pin/unwind "
                              "on refusal) and the Win32 thread model "
                              "(zcompat_thread_*) are implemented and host-tested; "
                              "foreign-code execution/syscall translation is not "
                              "implemented and not claimed"),
         docs=["docs/ZEROOS_MASTER/RUNTIME_COMPAT_POLICY.md"]),
    dict(area="Android",
         sources=["userspace/compat/src/android.c",
                  "userspace/desktop/src/runtime_policy.c"],
         linked=[],
         boot=["runtime operational policy passed"],
         host=["desktop-tests"],
         docs=["docs/ZEROOS_MASTER/RUNTIME_COMPAT_POLICY.md"]),
    dict(area="Package manager",
         sources=["userspace/desktop/src/package.c",
                  "userspace/desktop/src/trust.c"],
         linked=[],
         boot=[],
         host=["desktop-tests"],
         docs=["docs/ZEROOS_MASTER/STAGE_6_SIGNED_TRUST.md"]),
    dict(area="Signed trust",
         sources=["kernel/verify_core.c", "userspace/desktop/src/trust.c"],
         linked=["verify_core", "zeroos_verify_", "zeroos_ed25519_"],
         reach=["zeroos_verify_core_self_test"],
         boot=["verification core self-test passed"],
         host=["verify-core-test", "desktop-tests"],
         docs=["docs/ZEROOS_MASTER/STAGE_6_SIGNED_TRUST.md"]),
    dict(area="Security",
         sources=["kernel/sandbox.c", "kernel/crypto.c",
                  "kernel/verify_core.c", "kernel/random_core.c",
                  "kernel/random.c", "kernel/aslr_core.c",
                  "kernel/aslr.c", "kernel/access_core.c",
                  "kernel/access.c", "kernel/shutdown.c",
                  "kernel/shutdown_core.c", "kernel/display_core.c",
                  "userspace/desktop/src/vault.c",
                  "userspace/desktop/src/privacy_policy.c",
                  "userspace/desktop/src/ai_safety.c"],
         linked=["sandbox_", "crypto_", "zeroos_verify_", "zeroos_random_",
                 "zeroos_aslr_", "aslr_self_test", "zeroos_access_",
                 "access_session_", "shutdown_prepare",
                 "zeroos_shutdown_activity_"],
         reach=['sandbox_', 'random_init', 'aslr_self_test', 'access_system_init',
                'shutdown_self_test'],
         boot=["access-control core self-test passed",
               "address-space randomization self-test passed",
               "shutdown active-work core self-test passed",
               "session identity and capability gating passed",
               "privacy policy passed"],
         host=["crypto-core-test", "verify-core-test", "access-core-test",
               "access-kernel-policy-test", "aslr-core-test",
               "shutdown-activity-test", "desktop-tests"],
         docs=["docs/ZEROOS_MASTER/STAGE_6_SIGNED_TRUST.md",
               "docs/ZEROOS_MASTER/STAGE_6_IDENTITY_ACCESS.md",
               "docs/ZEROOS_MASTER/ACPI.md",
               "docs/ZEROOS_MASTER/PRIVACY_POLICY.md",
               "docs/ZEROOS_MASTER/LOCKING.md"]),
    dict(area="Recovery",
         sources=["userspace/desktop/src/recovery.c",
                  "kernel/shutdown_core.c", "kernel/display_core.c",
                  "userspace/desktop/src/ai_safety.c",
                  "kernel/recovery_boot_core.c", "kernel/recovery_boot.c",
                  "grub/grub.cfg", "tools/recovery_boot_test.sh"],
         linked=["zeroos_shutdown_activity_", "shutdown_prepare",
                 "display_present_admissible", "recovery_boot_request",
                 "zeroos_recovery_parse"],
         boot=["shutdown active-work core self-test passed"],
         host=["shutdown-activity-test", "desktop-tests",
               "recovery-boot-core-test"],
         docs=["docs/ZEROOS_MASTER/STAGE_6_IDENTITY_ACCESS.md",
               "docs/ZEROOS_MASTER/ACPI.md"],
         implementation_note="standalone recovery boot (GRUB `ZEROOS recovery` entry, Multiboot2 command line, recovery-only kernel task with zjfs_check and optional ACPI S5) is proven by its own QEMU gate `tools/recovery_boot_test.sh` (CI step Standalone recovery boot certification), not by the desktop boot milestone list"),
    dict(area="Updates",
         sources=["userspace/desktop/src/update.c",
                  "userspace/desktop/src/trust.c"],
         linked=[],
         boot=[],
         host=["desktop-tests"],
         docs=["docs/ZEROOS_MASTER/STAGE_6_SIGNED_TRUST.md"]),
    dict(area="ZERO AI",
         sources=["userspace/desktop/src/ai.c",
                  "userspace/desktop/src/ai_safety.c",
                  "userspace/desktop/src/nlp.c",
                  "userspace/desktop/src/automation.c"],
         linked=[],
         boot=["session ai safety policy passed",
               "session automation cancellable passed",
               "session ai resource measured"],
         host=["desktop-tests"],
         docs=["docs/ZEROOS_MASTER/ZERO_AI_SAFETY.md"],
         implementation_note="multi-step automation runs are cancellable in flight (begin/step/cancel tokens, permission-first gate before step one, per-run tick budgets, audited terminal states) and AI resident-byte/busy-tick usage is measured under idle/active/load; both proven in-guest by the session self-tests (boot milestones) and deterministically by host suites in desktop-tests (test_automation/test_ai)"),
    dict(area="Control Center",
         sources=["userspace/desktop/src/control_center.c"],
         linked=[],
         boot=[],
         host=["desktop-tests"],
         docs=[],
         implementation_note="host test keeps G560 runtime telemetry and active decoder capability unknown; the hardware inventory script is a one-shot preflight, not a runtime collector"),
    dict(area="Search",
         sources=["userspace/desktop/src/search.c"],
         linked=[],
         boot=[],
         host=["desktop-tests"],
         docs=[]),
    dict(area="Gaming",
         sources=["userspace/desktop/src/gaming.c",
                  "userspace/desktop/src/gaming_policy.c",
                  "kernel/../tools/g560_benchmark.py"],
         linked=[],
         boot=["gaming and performance policy passed"],
         host=["desktop-tests", "controller-core-test"],
         implementation_note=("kernel controller core claims a device only when "
                              "registered, tested and connected, and refuses "
                              "input reports from unclaimed devices; zero "
                              "controllers claimed (none tested)"),
         docs=["docs/ZEROOS_MASTER/GAMING_PERFORMANCE_POLICY.md"]),
    dict(area="Study",
         sources=["userspace/desktop/src/study.c",
                  "userspace/desktop/src/ocr.c"],
         linked=[],
         boot=[],
         host=["desktop-tests"],
         docs=[]),
    dict(area="Backup",
         sources=["userspace/desktop/src/backup.c",
                  "userspace/desktop/src/portability.c",
                  "userspace/desktop/src/snapshot.c"],
         linked=[],
         boot=["data portability and backup policy passed"],
         host=["desktop-tests", "portability-policy-test"],
         docs=["docs/ZEROOS_MASTER/DATA_PORTABILITY_POLICY.md"]),
    dict(area="CPU ISA RAS",
         sources=["userspace/desktop/src/cpupolicy.c"],
         linked=[],
         boot=["cpu ISA and RAS policy passed"],
         host=["desktop-tests", "cpu-isa-policy-test"],
         docs=["docs/ZEROOS_MASTER/CPU_ISA_RAS_POLICY.md"]),
    dict(area="Boot chain",
         sources=["userspace/desktop/src/bootpolicy.c"],
         linked=[],
         boot=["boot chain and firmware edge-case policy passed"],
         host=["desktop-tests", "boot-chain-policy-test"],
         docs=["docs/ZEROOS_MASTER/BOOT_CHAIN_FIRMWARE_POLICY.md"]),
    dict(area="Time and locale",
         sources=["userspace/desktop/src/timepolicy.c"],
         linked=[],
         boot=["time, calendar and locale policy passed"],
         host=["desktop-tests", "time-calendar-policy-test"],
         docs=["docs/ZEROOS_MASTER/TIME_CALENDAR_LOCALE_POLICY.md"]),
    dict(area="Crash dumps",
         sources=["userspace/desktop/src/crashreport.c"],
         linked=[],
         boot=["crash dumps and panic forensics policy passed"],
         host=["desktop-tests", "crash-dump-policy-test"],
         docs=["docs/ZEROOS_MASTER/CRASH_DUMP_FORENSICS_POLICY.md"]),
    dict(area="Installer",
         sources=["userspace/desktop/src/installer.c"],
         linked=[],
         boot=["installer and first-boot policy passed"],
         host=["desktop-tests", "installer-policy-test"],
         docs=["docs/ZEROOS_MASTER/INSTALLER_FIRST_BOOT_POLICY.md"]),
    dict(area="Release supply chain",
         sources=["userspace/desktop/src/release_trust.c"],
         linked=[],
         boot=["release and supply-chain security policy passed"],
         host=["desktop-tests", "release-supply-chain-policy-test"],
         docs=["docs/ZEROOS_MASTER/RELEASE_SUPPLY_CHAIN_SECURITY.md"]),
    dict(area="Documentation consistency",
         sources=["userspace/desktop/src/docledger.c"],
         linked=[],
         boot=["documentation consistency ledger passed"],
         host=["desktop-tests", "documentation-consistency-policy-test"],
         docs=["docs/ZEROOS_MASTER/DOCUMENTATION_CONSISTENCY_LEDGER.md"]),
    dict(area="Formal invariants",
         sources=["userspace/desktop/src/invariants.c"],
         linked=[],
         boot=["formal invariants and proof-oriented checks passed"],
         host=["desktop-tests", "formal-invariants-policy-test"],
         docs=["docs/ZEROOS_MASTER/FORMAL_INVARIANTS_POLICY.md"]),
    dict(area="Test infrastructure",
         sources=["userspace/desktop/src/testmeta.c"],
         linked=[],
         boot=["test infrastructure policy passed"],
         host=["desktop-tests", "testmeta-policy-test"],
         docs=["docs/ZEROOS_MASTER/TEST_INFRASTRUCTURE_POLICY.md"]),
    dict(area="Observability",
         sources=["userspace/desktop/src/observability.c",
                  "userspace/desktop/src/watchdog.c"],
         linked=[],
         boot=["observability and operations policy passed"],
         host=["desktop-tests", "observability-policy-test"],
         docs=["docs/ZEROOS_MASTER/OBSERVABILITY_OPERATIONS_POLICY.md"]),
    dict(area="Accessibility",
         sources=["userspace/desktop/src/a11y.c",
                  "userspace/desktop/src/i18n.c"],
         linked=[],
         boot=[],
         host=["desktop-tests"],
         docs=[]),
    dict(area="Power",
         sources=["kernel/acpi.c", "kernel/power.c", "kernel/power_core.c",
                  "userspace/desktop/src/lifecycle.c"],
         linked=["acpi_", "power_"],
         reach=['acpi_', 'power_'],
         boot=["ACPI power core self-test passed",
               "ACPI power management initialized"],
         host=["desktop-tests", "power-core-test"],
         docs=["docs/ZEROOS_MASTER/ACPI.md"]),
    dict(area="Thermal",
         sources=["kernel/thermal_core.c", "kernel/thermal.c",
                  "kernel/thermal_probe.c", "tools/thermal_guest_test.sh",
                  "userspace/desktop/src/governor.c"],
         linked=["thermal_"],
         reach=['thermal_'],
         boot=[],
         host=["desktop-tests", "thermal-core-test"],
         docs=["docs/ZEROOS_MASTER/HARDWARE.md"],
         implementation_note="thermal-zone policy transitions are fault-tested in the guest by the ZEROOS_TEST_THERMAL_PROBE boot (`make iso-thermal-probe`, `tools/thermal_guest_test.sh`, CI step Guest thermal fault certification): WARNING injection keeps the system running, CRITICAL injection drives a controlled ACPI S5 shutdown; invalid-sample fail-safe is host-proven in `thermal_core`. No thermal sensor driver or AML thermal zone is claimed; injection is test-only"),
    dict(area="Performance",
         sources=["tools/g560_benchmark.py", "kernel/resource_core.c"],
         linked=["resource_"],
         reach=['resource_'],
         boot=[],
         host=["resource-core-test"],
         docs=[],
         implementation_note="resource-policy host test only; no G560 performance measurement is established"),
    dict(area="G560 hardware",
         sources=[],
         linked=[],
         boot=[],
         host=[],
         docs=[]),
    dict(area="QEMU",
         sources=["tools/boot_test.sh", "tools/boot_milestones.txt"],
         linked=[],
         boot=["foundation milestone reached"],
         host=[],
         docs=["docs/ZEROOS_MASTER/BUILD.md"]),
    dict(area="Release",
         sources=["tools/release.sh", "tools/check_release_hygiene.sh",
                  "tools/verify_iso.py"],
         linked=[],
         boot=[],
         host=[],
         docs=["docs/ZEROOS_MASTER/BUILD.md"]),
]

HW_REPORT_DIR = "docs/ZEROOS_MASTER/hardware"


def read(path):
    try:
        with open(path, "rb") as fh:
            return fh.read().decode("utf-8", "replace")
    except OSError:
        return ""


def exists(path):
    full = path if os.path.isabs(path) else os.path.join(REPO, path)
    if os.path.isdir(full):
        return any(True for _ in os.listdir(full))
    return os.path.exists(full)


def kernel_symbols(build_dir):
    """Symbol names actually present in the linked kernel image."""
    elf = os.path.join(REPO, build_dir, "zeroos.elf")
    if not os.path.exists(elf):
        return None
    try:
        out = subprocess.run(["nm", elf], capture_output=True, text=True,
                             check=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return None
    syms = set()
    for line in out.splitlines():
        parts = line.split()
        if parts:
            syms.add(parts[-1])
    return syms


def host_binaries(build_dir):
    d = os.path.join(REPO, build_dir)
    if not os.path.isdir(d):
        return set()
    return {name for name in os.listdir(d)
            if os.access(os.path.join(d, name), os.X_OK)
            and not os.path.isdir(os.path.join(d, name))}


def boot_milestones():
    return read(os.path.join(REPO, "tools/boot_milestones.txt"))


def execute_host_test(binary, build_dir, cache):
    """Run each named host test once; an executable file alone is not evidence."""
    if binary in cache:
        return cache[binary]
    path = os.path.join(REPO, build_dir, binary)
    if not os.path.isfile(path) or not os.access(path, os.X_OK):
        cache[binary] = (False, "not built")
        return cache[binary]
    try:
        result = subprocess.run([path], cwd=REPO, capture_output=True,
                                text=True, timeout=180, check=False)
    except (OSError, subprocess.TimeoutExpired) as exc:
        cache[binary] = (False, f"execution error: {exc}")
        return cache[binary]
    if result.returncode != 0:
        tail = (result.stdout + result.stderr).strip().splitlines()[-4:]
        cache[binary] = (False, f"exit={result.returncode}; {' | '.join(tail)}")
    else:
        cache[binary] = (True, "exit=0")
    return cache[binary]


def area_qemu_evidence(spec, qemu_evidence):
    """A static milestone definition never counts; check each live serial log."""
    if not spec["boot"]:
        return "NOT_REQUIRED", []
    if qemu_evidence.get("state") != "CURRENT_QEMU_CERTIFIED":
        return qemu_evidence.get("state", "NOT_PROVIDED"), []
    serial_logs = qemu_evidence.get("serial_logs", [])
    if not serial_logs:
        return "INVALID", ["manifest has no validated raw serial logs"]
    missing = []
    for marker in spec["boot"]:
        for log_path in serial_logs:
            if marker not in read(log_path):
                missing.append(f"{marker} ({Path(log_path).name})")
    if missing:
        return "CURRENT_QEMU_NOT_COVERED", missing
    return "CURRENT_QEMU_CERTIFIED", []


def classify(spec, syms, binaries, milestones, qemu_evidence, host_results,
             host_failures, build_dir):
    """Return (implementation/test state, evidence, area-specific QEMU state)."""
    ev = []
    have_sources = [source for source in spec["sources"] if exists(source)]
    if not have_sources:
        return "SPEC_ONLY", "no source in the tree", area_qemu_evidence(spec, qemu_evidence)[0]
    ev.append(f"source: {len(have_sources)}/{len(spec['sources'])}")
    if spec.get("implementation_note"):
        ev.append(spec["implementation_note"])

    status = "IMPLEMENTED"
    if spec["linked"]:
        if syms is None:
            ev.append("kernel ELF absent - linkage cannot be verified")
            status = "FOUNDATION"
        else:
            hits = sorted({fragment for fragment in spec["linked"]
                           if any(fragment in symbol for symbol in syms)})
            if hits:
                ev.append("linked symbols: " + ", ".join(hits))
            else:
                ev.append("not linked into the kernel ELF (host-side only)")
                status = "FOUNDATION"

    reach = spec.get("reach")
    if reach and status != "FOUNDATION":
        source = read(os.path.join(REPO, spec.get("reach_from", "kernel/kernel.c")))
        reached = sorted({prefix for prefix in reach
                          if re.search(prefix + r"[a-z0-9_]*\s*\(", source)})
        if reached:
            ev.append("boot-path call sites: " + ", ".join(reached))
            status = "INTEGRATED"
        else:
            ev.append("linked into image but no matching boot-path call found")

    if spec["host"]:
        results = {binary: execute_host_test(binary, build_dir, host_results)
                   for binary in spec["host"]}
        passed = [binary for binary, result in results.items() if result[0]]
        failed = [binary for binary, result in results.items() if not result[0]
                  and result[1] != "not built"]
        missing = [binary for binary, result in results.items() if result[1] == "not built"]
        if failed:
            for binary in failed:
                host_failures.append(f"{spec['area']}/{binary}: {results[binary][1]}")
            ev.append("host test failed: " + ", ".join(failed))
        if missing:
            ev.append("host test binary missing: " + ", ".join(missing))
        if len(passed) == len(spec["host"]):
            ev.append("host tests executed successfully: " + ", ".join(passed))
            if LADDER.index(status) < LADDER.index("TESTED"):
                status = "TESTED"

    qemu_state, qemu_details = area_qemu_evidence(spec, qemu_evidence)
    if spec["boot"]:
        static_missing = [marker for marker in spec["boot"] if marker not in milestones]
        if static_missing:
            ev.append("milestone definition missing expected text: " + ", ".join(static_missing))
        elif qemu_state == "CURRENT_QEMU_CERTIFIED":
            ev.append(f"current QEMU raw logs contain all {len(spec['boot'])} area milestones")
            status = "QEMU_CERTIFIED"
        elif qemu_details:
            ev.append("QEMU evidence does not cover: " + ", ".join(qemu_details))
        else:
            ev.append(f"no current QEMU run evidence ({qemu_state}); static milestones are expectations only")

    for doc in spec["docs"]:
        if not exists(doc):
            ev.append(f"missing doc {doc}")
    return status, "; ".join(ev), qemu_state


def inspect_hardware_reports(directory):
    """Validate every JSON report; a non-empty directory is never hardware evidence."""
    report_dir = Path(directory)
    candidates = sorted(path for path in report_dir.glob("*.json") if path.is_file()) if report_dir.is_dir() else []
    if not candidates:
        return {"state": "NOT_PROVIDED", "reports": [], "details": "no JSON measurement reports"}
    details = []
    all_pass = True
    for path in candidates:
        try:
            report, checks = validate_measurement_file(path)
        except (EvidenceError, OSError, ValueError) as exc:
            all_pass = False
            details.append(f"{path.name}: INVALID/STALE ({exc})")
            continue
        passed = all(check["passed"] for check in checks)
        if not passed:
            all_pass = False
        details.append(
            f"{path.name}: {'TARGETS_PASS' if passed else 'TARGETS_FAIL'}; collector/sign-off unverified"
        )
    return {
        "state": "TARGETS_PASS_NOT_CERTIFIED" if all_pass else "INCOMPLETE_OR_TARGETS_FAIL",
        "reports": [path.name for path in candidates],
        "details": "; ".join(details),
    }


def render(rows, build_dir, qemu_evidence, hardware_evidence, historical_evidence=None):
    current_qemu = qemu_evidence.get("state", "NOT_PROVIDED")
    if historical_evidence and historical_evidence.get("state") == "HISTORICAL_NOT_CURRENT":
        historical_qemu = (
            f"recorded for commit `{historical_evidence.get('commit_sha')}`; "
            "not current and not awarded as certification"
        )
    elif historical_evidence and historical_evidence.get("state") == "INVALID":
        historical_qemu = "manifest invalid; no historical certification inferred"
    elif historical_evidence:
        historical_qemu = f"separate record state: {historical_evidence.get('state')}"
    elif current_qemu == "HISTORICAL_NOT_CURRENT":
        current_qemu = "NOT_CURRENT (see historical record below)"
        historical_qemu = (
            f"recorded for commit `{qemu_evidence.get('commit_sha')}`; "
            "not current and not awarded as certification"
        )
    elif current_qemu in {
        "CURRENT_QEMU_CERTIFIED",
        "CURRENT_QEMU_PASS_NOT_CERTIFIED",
        "CURRENT_QEMU_PASS_UNATTESTED",
    }:
        historical_qemu = "no separate historical manifest supplied"
    elif current_qemu == "NOT_PROVIDED":
        historical_qemu = "none recorded"
    else:
        historical_qemu = "manifest invalid; no historical certification inferred"
    out = [
        "# ZEROOS completion matrix",
        "",
        "Generated by `tools/completion_matrix.py`. Implementation, host-test, QEMU, and physical-device evidence are kept distinct.",
        "Static milestone declarations and directory contents are requirements/inventory only; neither is execution evidence.",
        "",
        f"Kernel image inspected: `{build_dir}/zeroos.elf`",
        f"Current QEMU evidence: **{current_qemu}** — {qemu_evidence.get('reason', 'no result')}",
        f"Historical QEMU record: {historical_qemu}",
        f"Physical G560 evidence: **{hardware_evidence['state']}** — {hardware_evidence['details']}",
        "",
        "The hardware report validator checks an exact schema, current commit/source-tree binding, full device inventory, target arithmetic, and raw artifact hashes. It cannot authenticate collection or grant G560 certification.",
        "QEMU certification requires those current, revalidated raw artifacts plus a verified external GitHub artifact attestation; a local manifest alone is only an UNATTESTED pass.",
        "",
        "Statuses follow the implementation/evidence ladder:",
        "",
        "```",
        "SPEC_ONLY < FOUNDATION < PARTIAL < IMPLEMENTED < INTEGRATED",
        "          < TESTED < QEMU_CERTIFIED < G560_VALIDATED",
        "```",
        "",
        "`G560_VALIDATED` is never inferred from an operator-supplied report; reports can show `TARGETS_PASS_NOT_CERTIFIED` only.",
        "",
        "| Area | Derived state | Evidence | Current QEMU state |",
        "| --- | --- | --- | --- |",
    ]
    for status, area, ev, qemu_state in rows:
        out.append(f"| {area} | {status} | {ev} | {qemu_state} |")
    out.append("")
    return "\n".join(out)


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("--qemu-manifest", type=Path,
                    help="current QEMU manifest (default: BUILD/qemu_certification_manifest.json)")
    ap.add_argument("--historical-qemu-manifest", type=Path,
                    help="optional archived manifest; shown separately and never promotes current status")
    ap.add_argument("--verify-qemu-attestation", action="store_true",
                    help="verify the manifest through GitHub CLI before allowing QEMU_CERTIFIED")
    ap.add_argument("--qemu-repository",
                    help="GitHub OWNER/REPO containing the artifact attestation")
    ap.add_argument("--hardware-report-dir", default=HW_REPORT_DIR)
    ap.add_argument("--write", action="store_true",
                    help="write docs/ZEROOS_MASTER/COMPLETION_MATRIX.md")
    ap.add_argument("--strict", metavar="AREA=MIN", action="append",
                    default=[],
                    help="fail if AREA is below MIN, e.g. --strict Boot=QEMU_CERTIFIED")
    args = ap.parse_args(argv[1:])

    syms = kernel_symbols(args.build_dir)
    binaries = host_binaries(args.build_dir)
    milestones = boot_milestones()
    build_path = Path(args.build_dir)
    qemu_manifest_path = args.qemu_manifest or (build_path / MANIFEST_NAME)
    qemu_evidence = validate_manifest(
        qemu_manifest_path, build_path,
        verify_github_attestation=args.verify_qemu_attestation,
        repository=args.qemu_repository,
    )
    historical_evidence = (
        validate_manifest(args.historical_qemu_manifest, build_path)
        if args.historical_qemu_manifest else None
    )
    hardware_evidence = inspect_hardware_reports(args.hardware_report_dir)

    host_results = {}
    host_failures = []
    rows = []
    for spec in AREA:
        status, ev, qemu_state = classify(
            spec, syms, binaries, milestones, qemu_evidence,
            host_results, host_failures, args.build_dir,
        )
        rows.append((status, spec["area"], ev, qemu_state))

    text = render(rows, args.build_dir, qemu_evidence, hardware_evidence,
                  historical_evidence)
    if args.write:
        dest = os.path.join(REPO, "docs/ZEROOS_MASTER/COMPLETION_MATRIX.md")
        with open(dest, "w", encoding="utf-8") as fh:
            fh.write(text)
        print(f"wrote {dest}")
    else:
        print(text)

    by_area = {area: status for status, area, _, _ in rows}
    failures = []
    for rule in args.strict:
        if "=" not in rule:
            print(f"--strict expects AREA=MIN, got {rule!r}", file=sys.stderr)
            return 2
        area, minimum = rule.split("=", 1)
        if area not in by_area:
            print(f"--strict names unknown area {area!r}", file=sys.stderr)
            return 2
        if minimum not in LADDER:
            print(f"--strict names unknown state {minimum!r}", file=sys.stderr)
            return 2
        if LADDER.index(by_area[area]) < LADDER.index(minimum):
            failures.append(f"{area}: {by_area[area]} < required {minimum}")

    tally = {}
    for status, _, _, _ in rows:
        tally[status] = tally.get(status, 0) + 1
    print("state tally: " + ", ".join(
        f"{state}={tally[state]}" for state in LADDER if state in tally), file=sys.stderr)
    if host_failures:
        failures.extend("host-test failure: " + item for item in host_failures)
    if failures:
        for failure in failures:
            print(f"completion-matrix: FAIL {failure}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
