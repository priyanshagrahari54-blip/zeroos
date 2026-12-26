#include "types.h"
#include "g560_diag_core.h"
#include "cpu.h"
#include "memory.h"
#include "apic.h"
#include "pci.h"
#include "fb.h"
#include "intel_ironlake.h"
#include "kstring.h"

extern void serial_write_public(const char *text);

/* Called only by the dedicated read-only diagnostic image. It emits a bounded
 * inventory to the framebuffer-mirrored serial console and then the caller
 * halts. No storage controller is initialized and no disk is touched. */
void g560_diagnostic_run(void) {
#ifdef ZEROOS_G560_DIAGNOSTIC
    struct g560_diag_facts facts={0};
    const struct cpu_info *cpu=cpu_info();
    const struct apic_info *apic=apic_info();
    const struct zeroos_display_info *display=fb_display_info();
    const struct intel_ironlake_status *gpu;
    uint32_t findings;
    int gpu_probe;

    serial_write_public("\nZEROOS G560 READ-ONLY HARDWARE DIAGNOSTIC BEGIN\n");
    serial_write_public("ZEROOS: This is a bounded rules audit, not an AI bug-finder.\n");
    if (cpu) {
        klog("ZEROOS-DIAG: CPU family=%u model=%u stepping=%u logical_hint=%u phys_bits=%u virt_bits=%u TSC_Hz=%llu features=%016llx.",
             cpu->family,cpu->model,cpu->stepping,cpu->logical_processors,
             cpu->physical_address_bits,cpu->virtual_address_bits,
             (unsigned long long)cpu->tsc_frequency_hz,
             (unsigned long long)cpu->features);
    }
    klog("ZEROOS-DIAG: RAM managed_total_pages=%llu free_pages=%llu page_bytes=%u (firmware-reserved pages excluded).",
         (unsigned long long)memory_total_pages(),
         (unsigned long long)memory_free_pages(),(unsigned)ZEROOS_PAGE_SIZE);
    if (apic) {
        facts.acpi_madt_valid=apic->acpi_valid;
        klog("ZEROOS-DIAG: ACPI valid=%u processors=%u IOAPICs=%u overrides=%u local_APIC=%u.",
             apic->acpi_valid,apic->acpi_processor_count,
             apic->acpi_ioapic_count,apic->acpi_interrupt_override_count,
             apic->local_apic_present);
    }
    if (display) {
        facts.framebuffer_active=(display->flags&ZEROOS_DISPLAY_FLAG_PRESENT)!=0;
        klog("ZEROOS-DIAG: firmware_framebuffer active=%u width=%u height=%u pitch=%u bpp=%u format=%u bytes=%llu. These are bootloader values, not EDID/native-mode proof.",
             facts.framebuffer_active,display->width,display->height,
             display->pitch,display->bpp,display->format,
             (unsigned long long)display->byte_size);
    }

    if (pci_init()!=0) {
        serial_write_public("ZEROOS-DIAG: PCI scan failed.\n");
    } else {
        facts.pci_functions=pci_device_count();
        klog("ZEROOS-DIAG: PCI read-only scan functions=%u overflow=%u; BAR sizes are deliberately not probed.",
             facts.pci_functions,pci_overflow_count());
        for (uint32_t i=0; i<facts.pci_functions; ++i) {
            const struct pci_device *d=pci_device_at(i);
            if (!d)
                continue;
            if (d->class_code==0x03U)
                ++facts.display_functions;
            if (d->class_code==0x0cU && d->subclass==0x03U)
                ++facts.usb_controllers;
            if (d->class_code==0x02U)
                ++facts.network_controllers;
            if (d->class_code==0x04U && d->subclass==0x01U)
                ++facts.audio_controllers;
            if (d->class_code==0x01U)
                ++facts.storage_controllers;
            if (d->vendor==0x8086U && d->device==0x0046U)
                ++facts.ironlake_matches;
            klog("ZEROOS-DIAG: PCI %02x:%02x.%u id=%04x:%04x sub=%04x:%04x class=%02x:%02x:%02x rev=%02x irq=%u/%u BAR0=%016llx BAR1=%016llx BAR2=%016llx BAR3=%016llx BAR4=%016llx BAR5=%016llx.",
                 d->bus,d->slot,d->function,d->vendor,d->device,
                 d->subsystem_vendor,d->subsystem_device,d->class_code,
                 d->subclass,d->prog_if,d->revision,d->irq_line,d->irq_pin,
                 (unsigned long long)d->bars[0].base,
                 (unsigned long long)d->bars[1].base,
                 (unsigned long long)d->bars[2].base,
                 (unsigned long long)d->bars[3].base,
                 (unsigned long long)d->bars[4].base,
                 (unsigned long long)d->bars[5].base);
        }
        facts.pci_overflow=pci_overflow_count();
    }

    /* The chipset probe reads the active Ironlake pipe/plane/GGTT snapshot.
     * Diagnostic builds suppress its normal vblank-interrupt register writes. */
    gpu_probe=intel_ironlake_probe();
    gpu=intel_ironlake_status();
    facts.ironlake_snapshot_valid=(gpu_probe==1 && gpu && gpu->mmio_mapped);
    if (gpu) {
        klog("ZEROOS-DIAG: Ironlake matched=%u variant=%u MMIO_readable=%u pipeA=%u %ux%u pipeB=%u %ux%u GGTT=%u/%u bytes A_PTE=%u/%u B_PTE=%u/%u.",
             gpu->detected,gpu->supported_variant,gpu->mmio_mapped,
             gpu->pipe_a_enabled,gpu->pipe_a_width,gpu->pipe_a_height,
             gpu->pipe_b_enabled,gpu->pipe_b_width,gpu->pipe_b_height,
             gpu->ggtt_enabled,gpu->ggtt_mapped,gpu->plane_a_gtt_valid_pages,
             gpu->plane_a_gtt_pages,gpu->plane_b_gtt_valid_pages,
             gpu->plane_b_gtt_pages);
    }

    findings=g560_diag_evaluate(&facts);
    klog("ZEROOS-DIAG: bounded_rule_advisor findings=%08x; this is not comprehensive compatibility, bug, or performance certification.",findings);
    if (findings&G560_DIAG_ACPI_UNAVAILABLE)
        serial_write_public("ZEROOS-ADVICE: ACPI MADT unavailable; IRQ topology needs review.\n");
    if (findings&G560_DIAG_FRAMEBUFFER_UNAVAILABLE)
        serial_write_public("ZEROOS-ADVICE: no usable boot framebuffer; graphics hardware remains unverified.\n");
    if (findings&G560_DIAG_TARGET_GPU_ABSENT)
        serial_write_public("ZEROOS-ADVICE: target Intel 8086:0046 was not found; no G560 display-specific claim.\n");
    if (findings&G560_DIAG_GPU_STATE_UNAVAILABLE)
        serial_write_public("ZEROOS-ADVICE: target GPU found but read-only pipe/GGTT snapshot was unavailable.\n");
    if (findings&G560_DIAG_PCI_TABLE_OVERFLOW)
        serial_write_public("ZEROOS-ADVICE: PCI inventory exceeded the fixed table; inventory is incomplete.\n");
    if (findings&G560_DIAG_USB_HCD_GAP)
        serial_write_public("ZEROOS-ADVICE: USB controller(s) detected; ZEROOS USB host-controller/device support is not certified.\n");
    if (findings&G560_DIAG_NETWORK_DRIVER_GAP)
        serial_write_public("ZEROOS-ADVICE: network controller(s) detected; physical NIC operation is not certified by this scan.\n");
    if (findings&G560_DIAG_AUDIO_ENGINE_GAP)
        serial_write_public("ZEROOS-ADVICE: audio controller(s) detected; physical audio playback/capture is not certified.\n");
    if (findings&G560_DIAG_STORAGE_NOT_PROBED)
        serial_write_public("ZEROOS-ADVICE: storage controller(s) listed; disk commands intentionally skipped to protect data.\n");
    serial_write_public("ZEROOS: G560 diagnostic complete. No persistent disk/USB report was written.\n");
#else
    (void)0;
#endif
}
