BUILD := build
KERNEL := $(BUILD)/zeroos.elf
ISO := $(BUILD)/zeroos.iso
HARDWARE_CORE_NAMES := net_core net_route net_transport net_conntrack net_l2 net_arp net_ipv6 net_icmp netif net_stack net_socket net_socket_bridge firewall dns_core net_probe_core audio_probe_core driver_probe_core thermal_core wifi_core controller_core dhcp_core input_core usb_core audio_core display_core gpu_core driver_core dma resource_core scancode_core mouse_core crypto random_core random aslr_core aslr net_nic power_core elf_dynamic verify_core access_core
HARDWARE_CORE_OBJS := $(addprefix $(BUILD)/hardware-,$(addsuffix .o,$(HARDWARE_CORE_NAMES)))

CC := gcc
LD := ld
AS := gcc

# Kernel C remains general-register-only: interrupt/scheduler handlers may
# not borrow user FP/SIMD registers. The audited FXSAVE64/FXRSTOR64 boundary in
# kernel/fpu.c is the sole production exception, and a scheduler self-test
# deliberately exercises XMM/x87 ownership. kernel-simd-check enforces the
# function-level whitelist on the linked image. User ELFs use the x86-64 ABI;
# their architectural state is saved per task.
CFLAGS := -m64 -mno-red-zone -mgeneral-regs-only -mcmodel=small -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin -nostdinc -Wall -Wextra -Werror -O2 -Iuserspace/include
CFLAGS += $(EXTRA_CFLAGS)
ASFLAGS := -m64 -ffreestanding -fno-pic -fno-pie -nostdlib
LDFLAGS := -m elf_x86_64 -T kernel/linker.ld -nostdlib -Map=$(BUILD)/zeroos.map

.PHONY: all clean elf iso iso-test iso-poweroff poweroff-test iso-reboot-active reboot-active-test iso-recovery recovery-boot-test iso-net-probe net-probe-test iso-audio-probe audio-probe-guest-test iso-driver-probe driver-probe-guest-test iso-thermal-probe thermal-probe-guest-test iso-wifi-probe wifi-probe-guest-test iso-controller-probe controller-probe-guest-test iso-g560-measure g560-measure-guest-test final-gap-audit zjfs-malicious-test verify-iso verify-multiboot2 repro-check boot-test completion-matrix run run-test check storage-tools-check sbom release-symbols offline-check network-offline-check release-hygiene stage1-scheduler-cert stage2-userspace-cert stage3-storage-cert stage4-hardware-cert stage5-desktop-cert stage6-security-cert stage7-gpu-media-cert stage8-compat-cert stage9-ai-perf-cert stage10-certification-release kernel-simd-check userspace-abi-check userspace-runtime-check userspace-abi-consistency hardware-core-test block-op-stats-test block-health-test desktop-check compat-check proc-accounting-test network-security-test dhcp-recovery-test gpu-policy-test ux-policy-test desktop-reliability-policy-test package-sandbox-policy-test browser-policy-test runtime-policy-test gaming-policy-test privacy-policy-test portability-policy-test observability-policy-test testmeta-policy-test formal-invariants-policy-test documentation-consistency-policy-test release-supply-chain-policy-test installer-policy-test crash-dump-policy-test time-calendar-policy-test boot-chain-policy-test cpu-isa-policy-test ui-render kstring-test deadline-test block-validation-test stage1-scheduler-soak stage1-scheduler-soak-image stage1-scheduler-race-stress ipc-pipe-test fpu-core-test memory-core-test acpi-core-test aslr-core-test aslr-contract-test recovery-boot-core-test

all: iso

# Reproducible local release gate: compile, Stage 1 scheduler certification,
# Stage 2 userspace certification, Stage 3 storage certification, Stage 4
# hardware certification, Stage 5 desktop certification, Stage 6 security/recovery,
# Stage 7 GPU/media/browser, Stage 8 Windows/Android compatibility,
# Stage 9 AI/ecosystem performance, Stage 10 release certification, ABI, core,
# desktop, compatibility, storage-image recovery, and SIMD-safety checks
# before guest boot.
# The certification build intentionally runs the embedded session in finite
# probe mode. A normal `make` produces the persistent interactive session.
check: CFLAGS += -DZEROOS_BOOT_CERTIFICATION
check: SESSION_CFLAGS += -DZEROOS_BOOT_CERTIFICATION
# NOTE: verify-iso is deliberately NOT a prerequisite here. It is invoked at
# the end of the iso recipe, which keeps it ordered after the image is written;
# listing it as a sibling prerequisite lets `make -j check` run it before the
# image exists.
check: iso zjfs-malicious-test completion-matrix deadline-test block-validation-test kstring-test userspace-abi-check userspace-runtime-check userspace-abi-consistency hardware-core-test aslr-core-test recovery-boot-core-test block-op-stats-test block-health-test lock-core-test deferred-work-test abi-policy-test proc-accounting-test network-security-test gpu-policy-test ux-policy-test desktop-reliability-policy-test package-sandbox-policy-test browser-policy-test runtime-policy-test gaming-policy-test privacy-policy-test portability-policy-test observability-policy-test testmeta-policy-test formal-invariants-policy-test documentation-consistency-policy-test release-supply-chain-policy-test installer-policy-test crash-dump-policy-test time-calendar-policy-test boot-chain-policy-test cpu-isa-policy-test ipc-fuzz-test shutdown-activity-test final-gap-audit desktop-check session-font-check compat-check storage-tools-check release-symbols sbom stage1-scheduler-cert stage2-userspace-cert stage3-storage-cert stage4-hardware-cert stage5-desktop-cert stage6-security-cert stage7-gpu-media-cert stage8-compat-cert stage9-ai-perf-cert stage10-certification-release

# Section AG final gap policy: source-derived sweep over all 17 bullets, with a
# fail-closed allow-list. Regenerates nothing (pass --write to the tool to
# refresh the ledger table); the test guards freshness.
final-gap-audit:
	python3 tools/final_gap_audit.py
	python3 tools/test_final_gap_audit.py

network-security-test:
	python3 tools/test_network_security.py

# Section P graphics security: GPU command/resource core, present-path gating,
# compositor client isolation and parser fuzz evidence.
gpu-policy-test:
	python3 tools/test_gpu_policy.py

# Section Q display/input UX: cursor, repeat, acceleration, layout, clipboard
# lifetime/format, selection, crash focus restoration, modal a11y, contrast.
ux-policy-test:
	python3 tools/test_ux_policy.py

desktop-reliability-policy-test:
	python3 tools/test_desktop_reliability_policy.py

package-sandbox-policy-test:
	python3 tools/test_package_sandbox_policy.py

browser-policy-test:
	python3 tools/test_browser_policy.py

runtime-policy-test:
	python3 tools/test_runtime_policy.py

gaming-policy-test:
	python3 tools/test_gaming_policy.py

privacy-policy-test:
	python3 tools/test_privacy_policy.py

portability-policy-test:
	python3 tools/test_portability_policy.py

observability-policy-test:
	python3 tools/test_observability_policy.py

testmeta-policy-test:
	python3 tools/test_testmeta_policy.py

formal-invariants-policy-test:
	python3 tools/test_formal_invariants_policy.py

documentation-consistency-policy-test:
	python3 tools/test_documentation_consistency_policy.py

release-supply-chain-policy-test:
	python3 tools/test_release_supply_chain_policy.py

installer-policy-test:
	python3 tools/test_installer_policy.py

crash-dump-policy-test:
	python3 tools/test_crash_dump_policy.py

time-calendar-policy-test:
	python3 tools/test_time_calendar_policy.py

boot-chain-policy-test:
	python3 tools/test_boot_chain_policy.py

cpu-isa-policy-test:
	python3 tools/test_cpu_isa_policy.py

storage-tools-check:
	bash tools/storage/host_selftest.sh
	python3 tools/test_iso_boot_extent.py

# Section L filesystem security: hostile image handling, mount policy and
# path/directory-record validation, kernel invariants plus the host suite.
zjfs-malicious-test:
	python3 tools/test_zjfs_malicious_images.py
	python3 tools/test_zjfs_credit_bound_contract.py
	python3 tools/test_zjfs_fsck_fail_closed.py
	python3 tools/test_stage_cert_evidence_strength.py
	python3 tools/test_cert_runtime_evidence.py

# D-34: DHCP retry exhaustion must not strand a host addressless forever.
dhcp-recovery-test:
	python3 tools/test_dhcp_recovery_contract.py

# Stage 6 address-space randomization contract: stack-span placement, ET_DYN
# image bias, launcher wiring and boot-gate evidence.
aslr-contract-test:
	python3 tools/test_aslr_contract.py

# Stage certification gates. Every gate receives $(BUILD) and declares the
# targets that produce the artifacts it consumes.
#
# (a) Without the prerequisites `make -j check` starts a certification before
#     its test binaries or the linked kernel exist and the whole gate fails
#     (reproduced deterministically as "stage10-cert: zeroos.elf missing").
# (b) Without $(BUILD) the gates certified a stale ./build even when the caller
#     selected another tree with BUILD=, e.g. make BUILD=build-fault check.
# Stages 1-5 inspect the linked image and run host suites, so they declare the
# targets that produce those artifacts as well.
# Stage 1 certification links the certification-only early SMP/VMM probes;
# a plain `make elf` remains a production kernel without those entry points.
stage1-scheduler-cert: CFLAGS += -DZEROOS_BOOT_CERTIFICATION
stage1-scheduler-cert: SESSION_CFLAGS += -DZEROOS_BOOT_CERTIFICATION
stage1-scheduler-cert: elf fpu-core-test memory-core-test acpi-core-test
	bash tools/stage1_scheduler_cert.sh $(BUILD)

acpi-core-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -Ikernel \
		-o $(BUILD)/acpi-smp-host-test tests/acpi_smp_host_test.c kernel/acpi.c
	$(BUILD)/acpi-smp-host-test

# Hosted memory tests exercise malformed extents, allocator ownership, and
# Multiboot2 handoff parsing against production memory.c with only low-level
# services stubbed; test hooks/debug bypass are excluded from kernel builds.
memory-core-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -DZEROOS_MEMORY_HOST_TEST \
		-Ikernel -o $(BUILD)/memory-contiguous-free-test \
		tests/memory_contiguous_free_test.c kernel/memory.c
	$(BUILD)/memory-contiguous-free-test
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -DZEROOS_MEMORY_HOST_TEST \
		-Ikernel -o $(BUILD)/multiboot-memory-map-test \
		tests/multiboot_memory_map_test.c kernel/memory.c
	$(BUILD)/multiboot-memory-map-test

# Isolated 10-minute, four-vCPU scheduler soak image. The compile-time guard in
# kernel/scheduler_stress.c forbids this workload from production builds.
STAGE1_SOAK_BUILD := build-stage1-soak
stage1-scheduler-soak-image:
	python3 tools/test_scheduler_soak_contract.py
	python3 tools/test_scheduler_soak_failure_report.py
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_SCHEDULER_SOAK \
		BUILD=$(STAGE1_SOAK_BUILD) iso stage1-scheduler-cert
	bash tools/stage1_scheduler_soak_cert.sh $(STAGE1_SOAK_BUILD)

stage1-scheduler-soak:
	@for tool in gcc ld nm objdump timeout grub-mkrescue xorriso qemu-system-x86_64; do \
		command -v "$$tool" >/dev/null 2>&1 || { \
			echo "stage1-scheduler-soak: required tool missing: $$tool" >&2; \
			exit 1; \
		}; \
	done
	@$(MAKE) --no-print-directory stage1-scheduler-soak-image
	bash tools/scheduler_soak_test.sh $(STAGE1_SOAK_BUILD) 900

# Dedicated deterministic H4 race image; the two- and four-vCPU runs are kept
# separate from the ordinary boot matrix and ten-minute scheduler soak.
STAGE1_RACE_BUILD := build-stage1-race
stage1-scheduler-race-stress:
	python3 tools/test_scheduler_race_contract.py
	@for tool in gcc ld nm objdump timeout grub-mkrescue xorriso qemu-system-x86_64; do \
		command -v "$$tool" >/dev/null 2>&1 || { \
			echo "stage1-scheduler-race-stress: required tool missing: $$tool" >&2; \
			exit 1; \
		}; \
	done
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_SCHEDULER_RACE_STRESS \
		BUILD=$(STAGE1_RACE_BUILD) iso stage1-scheduler-cert
	bash tools/stage1_scheduler_race_cert.sh $(STAGE1_RACE_BUILD)
	bash tools/scheduler_race_stress_test.sh $(STAGE1_RACE_BUILD) 540

stage2-userspace-cert: elf ipc-pipe-test
	bash tools/stage2_userspace_cert.sh $(BUILD)

# Host integration exercise of the production IPC byte-stream implementation.
# Scheduler blocking/wakeup paths remain separately gated by guest probes.
ipc-pipe-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -pthread -Ikernel \
		-Iuserspace/include -ffunction-sections -fdata-sections \
		-Wl,--gc-sections -o $(BUILD)/ipc-pipe-host-test \
		tests/ipc_pipe_host_test.c kernel/ipc.c
	$(BUILD)/ipc-pipe-host-test

stage3-storage-cert: elf
	bash tools/stage3_storage_cert.sh $(BUILD)

stage4-hardware-cert: elf hardware-core-test
	bash tools/stage4_hardware_cert.sh $(BUILD)

stage5-desktop-cert: elf desktop-check
	bash tools/stage5_desktop_cert.sh $(BUILD)

stage6-security-cert: elf hardware-core-test aslr-core-test recovery-boot-core-test
	bash tools/stage6_security_update_recovery_cert.sh $(BUILD)

stage7-gpu-media-cert: elf hardware-core-test
	bash tools/stage7_gpu_media_browser_apps_cert.sh $(BUILD)

stage8-compat-cert: elf compat-check
	bash tools/stage8_windows_android_gaming_cert.sh $(BUILD)

stage9-ai-perf-cert: elf hardware-core-test desktop-check
	bash tools/stage9_zero_ai_ecosystem_performance_cert.sh $(BUILD)

stage10-certification-release: elf
	bash tools/stage10_certification_release.sh $(BUILD)

elf: $(KERNEL)

userspace-abi-check:
	$(CC) -std=c11 -Wall -Wextra -Werror -m64 -Iuserspace/include -fsyntax-only userspace/tests/abi_compile.c

userspace-runtime-check: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin -m64 \
		-Iuserspace/include -c userspace/runtime.c -o $(BUILD)/userspace-runtime.o

userspace-abi-consistency:
	python3 userspace/tests/abi_consistency.py

# Host execution validates the FXSAVE image format, alignment guards, reset
# state, and isolation of x87/XMM/MXCSR state between two saved task contexts.
fpu-core-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -mgeneral-regs-only -Ikernel \
		-o $(BUILD)/fpu-context-test tests/fpu_context_test.c kernel/fpu.c
	$(BUILD)/fpu-context-test

# Stage 5 desktop/platform core: hosted unit + integration suite. Sources
# must also compile freestanding (no libc) for the on-target build.
DESKTOP_DIR := userspace/desktop
DESKTOP_SRC := $(wildcard $(DESKTOP_DIR)/src/*.c)
DESKTOP_TEST_SRC := $(wildcard $(DESKTOP_DIR)/tests/*.c)
DESKTOP_CFLAGS := -std=c11 -Wall -Wextra -Werror -O2 \
	-Iuserspace/include -I$(DESKTOP_DIR)/include -Ikernel

desktop-check: | $(BUILD)
	@set -e; for src in $(DESKTOP_SRC); do \
		$(CC) $(DESKTOP_CFLAGS) -c $$src -o $(BUILD)/desktop-$$(basename $$src .c).o; \
		$(CC) $(DESKTOP_CFLAGS) -ffreestanding -fno-builtin -m64 -c $$src \
			-o $(BUILD)/fs_desktop_$$(basename $$src .c).o; \
	done
	$(CC) $(DESKTOP_CFLAGS) -o $(BUILD)/desktop-tests $(DESKTOP_SRC) $(DESKTOP_TEST_SRC) kernel/crypto.c kernel/verify_core.c
	$(BUILD)/desktop-tests
	@echo "desktop-check: PASS"

# The session renders font8x8.h onto the panel, so a corrupt glyph is a defect
# the person at the machine sees. Gate the table on the host.
session-font-check: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -Iuserspace/include \
		-o $(BUILD)/font8x8-check userspace/session/font8x8_check.c
	$(BUILD)/font8x8-check
	@echo "session-font-check: PASS"

COMPAT_DIR := userspace/compat
COMPAT_SRC := $(wildcard $(COMPAT_DIR)/src/*.c)
COMPAT_TEST_SRC := $(wildcard $(COMPAT_DIR)/tests/*.c)
COMPAT_CFLAGS := -std=c11 -Wall -Wextra -Werror -O2 -I$(COMPAT_DIR)/include

compat-check: | $(BUILD)
	@set -e; for src in $(COMPAT_SRC); do \
		$(CC) $(COMPAT_CFLAGS) -c $$src -o $(BUILD)/compat-$$(basename $$src .c).o; \
		$(CC) $(COMPAT_CFLAGS) -ffreestanding -fno-builtin -m64 -c $$src \
			-o $(BUILD)/fs_compat_$$(basename $$src .c).o; \
	done
	$(CC) $(COMPAT_CFLAGS) -o $(BUILD)/compat-tests $(COMPAT_SRC) $(COMPAT_TEST_SRC)
	$(BUILD)/compat-tests
	@echo "compat-check: PASS"

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/boot.o: boot/boot.S | $(BUILD)
	$(AS) $(ASFLAGS) -c $< -o $@

$(BUILD)/isr.o: boot/isr.S | $(BUILD)
	$(AS) $(ASFLAGS) -c $< -o $@

$(BUILD)/context.o: kernel/context.S | $(BUILD)
	$(AS) $(ASFLAGS) -c $< -o $@

$(BUILD)/ap_trampoline.o: boot/ap_trampoline.S | $(BUILD)
	$(AS) $(ASFLAGS) -c $< -o $@

$(BUILD)/user_entry.o: kernel/user_entry.S | $(BUILD)
	$(AS) $(ASFLAGS) -c $< -o $@

$(BUILD)/audio_ac97.o: kernel/audio_ac97.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

$(BUILD)/driver_probe.o: kernel/driver_probe.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

$(BUILD)/thermal.o: kernel/thermal.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

$(BUILD)/thermal_sensor.o: kernel/thermal_sensor.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

$(BUILD)/thermal_probe.o: kernel/thermal_probe.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

$(BUILD)/wifi_probe.o: kernel/wifi_probe.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

$(BUILD)/wifi_detect.o: kernel/wifi_detect.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

$(BUILD)/controller_probe.o: kernel/controller_probe.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

$(BUILD)/g560_measure_probe.o: kernel/g560_measure_probe.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

$(BUILD)/g560_measure_core.o: kernel/g560_measure_core.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

$(BUILD)/hardware-%.o: kernel/%.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

deadline-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/deadline_test.c -o $(BUILD)/deadline-test
	$(BUILD)/deadline-test

block-validation-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/block_validation_test.c -o $(BUILD)/block-validation-test
	$(BUILD)/block-validation-test

# Stage 6 address-space randomization core: pure placement arithmetic
# (image-window base placement, stack-span planning) exercised on the host.
aslr-core-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/aslr_core_test.c kernel/aslr_core.c -o $(BUILD)/aslr-core-test
	$(BUILD)/aslr-core-test

# Stage 6 standalone recovery boot core: pure Multiboot2 command-line
# recovery-request parser, the recovery milestones and the fsck outcome
# table, exercised on the host.
recovery-boot-core-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/recovery_boot_core_test.c kernel/recovery_boot_core.c -o $(BUILD)/recovery-boot-core-test
	$(BUILD)/recovery-boot-core-test

hardware-core-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_core_test.c kernel/net_core.c -o $(BUILD)/net-core-test
	$(BUILD)/net-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/input_core_test.c kernel/input_core.c -o $(BUILD)/input-core-test
	$(BUILD)/input-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/usb_core_test.c kernel/usb_core.c -o $(BUILD)/usb-core-test
	$(BUILD)/usb-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/audio_core_test.c kernel/audio_core.c -o $(BUILD)/audio-core-test
	$(BUILD)/audio-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/display_core_test.c kernel/display_core.c -o $(BUILD)/display-core-test
	$(BUILD)/display-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/gpu_core_test.c kernel/gpu_core.c -o $(BUILD)/gpu-core-test
	$(BUILD)/gpu-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/driver_core_test.c kernel/driver_core.c -o $(BUILD)/driver-core-test
	$(BUILD)/driver-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_route_test.c kernel/net_route.c -o $(BUILD)/net-route-test
	$(BUILD)/net-route-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_transport_test.c kernel/net_transport.c -o $(BUILD)/net-transport-test
	$(BUILD)/net-transport-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/dhcp_core_test.c kernel/dhcp_core.c -o $(BUILD)/dhcp-core-test
	$(BUILD)/dhcp-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/dhcp_client_test.c kernel/dhcp_core.c -o $(BUILD)/dhcp-client-test
	$(BUILD)/dhcp-client-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/dma_test.c kernel/dma.c -o $(BUILD)/dma-test
	$(BUILD)/dma-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/pci_bar_test.c -o $(BUILD)/pci-bar-test
	$(BUILD)/pci-bar-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/dns_core_test.c kernel/dns_core.c -o $(BUILD)/dns-core-test
	$(BUILD)/dns-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_probe_test.c kernel/net_probe_core.c kernel/dns_core.c -o $(BUILD)/net-probe-test
	$(BUILD)/net-probe-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/audio_probe_test.c kernel/audio_probe_core.c -o $(BUILD)/audio-probe-test
	$(BUILD)/audio-probe-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/driver_probe_test.c kernel/driver_probe_core.c -o $(BUILD)/driver-probe-test
	$(BUILD)/driver-probe-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/thermal_core_test.c kernel/thermal_core.c -o $(BUILD)/thermal-core-test
	$(BUILD)/thermal-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/wifi_core_test.c kernel/wifi_core.c -o $(BUILD)/wifi-core-test
	$(BUILD)/wifi-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/controller_core_test.c kernel/controller_core.c -o $(BUILD)/controller-core-test
	$(BUILD)/controller-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/g560_measure_core_test.c kernel/g560_measure_core.c -o $(BUILD)/g560-measure-core-test
	$(BUILD)/g560-measure-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_l2_test.c kernel/net_l2.c -o $(BUILD)/net-l2-test
	$(BUILD)/net-l2-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_arp_test.c kernel/net_arp.c kernel/net_l2.c -o $(BUILD)/net-arp-test
	$(BUILD)/net-arp-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_ipv6_test.c kernel/net_ipv6.c -o $(BUILD)/net-ipv6-test
	$(BUILD)/net-ipv6-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_icmp_test.c kernel/net_icmp.c -o $(BUILD)/net-icmp-test
	$(BUILD)/net-icmp-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_conntrack_test.c kernel/net_conntrack.c -o $(BUILD)/net-conntrack-test
	$(BUILD)/net-conntrack-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/resource_core_test.c kernel/resource_core.c -o $(BUILD)/resource-core-test
	$(BUILD)/resource-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/scancode_core_test.c kernel/scancode_core.c -o $(BUILD)/scancode-core-test
	$(BUILD)/scancode-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/mouse_core_test.c kernel/mouse_core.c -o $(BUILD)/mouse-core-test
	$(BUILD)/mouse-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/netif_test.c kernel/netif.c kernel/net_l2.c -o $(BUILD)/netif-test
	$(BUILD)/netif-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_stack_test.c kernel/net_stack.c kernel/net_icmp.c kernel/netif.c kernel/net_l2.c kernel/net_core.c kernel/firewall.c kernel/net_ipv6.c kernel/net_transport.c kernel/net_socket.c kernel/sandbox.c -o $(BUILD)/net-stack-test
	$(BUILD)/net-stack-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_stack_tx_test.c kernel/net_stack.c kernel/net_icmp.c kernel/netif.c kernel/net_l2.c kernel/net_core.c kernel/firewall.c kernel/net_ipv6.c kernel/net_transport.c kernel/sandbox.c -o $(BUILD)/net-stack-tx-test
	$(BUILD)/net-stack-tx-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/net_socket_test.c kernel/net_socket.c -o $(BUILD)/net-socket-test
	$(BUILD)/net-socket-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/crypto_test.c kernel/crypto.c -o $(BUILD)/crypto-core-test
	$(BUILD)/crypto-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/power_core_test.c kernel/power_core.c -o $(BUILD)/power-core-test
	$(BUILD)/power-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/elf_dynamic_test.c kernel/elf_dynamic.c -o $(BUILD)/elf-dynamic-test
	$(BUILD)/elf-dynamic-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/verify_core_test.c kernel/verify_core.c -o $(BUILD)/verify-core-test
	$(BUILD)/verify-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/random_core_test.c kernel/random_core.c kernel/crypto.c kernel/verify_core.c -o $(BUILD)/random-core-test
	$(BUILD)/random-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel -DZEROOS_HOST_TEST tests/net_socket_bridge_test.c kernel/net_socket_bridge.c kernel/net_socket.c kernel/net_stack.c kernel/net_icmp.c kernel/netif.c kernel/net_l2.c kernel/net_core.c kernel/firewall.c kernel/net_ipv6.c kernel/net_transport.c kernel/sandbox.c -o $(BUILD)/net-socket-bridge-test
	$(BUILD)/net-socket-bridge-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/access_core_test.c kernel/access_core.c kernel/verify_core.c -o $(BUILD)/access-core-test
	$(BUILD)/access-core-test
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel -Iuserspace/include tests/access_kernel_policy_test.c kernel/access.c kernel/access_core.c kernel/verify_core.c -o $(BUILD)/access-kernel-policy-test
	$(BUILD)/access-kernel-policy-test

# Section AF: reboot/shutdown active-work quiesce core + live-path evidence.
shutdown-activity-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/shutdown_activity_test.c kernel/shutdown_core.c -o $(BUILD)/shutdown-activity-test
	$(BUILD)/shutdown-activity-test

block-op-stats-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/block_op_stats_test.c -o $(BUILD)/block-op-stats-test
	$(BUILD)/block-op-stats-test

block-health-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/block_health_test.c -o $(BUILD)/block-health-test
	$(BUILD)/block-health-test

# Lock policy core + runtime tracker (Section D). ZEROOS_HOST_TEST replaces
# sync.c's privileged CLI/STI and port-I/O diagnostics with inert host stubs.
lock-core-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel -DZEROOS_HOST_TEST tests/lock_core_test.c kernel/sync.c -o $(BUILD)/lock-core-test
	$(BUILD)/lock-core-test

# Deferred reclamation core (Section E). Pure: no kernel services linked.
deferred-work-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/deferred_work_test.c kernel/deferred_work.c -o $(BUILD)/deferred-work-test
	$(BUILD)/deferred-work-test

# Syscall ABI policy core (Section F): public header shapes + flag/version
# handshake rules. Pure, compiled against the same public header Ring 3 uses.
abi-policy-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel -Iuserspace/include tests/abi_policy_test.c kernel/abi_policy.c -o $(BUILD)/abi-policy-test
	$(BUILD)/abi-policy-test

# Per-process resource accounting core (Section G). Pure: no kernel services.
proc-accounting-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/proc_accounting_test.c kernel/proc_accounting.c -o $(BUILD)/proc-accounting-test
	$(BUILD)/proc-accounting-test

# IPC state-machine fuzz test (Section K): compiles the real kernel/ipc.c
# against minimal service stubs and drives 20k randomized operations with
# ipc_debug_validate() after every one.
ipc-fuzz-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel -Iuserspace/include tests/ipc_fuzz_test.c kernel/ipc.c -o $(BUILD)/ipc-fuzz-test
	$(BUILD)/ipc-fuzz-test

# Stage 3 storage stack and shared kernel infrastructure. These objects use
# compiler-generated dependency files so header changes rebuild dependants.
STORAGE_SRCS := $(wildcard kernel/storage/*.c)
STORAGE_OBJS := $(patsubst kernel/storage/%.c,$(BUILD)/storage/%.o,$(STORAGE_SRCS))
kstring-test: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel tests/kstring_test.c kernel/kstring.c -o $(BUILD)/kstring-test
	$(BUILD)/kstring-test

INFRA_OBJS := $(BUILD)/ksync.o $(BUILD)/crc.o $(BUILD)/kstring.o $(BUILD)/pci.o $(BUILD)/sandbox.o
PROBE_OBJ := $(BUILD)/storage_probe_image.o
SESSION_OBJ := $(BUILD)/session_probe_image.o
ELF_DYN_OBJ := $(BUILD)/elf_dyn_probe_image.o
EXTRA_OBJS := $(STORAGE_OBJS) $(INFRA_OBJS) $(PROBE_OBJ) $(SESSION_OBJ) $(ELF_DYN_OBJ)

$(BUILD)/storage:
	mkdir -p $(BUILD)/storage

$(BUILD)/storage/%.o: kernel/storage/%.c | $(BUILD)/storage
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

# Compiler-generated dependency files. Including them is what makes a new
# #include rebuild its dependants; without this every header set is maintained
# by hand and a missed entry silently links stale objects.
-include $(wildcard $(BUILD)/*.d) $(wildcard $(BUILD)/storage/*.d)

# Stage 5 Ring-3 session/shell process: desktop display/compositor/input
# modules linked freestanding and embedded into the kernel image.
#
# Build provenance, recorded inside the kernel image AND rendered on screen by
# the session. A released binary that does not name the revision it was built
# from cannot be tied back to source - and a boot that only reports over serial
# cannot be identified by the person looking at the panel. Defined here rather
# than next to build_info.c because SESSION_CFLAGS uses ':=' and expands
# immediately.
BUILD_REVISION := $(shell git -C . rev-parse --short HEAD 2>/dev/null || echo unknown)
BUILD_DIRTY := $(shell test -n "$$(git -C . status --porcelain 2>/dev/null)" && echo -dirty || echo "")
SESSION_CFLAGS := -std=c11 -m64 -ffreestanding -fno-builtin -fno-stack-protector \
	-fno-pic -fno-pie -nostdlib -mno-red-zone -mgeneral-regs-only -mcmodel=large \
	-Wall -Wextra -Werror -O2 -Iuserspace/include -Iuserspace/desktop/include -Ikernel \
	-DSESSION_BUILD_REVISION='"$(BUILD_REVISION)$(BUILD_DIRTY)"'
SESSION_DESKTOP_SRCS := userspace/desktop/src/common.c \
	userspace/desktop/src/theme.c userspace/desktop/src/draw.c \
	userspace/desktop/src/font.c userspace/desktop/src/font_atlas_data.c \
	userspace/desktop/src/paint.c \
	userspace/desktop/src/window.c userspace/desktop/src/compositor.c \
	userspace/desktop/src/input.c userspace/desktop/src/display.c \
	userspace/desktop/src/metrics.c userspace/desktop/src/ai_safety.c \
	userspace/desktop/src/ai.c userspace/desktop/src/automation.c \
	userspace/desktop/src/ux.c userspace/desktop/src/budgets.c \
	userspace/desktop/src/reliability.c userspace/desktop/src/notify.c \
	userspace/desktop/src/search.c userspace/desktop/src/pkg_policy.c \
	userspace/desktop/src/browser_policy.c \
	userspace/desktop/src/sandbox.c userspace/desktop/src/url.c \
	userspace/desktop/src/runtime_policy.c \
	userspace/desktop/src/gaming_policy.c \
	userspace/desktop/src/privacy_policy.c \
	userspace/desktop/src/portability.c \
	userspace/desktop/src/observability.c \
	userspace/desktop/src/testmeta.c \
	userspace/desktop/src/invariants.c \
	userspace/desktop/src/docledger.c \
	userspace/desktop/src/release_trust.c \
	userspace/desktop/src/installer.c \
	userspace/desktop/src/crashreport.c \
	userspace/desktop/src/timepolicy.c \
	userspace/desktop/src/bootpolicy.c \
	userspace/desktop/src/cpupolicy.c
SESSION_DESKTOP_OBJS := $(patsubst userspace/desktop/src/%.c,$(BUILD)/session_desktop_%.o,$(SESSION_DESKTOP_SRCS))
SESSION_DEPS := userspace/session/session.c userspace/session/session_start.S \
	userspace/include/zeroos/font8x8.h \
	userspace/session/session.ld userspace/include/zeroos/syscall.h \
	$(wildcard userspace/desktop/include/zeroos/desktop/*.h) \
	$(SESSION_DESKTOP_SRCS)
$(BUILD)/session_probe.elf: $(SESSION_DEPS) | $(BUILD)
	$(CC) $(SESSION_CFLAGS) -c userspace/session/session_start.S -o $(BUILD)/session_start.o
	$(CC) $(SESSION_CFLAGS) -c userspace/session/session.c -o $(BUILD)/session_probe_user.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/common.c -o $(BUILD)/session_desktop_common.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/theme.c -o $(BUILD)/session_desktop_theme.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/draw.c -o $(BUILD)/session_desktop_draw.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/font.c -o $(BUILD)/session_desktop_font.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/font_atlas_data.c -o $(BUILD)/session_desktop_font_atlas_data.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/paint.c -o $(BUILD)/session_desktop_paint.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/window.c -o $(BUILD)/session_desktop_window.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/compositor.c -o $(BUILD)/session_desktop_compositor.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/input.c -o $(BUILD)/session_desktop_input.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/ux.c -o $(BUILD)/session_desktop_ux.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/budgets.c -o $(BUILD)/session_desktop_budgets.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/reliability.c -o $(BUILD)/session_desktop_reliability.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/notify.c -o $(BUILD)/session_desktop_notify.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/search.c -o $(BUILD)/session_desktop_search.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/pkg_policy.c -o $(BUILD)/session_desktop_pkg_policy.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/browser_policy.c -o $(BUILD)/session_desktop_browser_policy.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/display.c -o $(BUILD)/session_desktop_display.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/metrics.c -o $(BUILD)/session_desktop_metrics.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/ai_safety.c -o $(BUILD)/session_desktop_ai_safety.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/ai.c -o $(BUILD)/session_desktop_ai.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/automation.c -o $(BUILD)/session_desktop_automation.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/sandbox.c -o $(BUILD)/session_desktop_sandbox.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/url.c -o $(BUILD)/session_desktop_url.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/runtime_policy.c -o $(BUILD)/session_desktop_runtime_policy.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/gaming_policy.c -o $(BUILD)/session_desktop_gaming_policy.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/privacy_policy.c -o $(BUILD)/session_desktop_privacy_policy.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/portability.c -o $(BUILD)/session_desktop_portability.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/observability.c -o $(BUILD)/session_desktop_observability.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/testmeta.c -o $(BUILD)/session_desktop_testmeta.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/invariants.c -o $(BUILD)/session_desktop_invariants.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/docledger.c -o $(BUILD)/session_desktop_docledger.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/release_trust.c -o $(BUILD)/session_desktop_release_trust.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/installer.c -o $(BUILD)/session_desktop_installer.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/crashreport.c -o $(BUILD)/session_desktop_crashreport.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/timepolicy.c -o $(BUILD)/session_desktop_timepolicy.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/bootpolicy.c -o $(BUILD)/session_desktop_bootpolicy.o
	$(CC) $(SESSION_CFLAGS) -c userspace/desktop/src/cpupolicy.c -o $(BUILD)/session_desktop_cpupolicy.o
	$(LD) -m elf_x86_64 -T userspace/session/session.ld -nostdlib -o $@ \
		$(BUILD)/session_start.o $(BUILD)/session_probe_user.o $(SESSION_DESKTOP_OBJS)

$(BUILD)/session_probe_image.o: kernel/session_probe_image.S $(BUILD)/session_probe.elf | $(BUILD)
	$(AS) $(ASFLAGS) -DPROBE_PATH='"$(BUILD)/session_probe.elf"' -c $< -o $@

# Freestanding Ring-3 storage probe (C), embedded into the kernel image.
PROBE_CFLAGS := -std=c11 -m64 -ffreestanding -fno-builtin -fno-stack-protector \
	-fno-pic -fno-pie -nostdlib -mno-red-zone -mcmodel=large \
	-Wall -Wextra -Werror -O2 -Iuserspace/include -Iuserspace/storage
$(BUILD)/storage_probe.elf: userspace/storage/probe.c userspace/storage/probe_start.S userspace/storage/probe.ld userspace/include/zeroos/syscall.h userspace/include/zeroos/storage.h | $(BUILD)
	$(CC) $(PROBE_CFLAGS) -c userspace/storage/probe_start.S -o $(BUILD)/storage_probe_start.o
	$(CC) $(PROBE_CFLAGS) -c userspace/storage/probe.c -o $(BUILD)/storage_probe.o
	$(LD) -m elf_x86_64 -T userspace/storage/probe.ld -nostdlib -o $@ \
		$(BUILD)/storage_probe_start.o $(BUILD)/storage_probe.o

$(BUILD)/storage_probe_image.o: kernel/storage_probe_image.S $(BUILD)/storage_probe.elf | $(BUILD)
	$(AS) $(ASFLAGS) -DPROBE_PATH='"$(BUILD)/storage_probe.elf"' -c $< -o $@

# Stage 2 dynamic-executable probe pair: a shared object (ET_DYN with a
# SONAME) and a PIE executable linked against it with the policy PT_INTERP.
# Both are embedded in the kernel image; kernel/elf_dynload.c maps them,
# resolves the PLT relocation eagerly and runs the probe in Ring 3.
ELF_DYN_PROBE_CFLAGS := -std=c11 -m64 -ffreestanding -fno-builtin \
	-fno-stack-protector -fno-pic -fno-pie -nostdlib -mno-red-zone \
	-mgeneral-regs-only -mcmodel=large -Wall -Wextra -Werror -O2 -Iuserspace/include
ELF_DYN_PIE_CFLAGS := -std=c11 -m64 -ffreestanding -fno-builtin \
	-fno-stack-protector -fPIE -fpie -nostdlib -mno-red-zone \
	-mgeneral-regs-only -mcmodel=small -Wall -Wextra -Werror -O2 -Iuserspace/include
$(BUILD)/libzero.so.1: userspace/elfprobe/lib.c userspace/elfprobe/lib.ld | $(BUILD)
	$(CC) $(ELF_DYN_PROBE_CFLAGS) -fPIC -c userspace/elfprobe/lib.c -o $(BUILD)/libzero.o
	$(LD) -m elf_x86_64 -shared -T userspace/elfprobe/lib.ld \
		-soname libzero.so.1 -o $@ $(BUILD)/libzero.o
$(BUILD)/elf_dyn_probe.elf: userspace/elfprobe/probe.c userspace/elfprobe/probe_start.S userspace/elfprobe/probe.ld userspace/include/zeroos/syscall.h userspace/include/zeroos/dynprobe.h $(BUILD)/libzero.so.1 | $(BUILD)
	$(CC) $(ELF_DYN_PIE_CFLAGS) -c userspace/elfprobe/probe.c -o $(BUILD)/elf_dyn_probe.o
	$(CC) $(ELF_DYN_PIE_CFLAGS) -c userspace/elfprobe/probe_start.S -o $(BUILD)/elf_dyn_probe_start.o
	$(LD) -m elf_x86_64 -pie --dynamic-linker /zeroos/loader \
		-T userspace/elfprobe/probe.ld -o $@ \
		$(BUILD)/elf_dyn_probe_start.o $(BUILD)/elf_dyn_probe.o $(BUILD)/libzero.so.1
$(BUILD)/elf_dyn_probe_image.o: kernel/elf_dyn_probe_image.S $(BUILD)/elf_dyn_probe.elf $(BUILD)/libzero.so.1 | $(BUILD)
	$(AS) $(ASFLAGS) -DELF_DYN_PROBE_MAIN='"$(BUILD)/elf_dyn_probe.elf"' \
		-DELF_DYN_PROBE_LIB='"$(BUILD)/libzero.so.1"' -c $< -o $@

# One rule builds every kernel C object, with compiler-generated dependency
# files. It replaces 28 hand-written rules that each listed their headers by
# hand - a new #include did not rebuild the object, so a header change could
# silently link a stale object into the kernel.
# session_launch.o is built from kernel/session.c: the target name differs from
# the source name, so the pattern rule below cannot produce it.
$(BUILD)/session_launch.o: kernel/session.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c kernel/session.c -o $@

$(BUILD)/%.o: kernel/%.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -Ikernel -c $< -o $@

TOOLCHAIN_ID := $(shell $(CC) -dumpmachine 2>/dev/null || echo unknown)

$(BUILD)/build_info.c: | $(BUILD)
	@{ \
	  echo '/* Generated by the Makefile. Do not edit. */'; \
	  echo 'const char zeroos_build_revision[] = "$(BUILD_REVISION)$(BUILD_DIRTY)";'; \
	  echo 'const char zeroos_build_toolchain[] = "$(CC) $(TOOLCHAIN_ID) $(LD)";'; \
	  echo 'const char zeroos_build_cflags[] = "$(CFLAGS)";'; \
	} > $@.tmp
	@if cmp -s $@.tmp $@ 2>/dev/null; then rm -f $@.tmp; else mv $@.tmp $@; fi

BUILD_INFO_OBJ := $(BUILD)/build_info.o

KERNEL_OBJS := $(BUILD_INFO_OBJ) $(BUILD)/session_launch.o $(BUILD)/boot.o $(BUILD)/isr.o $(BUILD)/context.o $(BUILD)/ap_trampoline.o $(BUILD)/user_entry.o $(BUILD)/kernel.o $(BUILD)/power.o $(BUILD)/cpu.o $(BUILD)/fpu.o $(BUILD)/apic.o $(BUILD)/smp.o $(BUILD)/acpi.o $(BUILD)/interrupts.o $(BUILD)/syscall.o $(BUILD)/ipc.o $(BUILD)/shmem.o $(BUILD)/access.o $(BUILD)/shutdown.o $(BUILD)/shutdown_core.o $(BUILD)/fb.o $(BUILD)/input.o $(BUILD)/elf.o $(BUILD)/elf_dynload.o $(BUILD)/exec.o $(BUILD)/user.o $(BUILD)/pic.o $(BUILD)/timer.o $(BUILD)/sync.o $(BUILD)/deferred_work.o $(BUILD)/deferred_reclaim.o $(BUILD)/abi_policy.o $(BUILD)/proc_accounting.o $(BUILD)/memory.o $(BUILD)/gdt.o $(BUILD)/vmm.o $(BUILD)/tlb.o $(BUILD)/task.o $(BUILD)/wait.o $(BUILD)/scheduler.o $(BUILD)/thread.o $(BUILD)/process.o $(BUILD)/scheduler_stress.o $(BUILD)/scheduler_race_stress.o $(BUILD)/recovery_boot_core.o $(BUILD)/recovery_boot.o $(EXTRA_OBJS) $(BUILD)/audio_ac97.o $(BUILD)/driver_probe.o $(BUILD)/thermal.o $(BUILD)/thermal_sensor.o $(BUILD)/thermal_probe.o $(BUILD)/wifi_probe.o $(BUILD)/wifi_detect.o $(BUILD)/controller_probe.o $(BUILD)/g560_measure_probe.o $(BUILD)/g560_measure_core.o $(HARDWARE_CORE_OBJS)
$(KERNEL): $(KERNEL_OBJS) kernel/linker.ld
	$(LD) $(LDFLAGS) -o $@ $(KERNEL_OBJS)
	@$(MAKE) --no-print-directory kernel-simd-check verify-multiboot2

# A function-level whitelist allows only the audited task FXSAVE64 boundary
# (plus the explicit scheduler self-test probe) while rejecting accidental
# compiler-generated x87/MMX/SSE/AVX elsewhere in kernel text.
kernel-simd-check:
	@test -f $(KERNEL) || { echo "kernel-simd-check: $(KERNEL) missing"; exit 1; }
	python3 tools/check_kernel_fp.py $(KERNEL)

# ---------------------------------------------------------------------------
# Compile-flag fingerprint.
#
# `make check` adds -DZEROOS_BOOT_CERTIFICATION through a target-specific
# variable. Make keys rebuilds on timestamps only, so without this the
# certification objects stay in $(BUILD) and the next plain `make iso` links
# them straight into an image that is labelled production but exits after the
# finite session probes instead of staying interactive. Verified before the
# fix: build/session_launch.o still contained the certification-only string
# "session did not finish" after a certification-free `make iso`.
#
# The recipe rewrites the fingerprint only when the flags actually change, so
# a normal rebuild is untouched; switching between flavours rebuilds once.
FLAGS_FILE := $(BUILD)/.compile-flags

# Two targets on purpose. A plain file target whose only prerequisite is
# order-only is treated as up to date, so its comparison recipe never runs and
# a flag change is missed. The phony probe always runs the comparison but only
# rewrites the real file when the flags actually differ, so dependants are
# rebuilt exactly when the flavour changes and never otherwise.
.PHONY: flags-probe
flags-probe: | $(BUILD)
	@printf 'CFLAGS=%s\nSESSION_CFLAGS=%s\nPROBE_CFLAGS=%s\n' \
		'$(CFLAGS)' '$(SESSION_CFLAGS)' '$(PROBE_CFLAGS)' > $(FLAGS_FILE).tmp
	@if cmp -s $(FLAGS_FILE).tmp $(FLAGS_FILE) 2>/dev/null; then \
		rm -f $(FLAGS_FILE).tmp; \
	else \
		mv $(FLAGS_FILE).tmp $(FLAGS_FILE); \
		echo "compile flags changed - rebuilding objects"; \
	fi

$(FLAGS_FILE): flags-probe ; @:

# Everything compiled with $(CFLAGS), $(SESSION_CFLAGS) or $(PROBE_CFLAGS)
# depends on the fingerprint. The two probe ELFs are listed rather than their
# objects: those .o files are produced inside the probe recipes and have no
# rules of their own, so declaring them as prerequisites does nothing. Listing
# the ELF targets makes the whole recipe re-run, which is what recompiles the
# embedded Ring-3 session under the current SESSION_CFLAGS.

$(KERNEL_OBJS) $(BUILD)/session_probe.elf $(BUILD)/storage_probe.elf: $(FLAGS_FILE)

# ISO images.
#
# A release ISO is only useful if firmware can boot it, so the writer refuses
# to emit an image with no boot path. grub-mkrescue is the supported route: it
# supplies the GRUB El Torito boot image that a multiboot2 kernel needs. The
# previous xorriso branch (`xorriso -as mkisofs -R -J`) and the old
# tools/build_iso.py both produced images that tooling accepted and firmware
# could not boot - no El Torito boot record at all, and in the script's case a
# flattened directory tree, so even a loaded GRUB could not find
# /boot/grub/grub.cfg. Both are gone.
#
# On a host without GRUB, set ZEROOS_ISO_ALLOW_UNBOOTABLE=1 to force a
# data-only image (for ISO-layout testing only); verify-iso then reports it as
# not bootable rather than letting it pass silently.
ISO_UNBOOTABLE_FLAG := $(if $(ZEROOS_ISO_ALLOW_UNBOOTABLE),--no-boot,)
ISO_VERIFY_FLAG := $(if $(ZEROOS_ISO_ALLOW_UNBOOTABLE),--allow-unbootable,)
# Hosts that have grub-mkimage but not grub-mkrescue can point this at the El
# Torito boot image they generated: make ZEROOS_ELTORITO=/path/to/eltorito.img iso
ISO_ELTORITO_FLAG := $(if $(ZEROOS_ELTORITO),--eltorito $(ZEROOS_ELTORITO),)

# Validates the Multiboot2 header of the linked image against the
# specification: magic/architecture/checksum arithmetic, 8-byte alignment,
# containment in a PT_LOAD segment inside the 32 KiB search window, tag list
# termination, and agreement between the framebuffer tag and grub.cfg. A
# header defect is invisible to every host test but fatal at boot.
# Release hygiene: the image must be freestanding (no host libc), must name the
# revision it came from, and must be reproducible from the same inputs.
repro-check: $(KERNEL) release-symbols
	bash tools/check_release_hygiene.sh $(BUILD)

# Release provenance: a deterministic SPDX-2.3-style SBOM over every tracked
# source file plus the host tool versions used to build. Written next to the
# release artifacts so the CI upload and release step can ship it.
sbom:
	python3 tools/sbom.py --output $(BUILD)/zeroos-sbom.json

# Release symbols must correspond exactly to the release binary: the ELF and
# the link map shipped alongside it are cross-checked symbol by symbol.
release-symbols: $(KERNEL)
	@test -f $(KERNEL) -a -f $(BUILD)/zeroos.map || { echo "release-symbols: build $(KERNEL) and its map first"; exit 1; }
	python3 tools/release_symbols.py $(KERNEL) $(BUILD)/zeroos.map

# Offline build proof: with the network namespace restricted to loopback only,
# the tree must still build a byte-identical kernel image from in-tree sources.
# `unshare -rn` needs no root; falls back to a plain rebuild (with a SKIP note)
# on hosts that lack user namespaces.
offline-check: $(KERNEL)
	@netns=""; \
	if unshare -rn true >/dev/null 2>&1; then netns="unshare -rn"; \
	elif sudo -n unshare -n true >/dev/null 2>&1; then netns="sudo -n unshare -n"; fi; \
	if [ -z "$$netns" ]; then \
		echo "offline-check: SKIP (no network-namespace capability on this host)" >&2; \
		exit 0; \
	fi; \
	rm -rf $(BUILD)-offline $(BUILD)-offline-ref && \
	$$netns $(MAKE) --no-print-directory BUILD=$(BUILD)-offline -j$$(nproc) elf >/dev/null && \
	$(MAKE) --no-print-directory BUILD=$(BUILD)-offline-ref -j$$(nproc) elf >/dev/null && \
	cmp -s $(BUILD)-offline/zeroos.elf $(BUILD)-offline-ref/zeroos.elf && \
	echo "offline-check: network-disabled build is byte-identical to the online build"

# Alias kept for the wording used in docs/ZEROOS_MASTER/THIRD_PARTY.md.
network-offline-check: offline-check

# Section 58 of the G560 master prompt: one authoritative completion matrix,
# derived from the built tree rather than written by hand.
#
# The host release gate has not run QEMU. This matrix checks implementation
# linkage and executes its named host suites, but it must not borrow static
# milestone declarations as QEMU evidence. CI runs a stricter, attested matrix
# after its real QEMU boot gate.
# Every host-test binary the matrix inspects must be built first: the matrix
# writes COMPLETION_MATRIX.md, and generating it before its inputs exist
# produces a "host test binary missing" document that differs from the
# post-build one, dirtying the tree after the kernel was compiled (which then
# breaks the QEMU manifest's clean-revision binding). Keep this prerequisite
# list in lockstep with the `host=[...]` entries in tools/completion_matrix.py.
completion-matrix: elf hardware-core-test desktop-check aslr-core-test \
	recovery-boot-core-test \
	abi-policy-test block-health-test deferred-work-test ipc-fuzz-test \
	lock-core-test shutdown-activity-test compat-check
	python3 tools/completion_matrix.py --build-dir $(BUILD) --write \
		--strict Boot=IMPLEMENTED \
		--strict Memory=IMPLEMENTED \
		--strict Process=IMPLEMENTED \
		--strict ELF=IMPLEMENTED \
		--strict Input=TESTED \
		--strict Display=TESTED \
		--strict IPC=IMPLEMENTED \
		--strict Scheduler=IMPLEMENTED

verify-multiboot2:
	@test -f $(KERNEL) || { echo "verify-multiboot2: $(KERNEL) missing"; exit 1; }
	python3 tools/verify_multiboot2.py $(KERNEL) --expect-wxhxb 1024x768x32

# GRUB configuration baked into the image. The recovery gate overrides it
# with grub/grub-recovery.cfg, which selects the `ZEROOS recovery` entry by
# default (the shipped grub.cfg keeps the desktop entry as the default).
GRUB_CFG ?= grub/grub.cfg

iso: $(KERNEL) verify-multiboot2
	rm -rf $(BUILD)/iso
	mkdir -p $(BUILD)/iso/boot/grub
	cp $(KERNEL) $(BUILD)/iso/boot/zeroos.elf
	cp $(GRUB_CFG) $(BUILD)/iso/boot/grub/grub.cfg
	@if command -v grub-mkrescue >/dev/null 2>&1; then \
		grub-mkrescue -o $(ISO) $(BUILD)/iso; \
	else \
		python3 tools/build_iso.py $(ISO) $(BUILD)/iso $(ISO_ELTORITO_FLAG) $(ISO_UNBOOTABLE_FLAG); \
	fi
	@$(MAKE) --no-print-directory verify-iso

# Independent check that the produced image is a structurally bootable ISO 9660
# / El Torito image. Runs the project's own parser and, when pycdlib is
# installed, cross-checks the tree with a third-party implementation.
verify-iso:
	@test -f $(ISO) || { echo "verify-iso: $(ISO) missing - build it first"; exit 1; }
	python3 tools/verify_iso.py $(ISO) $(ISO_VERIFY_FLAG)

# Testing-mode image: the same kernel with ZEROOS_BOOT_CERTIFICATION, so the
# embedded Ring-3 session runs its finite display/compositor/input probes and
# exits instead of blocking on the interactive input wait. Built in its own
# tree so it never overwrites the production image. Boot this one for
# automated/repeatable testing; boot zeroos.iso for the persistent desktop.
TEST_BUILD := $(BUILD)-test
iso-test:
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 BUILD=$(TEST_BUILD) iso
	@echo "iso-test: testing-mode image at $(TEST_BUILD)/zeroos.iso"

# Real boot test: boots the image in QEMU and asserts the guest serial log
# against every milestone in tools/boot_milestones.txt - the same list CI uses.
# This is the only gate that executes kernel code, so it is the only one that
# can catch a kernel which compiles and links but hangs during boot. Requires
# qemu-system-x86_64; pass ZEROOS_SERIAL_LOG=<file> to assert a captured log
# without an emulator.
boot-test:
	@if [ -n "$(ZEROOS_SERIAL_LOG)" ]; then \
		bash tools/boot_test.sh --serial-log $(ZEROOS_SERIAL_LOG); \
	else \
		bash tools/boot_test.sh --build-dir $(BUILD) --iterations 3; \
	fi

run: iso
	qemu-system-x86_64 -cdrom $(ISO) -serial stdio -display none

run-test:
	qemu-system-x86_64 -cdrom $(TEST_BUILD)/zeroos.iso -serial stdio -display none

# ACPI S5 power-off gate image: certification probes plus the
# ZEROOS_TEST_POWER_OFF shutdown trigger. Booted WITHOUT -no-shutdown, so a
# successful SLP_EN write makes QEMU exit instead of being killed by timeout.
POWEROFF_BUILD := $(BUILD)-poweroff
iso-poweroff:
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_POWER_OFF BUILD=$(POWEROFF_BUILD) iso
	@echo "iso-poweroff: ACPI S5 gate image at $(POWEROFF_BUILD)/zeroos.iso"

# ACPI S5 boot test: boots the power-off gate image without -no-shutdown and
# requires QEMU to exit on its own with the S5 plan issued and the storage
# quiesce markers in the serial log. See tools/poweroff_test.sh.
poweroff-test:
	bash tools/poweroff_test.sh --build-dir $(POWEROFF_BUILD)

# Reboot-during-active-work gate image (section AF): certification probes plus
# ZEROOS_TEST_REBOOT_ACTIVE. The kernel monitor arms active I/O, IPC and GPU
# work, runs the ordered shutdown, verifies the abandoned-work report and then
# requests a real platform reset. Booted with -no-reboot so the guest's reset
# request exits QEMU; a timeout fails the gate.
REBOOT_ACTIVE_BUILD := $(BUILD)-reboot-active
iso-reboot-active:
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_REBOOT_ACTIVE BUILD=$(REBOOT_ACTIVE_BUILD) iso
	@echo "iso-reboot-active: reboot-during-active-work gate image at $(REBOOT_ACTIVE_BUILD)/zeroos.iso"

# Reboot-during-active-work boot test. See tools/reboot_active_test.sh.
reboot-active-test:
	bash tools/reboot_active_test.sh --build-dir $(REBOOT_ACTIVE_BUILD)

# Standalone recovery boot gate image: the normal production kernel, baked with
# grub/grub-recovery.cfg so GRUB selects the `ZEROOS recovery` entry. The
# kernel reads `zeroos.recovery=1` from the Multiboot2 command line, skips the
# desktop bring-up entirely and runs the recovery task; the guest powers off
# at the end. Built in its own tree so it never overwrites build/zeroos.iso.
RECOVERY_BUILD := $(BUILD)-recovery
iso-recovery:
	@$(MAKE) --no-print-directory BUILD=$(RECOVERY_BUILD) \
		GRUB_CFG=grub/grub-recovery.cfg iso
	@echo "iso-recovery: standalone recovery gate image at $(RECOVERY_BUILD)/zeroos.iso"

# Standalone recovery boot test. See tools/recovery_boot_test.sh.
recovery-boot-test:
	bash tools/recovery_boot_test.sh --build-dir $(RECOVERY_BUILD)

# Guest network probe gate image (Stage 4): certification kernel plus the
# ZEROOS_TEST_NET_PROBE driver-task probe. After the DHCP lease and ARP
# first hop, the guest sends a DNS query to the user-network resolver and
# a TCP SYN to the host alias and validates both replies. Built in its own
# tree so it never overwrites build/zeroos.iso.
NET_PROBE_BUILD := $(BUILD)-netprobe
iso-net-probe:
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_NET_PROBE BUILD=$(NET_PROBE_BUILD) iso
	@echo "iso-net-probe: guest network probe gate image at $(NET_PROBE_BUILD)/zeroos.iso"

# Guest network probe test. See tools/net_guest_test.sh.
net-probe-test:
	bash tools/net_guest_test.sh --build-dir $(NET_PROBE_BUILD)

# Guest audio probe gate image (Stage 4): certification kernel plus the
# ZEROOS_TEST_AUDIO_PROBE AC97 playback-measurement task. Built in its own
# tree so it never overwrites build/zeroos.iso.
AUDIO_PROBE_BUILD := $(BUILD)-audioprobe
iso-audio-probe:
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_AUDIO_PROBE BUILD=$(AUDIO_PROBE_BUILD) iso
	@echo "iso-audio-probe: guest audio probe gate image at $(AUDIO_PROBE_BUILD)/zeroos.iso"

# Guest audio probe test. See tools/audio_guest_test.sh.
audio-probe-guest-test:
	bash tools/audio_guest_test.sh --build-dir $(AUDIO_PROBE_BUILD)

# Guest driver isolation gate image (Stage 4): certification kernel plus
# the ZEROOS_TEST_DRIVER_ISOLATION supervisor probe. Built in its own tree
# so it never overwrites build/zeroos.iso.
DRIVER_PROBE_BUILD := $(BUILD)-driverprobe
iso-driver-probe:
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_DRIVER_ISOLATION BUILD=$(DRIVER_PROBE_BUILD) iso
	@echo "iso-driver-probe: guest driver isolation gate image at $(DRIVER_PROBE_BUILD)/zeroos.iso"

# Guest driver isolation test. See tools/driver_guest_test.sh.
driver-probe-guest-test:
	bash tools/driver_guest_test.sh --build-dir $(DRIVER_PROBE_BUILD)

# Guest thermal fault-injection gate image (Stage 4): certification kernel
# plus the ZEROOS_TEST_THERMAL_PROBE task. The guest powers ITSELF off on
# the critical injection, so the gate boots without -no-shutdown.
THERMAL_PROBE_BUILD := $(BUILD)-thermalprobe
iso-thermal-probe:
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_THERMAL_PROBE BUILD=$(THERMAL_PROBE_BUILD) iso
	@echo "iso-thermal-probe: guest thermal gate image at $(THERMAL_PROBE_BUILD)/zeroos.iso"

# Guest thermal fault-injection test. See tools/thermal_guest_test.sh.
thermal-probe-guest-test:
	bash tools/thermal_guest_test.sh --build-dir $(THERMAL_PROBE_BUILD)

# Guest Wi-Fi capability gate image (Stage 4): certification kernel plus
# the ZEROOS_TEST_WIFI_PROBE capability-claim task. Built in its own tree
# so it never overwrites build/zeroos.iso.
WIFI_PROBE_BUILD := $(BUILD)-wifiprobe
iso-wifi-probe:
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_WIFI_PROBE BUILD=$(WIFI_PROBE_BUILD) iso
	@echo "iso-wifi-probe: guest wifi capability gate image at $(WIFI_PROBE_BUILD)/zeroos.iso"

# Guest Wi-Fi capability test. See tools/wifi_guest_test.sh.
wifi-probe-guest-test:
	bash tools/wifi_guest_test.sh --build-dir $(WIFI_PROBE_BUILD)

# Guest controller capability gate image (Stage 8): certification kernel plus
# the ZEROOS_TEST_CONTROLLER_PROBE capability-claim task. Built in its own
# tree so it never overwrites build/zeroos.iso.
CONTROLLER_PROBE_BUILD := $(BUILD)-controllerprobe
iso-controller-probe:
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_CONTROLLER_PROBE BUILD=$(CONTROLLER_PROBE_BUILD) iso
	@echo "iso-controller-probe: guest controller capability gate image at $(CONTROLLER_PROBE_BUILD)/zeroos.iso"

# Guest controller capability test. See tools/controller_guest_test.sh.
controller-probe-guest-test:
	bash tools/controller_guest_test.sh --build-dir $(CONTROLLER_PROBE_BUILD)

# Physical G560 measurement gate image: certification kernel plus the
# ZEROOS_TEST_G560_MEASURE_PROBE task. The guest measures boot-to-session
# launch, idle/settled-desktop page counts and zone-0 idle temperatures,
# prints raw counts over serial, then powers ITSELF off, so the gate boots
# without the no-shutdown flag. (On QEMU the thermal line reports gaps:
# no sensor feed exists there or in production yet.)
G560_MEASURE_BUILD := $(BUILD)-g560measure
iso-g560-measure:
	@$(MAKE) --no-print-directory ZEROOS_CERTIFICATION=1 \
		EXTRA_CFLAGS=-DZEROOS_TEST_G560_MEASURE_PROBE BUILD=$(G560_MEASURE_BUILD) iso
	@echo "iso-g560-measure: guest G560 measurement gate image at $(G560_MEASURE_BUILD)/zeroos.iso"

# Guest G560 measurement test. See tools/g560_guest_test.sh.
g560-measure-guest-test:
	bash tools/g560_guest_test.sh --build-dir $(G560_MEASURE_BUILD)

clean:
	rm -rf $(BUILD) $(TEST_BUILD) $(POWEROFF_BUILD) $(REBOOT_ACTIVE_BUILD) \
	       $(RECOVERY_BUILD) $(NET_PROBE_BUILD) $(AUDIO_PROBE_BUILD) $(DRIVER_PROBE_BUILD) $(THERMAL_PROBE_BUILD) $(WIFI_PROBE_BUILD) $(CONTROLLER_PROBE_BUILD) $(G560_MEASURE_BUILD) $(STAGE1_SOAK_BUILD) $(STAGE1_RACE_BUILD)

# ZEROOS_CERTIFICATION=1 builds the finite-probe certification flavour of both
# the kernel and the embedded session. It must be a command-line variable so
# the recursive `make iso-test` sees it while this file is parsed.
ifeq ($(ZEROOS_CERTIFICATION),1)
CFLAGS += -DZEROOS_BOOT_CERTIFICATION
SESSION_CFLAGS += -DZEROOS_BOOT_CERTIFICATION
endif

# ZEROOS_LOCK_DIAGNOSTICS=1 turns on runtime lock-order violation reporting
# outside certification builds (docs/ZEROOS_MASTER/LOCKING.md section 3). The
# tracker is compiled into every build; only the reporting is gated. Boot
# self-tests do not pass reporting on and stay silent in production.
ifeq ($(ZEROOS_LOCK_DIAGNOSTICS),1)
CFLAGS += -DZEROOS_LOCK_DIAGNOSTICS
endif

# UI preview renderer: paints shell screens with the real theme/draw/paint
# stack and writes PNG frames to design/ui/rendered/ (design mockup parity).
ui-render: | $(BUILD)
	@mkdir -p design/ui/rendered
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -Iuserspace/include -I$(DESKTOP_DIR)/include -Ikernel \
		-o $(BUILD)/ui_render tools/ui_render.c \
		$(DESKTOP_DIR)/src/theme.c $(DESKTOP_DIR)/src/draw.c $(DESKTOP_DIR)/src/paint.c \
		$(DESKTOP_DIR)/src/font.c $(DESKTOP_DIR)/src/font_atlas_data.c
	$(BUILD)/ui_render design/ui/rendered
	python3 tools/ppm2png.py design/ui/rendered
	@echo "ui-render: PASS -> design/ui/rendered/"
