/* ZEROOS Boot Chain and Firmware Edge-Case Policy (Section B). */
#include <zeroos/desktop/bootpolicy.h>

#define BP_EINVAL (-22)
#define BP_ENOENT (-2)
#define BP_EPERM (-3)
#define BP_EBUSY (-16)
#define BP_ENOSPC (-28)

static void bp_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

void zd_bp_init(struct zd_bp *bp) {
    uint32_t i;
    if (!bp)
        return;
    for (i = 0; i < (uint32_t)sizeof(*bp); ++i)
        ((uint8_t *)bp)[i] = 0;
    bp->watchdog_timeout_ms = ZD_BP_WATCHDOG_DEFAULT_MS;
    bp->boot_timeout_ms = ZD_BP_BOOT_TIMEOUT_DEFAULT_MS;
    bp->acpi_valid = 1U;
    bp->cpu_count = 1U;
    bp->online_cpus = 1U;
    bp->framebuffer_format = 1U; /* primary 32bpp linear format */
}

/* ---- boot path ---- */
int zd_bp_set_boot_capabilities(struct zd_bp *bp, int bios_supported,
                                int uefi_supported) {
    if (!bp)
        return BP_EINVAL;
    if (!bios_supported && !uefi_supported)
        return BP_EINVAL;
    bp->bios_supported = bios_supported ? 1U : 0U;
    bp->uefi_supported = uefi_supported ? 1U : 0U;
    return 0;
}

int zd_bp_select_boot_path(struct zd_bp *bp) {
    if (!bp)
        return BP_EINVAL;
    if (!bp->bios_supported && !bp->uefi_supported)
        return BP_ENOENT;
    /* Prefer native UEFI where offered, otherwise the BIOS/legacy path. */
    bp->boot_path = bp->uefi_supported ? ZD_BP_PATH_UEFI : ZD_BP_PATH_BIOS;
    return 0;
}

enum zd_bp_boot_path zd_bp_boot_path(const struct zd_bp *bp) {
    return bp ? bp->boot_path : ZD_BP_PATH_NONE;
}

/* ---- Secure Boot and unsigned images ---- */
int zd_bp_secure_boot_configure(struct zd_bp *bp, int enabled,
                                int require_signed) {
    if (!bp)
        return BP_EINVAL;
    bp->secure_boot = enabled ? 1U : 0U;
    bp->require_signed = require_signed ? 1U : 0U;
    return 0;
}

int zd_bp_check_image(struct zd_bp *bp, int signed_image, int trusted_signer) {
    if (!bp)
        return BP_EINVAL;
    bp->stats.image_checks++;
    /* Under Secure Boot or a require-signed policy an unsigned image, or one
     * signed by an untrusted signer, is refused rather than booted. */
    if ((bp->secure_boot || bp->require_signed) &&
        (!signed_image || !trusted_signer)) {
        bp->unsigned_refusals++;
        return BP_EPERM;
    }
    if (signed_image && !trusted_signer) {
        bp->unsigned_refusals++;
        return BP_EPERM;
    }
    return 0;
}

uint32_t zd_bp_unsigned_refusals(const struct zd_bp *bp) {
    return bp ? bp->unsigned_refusals : 0U;
}

/* ---- memory map ---- */
int zd_bp_memory_map_add(struct zd_bp *bp, uint64_t base, uint64_t length,
                         enum zd_bp_mem_type type) {
    struct zd_bp_region *r;
    if (!bp || length == 0)
        return BP_EINVAL;
    if (base + length < base)
        return BP_EINVAL; /* overflow */
    if ((int)type < 0 || type > ZD_BP_MEM_FIRMWARE)
        return BP_EINVAL;
    if (bp->map_count >= ZD_BP_MAX_MAP)
        return BP_ENOSPC;
    r = &bp->map[bp->map_count];
    r->base = base;
    r->length = length;
    r->type = type;
    r->in_use = 1;
    bp->map_count++;
    return 0;
}

int zd_bp_memory_map_validate(const struct zd_bp *bp, uint64_t *usable_bytes,
                              uint64_t *highest_address) {
    uint32_t i;
    uint64_t usable = 0, highest = 0;
    if (!bp || bp->map_count == 0)
        return BP_EINVAL;
    for (i = 0; i < bp->map_count; ++i) {
        const struct zd_bp_region *r = &bp->map[i];
        uint64_t end;
        if (!r->in_use || r->length == 0)
            return BP_EINVAL;
        end = r->base + r->length;
        if (end < r->base)
            return BP_EINVAL;
        if (end > highest)
            highest = end;
        if (r->type == ZD_BP_MEM_USABLE) {
            if (usable > UINT64_MAX - r->length)
                return BP_EINVAL;
            usable += r->length;
        }
    }
    if (usable_bytes)
        *usable_bytes = usable;
    if (highest_address)
        *highest_address = highest;
    return 0;
}

int zd_bp_memory_plan(struct zd_bp *bp, uint64_t required_bytes) {
    uint64_t usable = 0, highest = 0, above = 0;
    uint32_t i;
    int rc;
    if (!bp)
        return BP_EINVAL;
    rc = zd_bp_memory_map_validate(bp, &usable, &highest);
    if (rc != 0)
        return rc;
    for (i = 0; i < bp->map_count; ++i) {
        const struct zd_bp_region *r = &bp->map[i];
        if (!r->in_use || r->type != ZD_BP_MEM_USABLE)
            continue;
        if (r->base + r->length > ZD_BP_ABOVE_4G) {
            uint64_t start = r->base < ZD_BP_ABOVE_4G ? ZD_BP_ABOVE_4G
                                                      : r->base;
            above += (r->base + r->length) - start;
        }
    }
    bp->usable_bytes = usable;
    bp->highest_address = highest;
    bp->usable_above_4g = above;
    bp->low_memory = usable < ZD_BP_MIN_USABLE_BYTES ? 1U : 0U;
    if (bp->low_memory) {
        /* Low-memory configurations are refused for a full desktop boot but
         * the plan still records the usable bytes so the shell can fall back
         * to the minimal text recovery image. */
        return BP_EPERM;
    }
    if (usable < required_bytes)
        return BP_EPERM;
    bp->stats.memory_checks++;
    return 0;
}

uint64_t zd_bp_above_4g(const struct zd_bp *bp) {
    return bp ? bp->usable_above_4g : 0ULL;
}

int zd_bp_is_low_memory(const struct zd_bp *bp) {
    return bp ? (int)bp->low_memory : 0;
}

/* ---- framebuffer ---- */
int zd_bp_framebuffer_format_supported(uint32_t format) {
    /* 1 = primary 32bpp linear, 2 = 24bpp packed, 3 = 16bpp RGB565,
     * 4 = 32bpp BGRX (non-primary byte order). */
    return format >= 1U && format <= 4U;
}

int zd_bp_framebuffer_probe(struct zd_bp *bp, int present, uint32_t format) {
    if (!bp)
        return BP_EINVAL;
    if (!present) {
        /* A missing framebuffer is not fatal: the boot falls back to text
         * mode so panic output and the serial console remain available. */
        bp->framebuffer_present = 0;
        bp->text_mode_fallback = 1U;
        return 0;
    }
    if (!zd_bp_framebuffer_format_supported(format)) {
        /* An unsupported non-primary format also falls back to text mode
         * instead of writing garbage to the screen. */
        bp->framebuffer_present = 1U;
        bp->framebuffer_format = format;
        bp->text_mode_fallback = 1U;
        return 0;
    }
    bp->framebuffer_present = 1U;
    bp->framebuffer_format = format;
    bp->text_mode_fallback = 0;
    return 0;
}

uint32_t zd_bp_framebuffer_format(const struct zd_bp *bp) {
    return bp ? bp->framebuffer_format : 0U;
}

int zd_bp_in_text_fallback(const struct zd_bp *bp) {
    return bp ? (int)bp->text_mode_fallback : 0;
}

/* ---- ACPI ---- */
int zd_bp_acpi_probe(struct zd_bp *bp, int rsdp_present, int checksum_ok,
                     uint32_t table_count) {
    if (!bp)
        return BP_EINVAL;
    bp->stats.acpi_checks++;
    bp->legacy_acpi_probe = 1U;
    if (!rsdp_present || !checksum_ok || table_count == 0) {
        /* Missing or malformed ACPI never panics the boot: the platform is
         * marked as having no trustworthy ACPI and the boot continues with
         * legacy probing (PIC/PIT, no ACPI power management). */
        bp->acpi_present = rsdp_present ? 1U : 0U;
        bp->acpi_valid = 0;
        return BP_ENOENT;
    }
    bp->acpi_present = 1U;
    bp->acpi_valid = 1U;
    return 0;
}

int zd_bp_legacy_acpi_probe(const struct zd_bp *bp) {
    return bp ? (int)bp->legacy_acpi_probe : 0;
}

/* ---- APIC / x2APIC ---- */
int zd_bp_apic_configure(struct zd_bp *bp, int x2apic_capable) {
    if (!bp)
        return BP_EINVAL;
    /* x2APIC is used only where the CPU advertises it; otherwise the boot
     * stays on xAPIC. */
    bp->x2apic_enabled = x2apic_capable ? 1U : 0U;
    return 0;
}

int zd_bp_x2apic_enabled(const struct zd_bp *bp) {
    return bp ? (int)bp->x2apic_enabled : 0;
}

/* ---- CPU topology / AP startup ---- */
int zd_bp_cpu_topology(struct zd_bp *bp, uint32_t cpu_count) {
    if (!bp || cpu_count == 0)
        return BP_EINVAL;
    /* A single-CPU system is normal and supported: the topology clamps to
     * one online CPU with no AP startup required. */
    bp->cpu_count = cpu_count;
    bp->online_cpus = 1U;
    bp->ap_failures = 0;
    return 0;
}

int zd_bp_ap_report(struct zd_bp *bp, uint32_t cpu_id, int started) {
    if (!bp || cpu_id == 0 || cpu_id >= bp->cpu_count)
        return BP_EINVAL;
    if (started) {
        if (bp->online_cpus < bp->cpu_count)
            bp->online_cpus++;
    } else {
        /* A partial AP startup failure does not fail the boot: the unstarted
         * AP is marked offline and the system continues with the CPUs that
         * did come online. */
        bp->ap_failures++;
    }
    return 0;
}

uint32_t zd_bp_online_cpus(const struct zd_bp *bp) {
    return bp ? bp->online_cpus : 0U;
}

uint32_t zd_bp_ap_failures(const struct zd_bp *bp) {
    return bp ? bp->ap_failures : 0U;
}

/* ---- watchdog and boot timeout ---- */
int zd_bp_watchdog_configure(struct zd_bp *bp, uint32_t timeout_ms) {
    if (!bp || timeout_ms == 0)
        return BP_EINVAL;
    bp->watchdog_timeout_ms = timeout_ms;
    bp->watchdog_armed = 1U;
    bp->watchdog_kicks = 0;
    return 0;
}

uint32_t zd_bp_watchdog_kick(struct zd_bp *bp) {
    if (!bp || !bp->watchdog_armed)
        return 0;
    bp->watchdog_kicks++;
    return bp->watchdog_kicks;
}

int zd_bp_boot_timeout_check(struct zd_bp *bp, uint32_t elapsed_ms) {
    if (!bp)
        return BP_EINVAL;
    if (bp->boot_timeout_ms == 0)
        return BP_EINVAL;
    if (elapsed_ms >= bp->boot_timeout_ms) {
        /* Boot timeout triggers the deterministic recovery path. */
        bp->boot_recovery_triggered = 1U;
        return BP_EPERM;
    }
    return 0;
}

int zd_bp_boot_recovery_triggered(const struct zd_bp *bp) {
    return bp ? (int)bp->boot_recovery_triggered : 0;
}

/* ---- kernel image overlap ---- */
int zd_bp_kernel_range(struct zd_bp *bp, uint64_t base, uint64_t length) {
    if (!bp || length == 0)
        return BP_EINVAL;
    if (base + length < base)
        return BP_EINVAL;
    bp->kernel_base = base;
    bp->kernel_length = length;
    bp->kernel_set = 1;
    return 0;
}

int zd_bp_module_add(struct zd_bp *bp, uint64_t base, uint64_t length) {
    struct zd_bp_module *m;
    if (!bp || length == 0)
        return BP_EINVAL;
    if (base + length < base)
        return BP_EINVAL;
    if (bp->module_count >= ZD_BP_MAX_MODULES)
        return BP_ENOSPC;
    m = &bp->modules[bp->module_count];
    m->base = base;
    m->length = length;
    m->in_use = 1;
    bp->module_count++;
    return 0;
}

static int bp_ranges_overlap(uint64_t a0, uint64_t a1, uint64_t b0,
                             uint64_t b1) {
    return b0 < a1 && a0 < b1;
}

int zd_bp_check_overlaps(struct zd_bp *bp) {
    uint32_t i;
    uint64_t k0, k1;
    if (!bp || !bp->kernel_set || bp->map_count == 0)
        return BP_EINVAL;
    k0 = bp->kernel_base;
    k1 = bp->kernel_base + bp->kernel_length;
    /* The kernel image must not overlap firmware/reserved regions or any boot
     * module; any overlap is refused and counted (never silently relocated). */
    for (i = 0; i < bp->map_count; ++i) {
        const struct zd_bp_region *r = &bp->map[i];
        if (!r->in_use)
            continue;
        if (r->type == ZD_BP_MEM_RESERVED || r->type == ZD_BP_MEM_FIRMWARE) {
            if (bp_ranges_overlap(k0, k1, r->base, r->base + r->length)) {
                bp->overlap_refusals++;
                return BP_EPERM;
            }
        }
    }
    for (i = 0; i < bp->module_count; ++i) {
        const struct zd_bp_module *m = &bp->modules[i];
        if (!m->in_use)
            continue;
        if (bp_ranges_overlap(k0, k1, m->base, m->base + m->length)) {
            bp->overlap_refusals++;
            return BP_EPERM;
        }
    }
    return 0;
}

/* ---- panic preservation across reboot ---- */
int zd_bp_panic_preserve(struct zd_bp *bp, const char *record, uint32_t bytes) {
    if (!bp || !record || bytes == 0 || bytes >= ZD_BP_PANIC_CAP)
        return BP_EINVAL;
    bp_copy(bp->panic_record, record, bytes + 1);
    bp->panic_record[bytes] = 0;
    bp->panic_bytes = bytes;
    bp->panic_valid = 1;
    return 0;
}

int zd_bp_panic_available(const struct zd_bp *bp) {
    return bp ? (int)bp->panic_valid : 0;
}

const char *zd_bp_panic_record(const struct zd_bp *bp) {
    return (bp && bp->panic_valid) ? bp->panic_record : "";
}
