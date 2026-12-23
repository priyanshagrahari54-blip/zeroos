#ifndef ZEROOS_G560_DIAG_CORE_H
#define ZEROOS_G560_DIAG_CORE_H

#include "types.h"

/* Tiny, transparent rules engine. This is not an ML model and cannot find
 * arbitrary software bugs; it reports only conditions represented here. */
struct g560_diag_facts {
    uint32_t pci_functions;
    uint32_t pci_overflow;
    uint32_t display_functions;
    uint32_t ironlake_matches;
    uint32_t usb_controllers;
    uint32_t network_controllers;
    uint32_t audio_controllers;
    uint32_t storage_controllers;
    uint8_t acpi_madt_valid;
    uint8_t framebuffer_active;
    uint8_t ironlake_snapshot_valid;
};

enum g560_diag_finding {
    G560_DIAG_ACPI_UNAVAILABLE       = 1U << 0,
    G560_DIAG_FRAMEBUFFER_UNAVAILABLE= 1U << 1,
    G560_DIAG_TARGET_GPU_ABSENT      = 1U << 2,
    G560_DIAG_GPU_STATE_UNAVAILABLE  = 1U << 3,
    G560_DIAG_PCI_TABLE_OVERFLOW     = 1U << 4,
    G560_DIAG_USB_HCD_GAP            = 1U << 5,
    G560_DIAG_NETWORK_DRIVER_GAP     = 1U << 6,
    G560_DIAG_AUDIO_ENGINE_GAP       = 1U << 7,
    G560_DIAG_STORAGE_NOT_PROBED     = 1U << 8
};

static inline uint32_t g560_diag_evaluate(const struct g560_diag_facts *facts) {
    uint32_t findings=0;
    if (!facts)
        return 0xffffffffU;
    if (!facts->acpi_madt_valid)
        findings|=G560_DIAG_ACPI_UNAVAILABLE;
    if (!facts->framebuffer_active)
        findings|=G560_DIAG_FRAMEBUFFER_UNAVAILABLE;
    if (!facts->ironlake_matches)
        findings|=G560_DIAG_TARGET_GPU_ABSENT;
    else if (!facts->ironlake_snapshot_valid)
        findings|=G560_DIAG_GPU_STATE_UNAVAILABLE;
    if (facts->pci_overflow)
        findings|=G560_DIAG_PCI_TABLE_OVERFLOW;
    if (facts->usb_controllers)
        findings|=G560_DIAG_USB_HCD_GAP;
    if (facts->network_controllers)
        findings|=G560_DIAG_NETWORK_DRIVER_GAP;
    if (facts->audio_controllers)
        findings|=G560_DIAG_AUDIO_ENGINE_GAP;
    /* Safe inventory mode intentionally avoids probing or writing disks. */
    if (facts->storage_controllers)
        findings|=G560_DIAG_STORAGE_NOT_PROBED;
    return findings;
}

#endif
