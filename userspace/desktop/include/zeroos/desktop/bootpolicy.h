/* ZEROOS Boot Chain and Firmware Edge-Case Policy (Section B).
 *
 * Closes the BOOT CHAIN / FIRMWARE EDGE CASES gap: boot path selection
 * (BIOS/UEFI), Secure Boot behaviour, unsigned-image failure, unusual memory
 * maps, low-memory configurations, >4 GiB memory, large physical addresses,
 * missing framebuffer, non-primary framebuffer formats, missing/malformed
 * ACPI, APIC/x2APIC capability differences, single-CPU systems, partial AP
 * startup failure, watchdog behaviour, boot timeout/recovery, panic
 * preservation across reboot and kernel-image overlap checks.
 * Freestanding, fixed capacity, no heap.
 * Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_BOOTPOLICY_H
#define ZEROOS_DESKTOP_BOOTPOLICY_H

#include <stdint.h>

#define ZD_BP_MAX_MAP 12
#define ZD_BP_MAX_CPUS 8
#define ZD_BP_MAX_MODULES 8
#define ZD_BP_PANIC_CAP 64
#define ZD_BP_MIN_USABLE_BYTES (16ULL * 1024ULL * 1024ULL)
#define ZD_BP_ABOVE_4G (4ULL * 1024ULL * 1024ULL * 1024ULL)
#define ZD_BP_WATCHDOG_DEFAULT_MS 30000U
#define ZD_BP_BOOT_TIMEOUT_DEFAULT_MS 120000U

enum zd_bp_boot_path {
    ZD_BP_PATH_NONE = 0,
    ZD_BP_PATH_BIOS,
    ZD_BP_PATH_UEFI
};

enum zd_bp_mem_type {
    ZD_BP_MEM_USABLE = 0,
    ZD_BP_MEM_RESERVED,
    ZD_BP_MEM_ACPI_RECLAIM,
    ZD_BP_MEM_FIRMWARE
};

struct zd_bp_region {
    uint64_t base;
    uint64_t length;
    enum zd_bp_mem_type type;
    uint8_t in_use;
};

struct zd_bp_module {
    uint64_t base;
    uint64_t length;
    uint8_t in_use;
};

struct zd_bp {
    enum zd_bp_boot_path boot_path;
    uint32_t bios_supported;
    uint32_t uefi_supported;
    uint32_t secure_boot;
    uint32_t require_signed;
    uint32_t unsigned_refusals;
    struct zd_bp_region map[ZD_BP_MAX_MAP];
    uint32_t map_count;
    uint64_t usable_bytes;
    uint64_t usable_above_4g;
    uint64_t highest_address;
    uint32_t low_memory;
    uint32_t framebuffer_present;
    uint32_t framebuffer_format;
    uint32_t text_mode_fallback;
    uint32_t acpi_present;
    uint32_t acpi_valid;
    uint32_t legacy_acpi_probe;
    uint32_t x2apic_enabled;
    uint32_t cpu_count;
    uint32_t online_cpus;
    uint32_t ap_failures;
    uint32_t watchdog_timeout_ms;
    uint32_t watchdog_kicks;
    uint32_t watchdog_armed;
    uint32_t boot_timeout_ms;
    uint32_t boot_recovery_triggered;
    struct zd_bp_module modules[ZD_BP_MAX_MODULES];
    uint32_t module_count;
    uint64_t kernel_base;
    uint64_t kernel_length;
    uint32_t kernel_set;
    uint32_t overlap_refusals;
    uint8_t panic_valid;
    uint32_t panic_bytes;
    char panic_record[ZD_BP_PANIC_CAP];
    struct {
        uint32_t image_checks;
        uint32_t memory_checks;
        uint32_t acpi_checks;
    } stats;
};

void zd_bp_init(struct zd_bp *bp);

/* boot path (BIOS / UEFI) */
int zd_bp_set_boot_capabilities(struct zd_bp *bp, int bios_supported,
                                int uefi_supported);
int zd_bp_select_boot_path(struct zd_bp *bp);
enum zd_bp_boot_path zd_bp_boot_path(const struct zd_bp *bp);

/* Secure Boot and unsigned images */
int zd_bp_secure_boot_configure(struct zd_bp *bp, int enabled, int require_signed);
int zd_bp_check_image(struct zd_bp *bp, int signed_image, int trusted_signer);
uint32_t zd_bp_unsigned_refusals(const struct zd_bp *bp);

/* memory map and configurations */
int zd_bp_memory_map_add(struct zd_bp *bp, uint64_t base, uint64_t length,
                         enum zd_bp_mem_type type);
int zd_bp_memory_map_validate(const struct zd_bp *bp, uint64_t *usable_bytes,
                              uint64_t *highest_address);
int zd_bp_memory_plan(struct zd_bp *bp, uint64_t required_bytes);
uint64_t zd_bp_above_4g(const struct zd_bp *bp);
int zd_bp_is_low_memory(const struct zd_bp *bp);

/* framebuffer */
int zd_bp_framebuffer_probe(struct zd_bp *bp, int present, uint32_t format);
int zd_bp_framebuffer_format_supported(uint32_t format);
uint32_t zd_bp_framebuffer_format(const struct zd_bp *bp);
int zd_bp_in_text_fallback(const struct zd_bp *bp);

/* ACPI */
int zd_bp_acpi_probe(struct zd_bp *bp, int rsdp_present, int checksum_ok,
                     uint32_t table_count);
int zd_bp_legacy_acpi_probe(const struct zd_bp *bp);

/* APIC / x2APIC */
int zd_bp_apic_configure(struct zd_bp *bp, int x2apic_capable);
int zd_bp_x2apic_enabled(const struct zd_bp *bp);

/* CPU topology / AP startup */
int zd_bp_cpu_topology(struct zd_bp *bp, uint32_t cpu_count);
int zd_bp_ap_report(struct zd_bp *bp, uint32_t cpu_id, int started);
uint32_t zd_bp_online_cpus(const struct zd_bp *bp);
uint32_t zd_bp_ap_failures(const struct zd_bp *bp);

/* watchdog and boot timeout */
int zd_bp_watchdog_configure(struct zd_bp *bp, uint32_t timeout_ms);
uint32_t zd_bp_watchdog_kick(struct zd_bp *bp);
int zd_bp_boot_timeout_check(struct zd_bp *bp, uint32_t elapsed_ms);
int zd_bp_boot_recovery_triggered(const struct zd_bp *bp);

/* kernel overlap */
int zd_bp_kernel_range(struct zd_bp *bp, uint64_t base, uint64_t length);
int zd_bp_module_add(struct zd_bp *bp, uint64_t base, uint64_t length);
int zd_bp_check_overlaps(struct zd_bp *bp);

/* panic preservation across reboot */
int zd_bp_panic_preserve(struct zd_bp *bp, const char *record, uint32_t bytes);
int zd_bp_panic_available(const struct zd_bp *bp);
const char *zd_bp_panic_record(const struct zd_bp *bp);

#endif /* ZEROOS_DESKTOP_BOOTPOLICY_H */
