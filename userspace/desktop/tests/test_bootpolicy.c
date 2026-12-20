/* ZEROOS Boot Chain and Firmware Edge-Case Policy tests (Section B). */
#include <zeroos/desktop/bootpolicy.h>
#include "test_harness.h"

#define BP_EINVAL (-22)
#define BP_ENOENT (-2)
#define BP_EPERM (-3)
#define BP_ENOSPC (-28)

static void test_bp_bios_boot_path(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_EQ(zd_bp_boot_path(&bp), ZD_BP_PATH_NONE);
    ZD_CHECK_EQ(zd_bp_select_boot_path(&bp), BP_ENOENT);
    ZD_CHECK_EQ(zd_bp_set_boot_capabilities(&bp, 0, 0), BP_EINVAL);
    /* BIOS-only firmware boots through the legacy path. */
    ZD_CHECK_OK(zd_bp_set_boot_capabilities(&bp, 1, 0));
    ZD_CHECK_OK(zd_bp_select_boot_path(&bp));
    ZD_CHECK_EQ(zd_bp_boot_path(&bp), ZD_BP_PATH_BIOS);
}

static void test_bp_uefi_boot_path(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    /* A system offering both prefers native UEFI. */
    ZD_CHECK_OK(zd_bp_set_boot_capabilities(&bp, 1, 1));
    ZD_CHECK_OK(zd_bp_select_boot_path(&bp));
    ZD_CHECK_EQ(zd_bp_boot_path(&bp), ZD_BP_PATH_UEFI);
    /* UEFI-only firmware is not a failure. */
    zd_bp_init(&bp);
    ZD_CHECK_OK(zd_bp_set_boot_capabilities(&bp, 0, 1));
    ZD_CHECK_OK(zd_bp_select_boot_path(&bp));
    ZD_CHECK_EQ(zd_bp_boot_path(&bp), ZD_BP_PATH_UEFI);
}

static void test_bp_secure_boot_behavior(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_OK(zd_bp_secure_boot_configure(&bp, 1, 1));
    ZD_CHECK_EQ(bp.secure_boot, 1U);
    ZD_CHECK_EQ(bp.require_signed, 1U);
    /* A signed image from a trusted signer boots under Secure Boot. */
    ZD_CHECK_OK(zd_bp_check_image(&bp, 1, 1));
    /* An unsigned image or an untrusted signer is refused. */
    ZD_CHECK_EQ(zd_bp_check_image(&bp, 0, 0), BP_EPERM);
    ZD_CHECK_EQ(zd_bp_check_image(&bp, 1, 0), BP_EPERM);
    ZD_CHECK_EQ(bp.unsigned_refusals, 2U);
}

static void test_bp_unsigned_image_failure(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    /* With Secure Boot off the require-signed policy can still be on: the
     * failure is explicit and counted, never a silent boot. */
    ZD_CHECK_OK(zd_bp_secure_boot_configure(&bp, 0, 1));
    ZD_CHECK_EQ(zd_bp_check_image(&bp, 0, 0), BP_EPERM);
    ZD_CHECK_EQ(zd_bp_unsigned_refusals(&bp), 1U);
    /* With neither policy an unsigned development image is allowed. */
    ZD_CHECK_OK(zd_bp_secure_boot_configure(&bp, 0, 0));
    ZD_CHECK_OK(zd_bp_check_image(&bp, 0, 0));
}

static void test_bp_unusual_memory_map(void) {
    struct zd_bp bp;
    uint64_t usable = 0, highest = 0;
    zd_bp_init(&bp);
    ZD_CHECK_EQ(zd_bp_memory_map_validate(&bp, &usable, &highest), BP_EINVAL);
    /* Fragmentary map with holes and mixed types validates. */
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0x1000, 0x9F000, ZD_BP_MEM_USABLE));
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0xA0000, 0x60000, ZD_BP_MEM_RESERVED));
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0x100000, 0x3F00000, ZD_BP_MEM_USABLE));
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0x40000000, 0x10000,
                                     ZD_BP_MEM_ACPI_RECLAIM));
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0xFFFF0000, 0x10000,
                                     ZD_BP_MEM_FIRMWARE));
    ZD_CHECK_OK(zd_bp_memory_plan(&bp, 16000000));
    ZD_CHECK_EQ(zd_bp_memory_map_validate(&bp, &usable, &highest), 0);
    ZD_CHECK(usable >= 16000000ULL);
    ZD_CHECK(highest > 0xFFFF0000ULL);
    ZD_CHECK_EQ(bp.stats.memory_checks, 1U);
    /* Overflowing or zero-length ranges are rejected. */
    ZD_CHECK_EQ(zd_bp_memory_map_add(&bp, 0, 0, ZD_BP_MEM_USABLE), BP_EINVAL);
    ZD_CHECK_EQ(zd_bp_memory_map_add(&bp, UINT64_MAX - 4, 16, ZD_BP_MEM_USABLE),
                BP_EINVAL);
    ZD_CHECK_EQ(zd_bp_memory_map_add(&bp, 0x1000, 0x1000, (enum zd_bp_mem_type)9),
                BP_EINVAL);
}

static void test_bp_low_memory_configuration(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0x100000, 4ULL * 1024ULL * 1024ULL,
                                     ZD_BP_MEM_USABLE));
    /* Below the desktop minimum the plan is refused and flagged low memory,
     * while the usable bytes are still recorded for the minimal fallback. */
    ZD_CHECK_EQ(zd_bp_memory_plan(&bp, 2ULL * 1024ULL * 1024ULL), BP_EPERM);
    ZD_CHECK_EQ(zd_bp_is_low_memory(&bp), 1);
    ZD_CHECK(bp.usable_bytes == 4ULL * 1024ULL * 1024ULL);
}

static void test_bp_memory_above_4g(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0x100000, 0x3F000000, ZD_BP_MEM_USABLE));
    /* Two gigabytes of usable RAM live above the 4 GiB boundary. */
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, ZD_BP_ABOVE_4G, 2ULL * 1024ULL *
                                                              1024ULL *
                                                              1024ULL,
                                     ZD_BP_MEM_USABLE));
    ZD_CHECK_OK(zd_bp_memory_plan(&bp, 64ULL * 1024ULL * 1024ULL));
    ZD_CHECK_EQ(zd_bp_above_4g(&bp), 2ULL * 1024ULL * 1024ULL * 1024ULL);
    ZD_CHECK_EQ(zd_bp_is_low_memory(&bp), 0);
}

static void test_bp_large_physical_addresses(void) {
    struct zd_bp bp;
    uint64_t usable = 0, highest = 0;
    zd_bp_init(&bp);
    /* A 46-bit physical address region far above 4 GiB validates and is not
     * truncated to 32 bits. */
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0x3FF000000000ULL,
                                     0x100000000ULL, ZD_BP_MEM_USABLE));
    ZD_CHECK_OK(zd_bp_memory_map_validate(&bp, &usable, &highest));
    ZD_CHECK_EQ(highest, 0x3FF000000000ULL + 0x100000000ULL);
    ZD_CHECK_EQ(usable, 0x100000000ULL);
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0x100000, 64ULL * 1024ULL * 1024ULL,
                                     ZD_BP_MEM_USABLE));
    ZD_CHECK_OK(zd_bp_memory_plan(&bp, 32ULL * 1024ULL * 1024ULL));
    ZD_CHECK(zd_bp_above_4g(&bp) >= 0x100000000ULL);
}

static void test_bp_missing_framebuffer(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_EQ(bp.framebuffer_present, 0U);
    /* No framebuffer is non-fatal: boot falls back to text mode. */
    ZD_CHECK_OK(zd_bp_framebuffer_probe(&bp, 0, 0));
    ZD_CHECK_EQ(bp.framebuffer_present, 0U);
    ZD_CHECK_EQ(zd_bp_in_text_fallback(&bp), 1);
}

static void test_bp_framebuffer_formats(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_EQ(zd_bp_framebuffer_format_supported(0), 0);
    ZD_CHECK_EQ(zd_bp_framebuffer_format_supported(1), 1);
    ZD_CHECK_EQ(zd_bp_framebuffer_format_supported(4), 1);
    ZD_CHECK_EQ(zd_bp_framebuffer_format_supported(5), 0);
    /* Non-primary but supported formats draw normally. */
    ZD_CHECK_OK(zd_bp_framebuffer_probe(&bp, 1, 3));
    ZD_CHECK_EQ(zd_bp_framebuffer_format(&bp), 3U);
    ZD_CHECK_EQ(zd_bp_in_text_fallback(&bp), 0);
    /* An unsupported format falls back to text rather than garbage. */
    ZD_CHECK_OK(zd_bp_framebuffer_probe(&bp, 1, 9));
    ZD_CHECK_EQ(zd_bp_framebuffer_format(&bp), 9U);
    ZD_CHECK_EQ(zd_bp_in_text_fallback(&bp), 1);
    ZD_CHECK_OK(zd_bp_framebuffer_probe(&bp, 1, 2));
    ZD_CHECK_EQ(zd_bp_in_text_fallback(&bp), 0);
}

static void test_bp_missing_malformed_acpi(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_EQ(bp.acpi_valid, 1U);
    /* Missing RSDP is non-fatal: marked invalid and legacy probing recorded. */
    ZD_CHECK_EQ(zd_bp_acpi_probe(&bp, 0, 0, 0), BP_ENOENT);
    ZD_CHECK_EQ(bp.acpi_present, 0U);
    ZD_CHECK_EQ(bp.acpi_valid, 0U);
    ZD_CHECK_EQ(zd_bp_legacy_acpi_probe(&bp), 1);
    /* A bad checksum is treated as malformed ACPI. */
    ZD_CHECK_EQ(zd_bp_acpi_probe(&bp, 1, 0, 10), BP_ENOENT);
    ZD_CHECK_EQ(bp.acpi_valid, 0U);
    /* A good RSDP validates. */
    ZD_CHECK_OK(zd_bp_acpi_probe(&bp, 1, 1, 10));
    ZD_CHECK_EQ(bp.acpi_valid, 1U);
    ZD_CHECK_EQ(bp.stats.acpi_checks, 3U);
}

static void test_bp_apic_x2apic_differences(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    /* x2APIC-capable CPU enables x2APIC. */
    ZD_CHECK_OK(zd_bp_apic_configure(&bp, 1));
    ZD_CHECK_EQ(zd_bp_x2apic_enabled(&bp), 1);
    /* xAPIC-only CPU stays on xAPIC. */
    ZD_CHECK_OK(zd_bp_apic_configure(&bp, 0));
    ZD_CHECK_EQ(zd_bp_x2apic_enabled(&bp), 0);
}

static void test_bp_single_cpu_system(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    /* A single-CPU system is valid with one online CPU and no AP startup. */
    ZD_CHECK_OK(zd_bp_cpu_topology(&bp, 1));
    ZD_CHECK_EQ(zd_bp_online_cpus(&bp), 1U);
    ZD_CHECK_EQ(zd_bp_ap_failures(&bp), 0U);
    ZD_CHECK_EQ(zd_bp_ap_report(&bp, 1, 1), BP_EINVAL); /* no CPU 1 */
    ZD_CHECK_EQ(zd_bp_cpu_topology(&bp, 0), BP_EINVAL);
}

static void test_bp_partial_ap_startup_failure(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_OK(zd_bp_cpu_topology(&bp, 4));
    ZD_CHECK_OK(zd_bp_ap_report(&bp, 1, 1));
    ZD_CHECK_OK(zd_bp_ap_report(&bp, 2, 0)); /* AP failed to start */
    ZD_CHECK_OK(zd_bp_ap_report(&bp, 3, 1));
    /* The boot continues with the CPUs that did come online and counts the
     * partial failure rather than hanging on the missing AP. */
    ZD_CHECK_EQ(zd_bp_online_cpus(&bp), 3U);
    ZD_CHECK_EQ(zd_bp_ap_failures(&bp), 1U);
    ZD_CHECK_EQ(zd_bp_ap_report(&bp, 9, 1), BP_EINVAL);
}

static void test_bp_watchdog_behavior(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_EQ(bp.watchdog_timeout_ms, ZD_BP_WATCHDOG_DEFAULT_MS);
    ZD_CHECK_EQ(zd_bp_watchdog_kick(&bp), 0U); /* not armed yet */
    ZD_CHECK_EQ(zd_bp_watchdog_configure(&bp, 0), BP_EINVAL);
    ZD_CHECK_OK(zd_bp_watchdog_configure(&bp, 5000));
    ZD_CHECK_EQ(bp.watchdog_armed, 1U);
    ZD_CHECK_EQ(zd_bp_watchdog_kick(&bp), 1U);
    ZD_CHECK_EQ(zd_bp_watchdog_kick(&bp), 2U);
}

static void test_bp_boot_timeout_recovery(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_EQ(bp.boot_timeout_ms, ZD_BP_BOOT_TIMEOUT_DEFAULT_MS);
    ZD_CHECK_OK(zd_bp_boot_timeout_check(&bp, 1000));
    ZD_CHECK_EQ(zd_bp_boot_recovery_triggered(&bp), 0);
    /* Reaching the timeout deterministically triggers recovery. */
    ZD_CHECK_EQ(zd_bp_boot_timeout_check(&bp, ZD_BP_BOOT_TIMEOUT_DEFAULT_MS),
                BP_EPERM);
    ZD_CHECK_EQ(zd_bp_boot_recovery_triggered(&bp), 1);
    bp.boot_timeout_ms = 0;
    ZD_CHECK_EQ(zd_bp_boot_timeout_check(&bp, 10), BP_EINVAL);
}

static void test_bp_panic_preserved_across_reboot(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_EQ(zd_bp_panic_available(&bp), 0);
    ZD_CHECK_EQ(zd_bp_panic_record(&bp)[0], 0);
    ZD_CHECK_OK(zd_bp_panic_preserve(&bp, "ZCR-PAGE-FAULT rip=401000", 24));
    ZD_CHECK_EQ(zd_bp_panic_available(&bp), 1);
    ZD_CHECK_EQ(bp.panic_bytes, 24U);
    ZD_CHECK(zd_bp_panic_record(&bp)[0] == 'Z');
    ZD_CHECK_EQ(zd_bp_panic_preserve(&bp, "x", ZD_BP_PANIC_CAP), BP_EINVAL);
    ZD_CHECK_EQ(zd_bp_panic_preserve(&bp, 0, 4), BP_EINVAL);
}

static void test_bp_kernel_no_overlap(void) {
    struct zd_bp bp;
    zd_bp_init(&bp);
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0x100000, 0x1000000, ZD_BP_MEM_USABLE));
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0xA0000, 0x60000, ZD_BP_MEM_RESERVED));
    ZD_CHECK_OK(zd_bp_memory_map_add(&bp, 0xF0000000, 0x100000,
                                     ZD_BP_MEM_FIRMWARE));
    ZD_CHECK_OK(zd_bp_kernel_range(&bp, 0x100000, 0x800000));
    ZD_CHECK_OK(zd_bp_module_add(&bp, 0x900000, 0x200000));
    /* Kernel image clear of firmware regions and modules passes. */
    ZD_CHECK_OK(zd_bp_check_overlaps(&bp));
    ZD_CHECK_EQ(bp.overlap_refusals, 0U);
    /* A kernel image overlapping a module is refused. */
    ZD_CHECK_OK(zd_bp_kernel_range(&bp, 0x880000, 0x100000));
    ZD_CHECK_EQ(zd_bp_check_overlaps(&bp), BP_EPERM);
    ZD_CHECK_EQ(bp.overlap_refusals, 1U);
    /* A kernel image overlapping a firmware region is refused. */
    ZD_CHECK_OK(zd_bp_kernel_range(&bp, 0xEFF00000, 0x2000000));
    ZD_CHECK_EQ(zd_bp_check_overlaps(&bp), BP_EPERM);
    ZD_CHECK_EQ(bp.overlap_refusals, 2U);
    ZD_CHECK_EQ(zd_bp_kernel_range(&bp, 0, 0), BP_EINVAL);
}

void zd_test_bootpolicy_suite(void) {
    ZD_RUN(test_bp_bios_boot_path);
    ZD_RUN(test_bp_uefi_boot_path);
    ZD_RUN(test_bp_secure_boot_behavior);
    ZD_RUN(test_bp_unsigned_image_failure);
    ZD_RUN(test_bp_unusual_memory_map);
    ZD_RUN(test_bp_low_memory_configuration);
    ZD_RUN(test_bp_memory_above_4g);
    ZD_RUN(test_bp_large_physical_addresses);
    ZD_RUN(test_bp_missing_framebuffer);
    ZD_RUN(test_bp_framebuffer_formats);
    ZD_RUN(test_bp_missing_malformed_acpi);
    ZD_RUN(test_bp_apic_x2apic_differences);
    ZD_RUN(test_bp_single_cpu_system);
    ZD_RUN(test_bp_partial_ap_startup_failure);
    ZD_RUN(test_bp_watchdog_behavior);
    ZD_RUN(test_bp_boot_timeout_recovery);
    ZD_RUN(test_bp_panic_preserved_across_reboot);
    ZD_RUN(test_bp_kernel_no_overlap);
}
