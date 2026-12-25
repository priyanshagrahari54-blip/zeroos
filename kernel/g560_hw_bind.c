#include "g560_hw_bind.h"
#include "i915_ironlake_core.h"
#include "st9500325as_core.h"
#include "kstring.h"
#include "pci.h"
#include "zblackbox.h"

static struct g560_hw_state g560_hw;

static inline uint8_t mmio_read8(uint64_t va, uint32_t off) {
    return *(volatile uint8_t *)(va + off);
}

static inline uint16_t mmio_read16(uint64_t va, uint32_t off) {
    return *(volatile uint16_t *)(va + off);
}

static inline uint32_t mmio_read32(uint64_t va, uint32_t off) {
    return *(volatile uint32_t *)(va + off);
}

static void bind_igpu_readonly(const struct pci_device *dev) {
    g560_hw.igpu.present = 1U;
    g560_hw.igpu.bus = dev->bus;
    g560_hw.igpu.slot = dev->slot;
    g560_hw.igpu.func = dev->function;
    g560_hw.igpu.bar0_phys = dev->bars[0].base;
    /* Native Lenovo G560 LVDS panel: 1366x768 @ 60 Hz, 64B-aligned stride. */
    g560_hw.igpu.mode_1366_valid =
        (uint32_t)ilk_mode_valid(1366U, 768U, 60U, (1366U * 4U + 63U) & ~63U);
    klog("ZEROOS: G560 bind iGPU %02x:%02x.%u BAR0=0x%llx (display-invariant read-only, 1366x768=%u).",
         dev->bus, dev->slot, dev->function,
         (unsigned long long)g560_hw.igpu.bar0_phys,
         g560_hw.igpu.mode_1366_valid);
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 1U,
                            ((uint64_t)dev->vendor << 16) | dev->device,
                            g560_hw.igpu.bar0_phys);
}

static void bind_hda(struct pci_device *dev, const struct g560_boot_flags *flags) {
    struct g560_hda_binding *h = &g560_hw.hda;
    if (h->present)
        return;
    h->present = 1U;
    h->bus = dev->bus;
    h->slot = dev->slot;
    h->func = dev->function;
    if (!g560_feature_enabled(flags, G560_FLAG_NO_HDA)) {
        klog("ZEROOS: G560 HDA %02x:%02x.%u skipped by boot flag.",
             dev->bus, dev->slot, dev->function);
        return;
    }
    if (dev->claimed || !pci_device_present(dev))
        return;
    uint64_t va = pci_map_bar(dev, 0U, 0x1000ULL);
    if (!va) {
        klog("ZEROOS: G560 HDA %02x:%02x.%u BAR0 map failed.",
             dev->bus, dev->slot, dev->function);
        return;
    }
    pci_enable_device(dev, 0);
    uint16_t gcap = mmio_read16(va, G560_HDA_REG_GCAP);
    uint32_t gctl = mmio_read32(va, G560_HDA_REG_GCTL);
    uint16_t statests = mmio_read16(va, G560_HDA_REG_STATESTS);
    if (gcap == 0xFFFFU && gctl == 0xFFFFFFFFU) {
        klog("ZEROOS: G560 HDA %02x:%02x.%u returned all-ones (absent).",
             dev->bus, dev->slot, dev->function);
        return;
    }
    h->mmio_va = va;
    h->gcap = gcap;
    h->gctl = gctl;
    h->statests = statests;
    h->codec_count = g560_hda_codec_count(statests);
    (void)hda_corb_init(&h->corb, HDA_CORB_MAX_ENTRIES);
    hda_power_init(&h->power, HDA_DEFAULT_IDLE_D3_MS);
    h->bound = 1U;
    dev->claimed = 1U;
    g560_hw.bound_count++;
    klog("ZEROOS: G560 bind HDA %02x:%02x.%u GCAP=0x%x GCTL=0x%x STATESTS=0x%x codecs=%u d3_ms=%u.",
         dev->bus, dev->slot, dev->function, h->gcap, h->gctl,
         h->statests, h->codec_count, HDA_DEFAULT_IDLE_D3_MS);
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 2U,
                            ((uint64_t)dev->vendor << 16) | dev->device,
                            h->statests);
}

static void ehci_attempt_legsup(struct pci_device *dev,
                                struct g560_ehci_binding *e) {
    uint8_t off = e->eecp_offset;
    for (int guard = 0; off >= 0x40U && guard < 16; ++guard) {
        uint32_t cap = pci_config_read32(dev, off);
        if (cap == 0xFFFFFFFFU)
            break;
        if ((cap & 0xFFU) == G560_EHCI_CAP_LEGACY_ID) {
            e->handoff_attempted = 1U;
            if (ehci_legsup_os_acquired(cap)) {
                e->os_owned = 1U;
                return;
            }
            pci_config_write32(dev, off, ehci_legsup_request_os(cap));
            for (uint32_t i = 0; i < G560_EHCI_HANDOFF_POLLS; ++i) {
                uint32_t cur = pci_config_read32(dev, off);
                if (cur == 0xFFFFFFFFU)
                    break;
                if (ehci_legsup_os_acquired(cur)) {
                    e->os_owned = 1U;
                    return;
                }
            }
            return;
        }
        uint8_t next = (uint8_t)((cap >> 8) & 0xFCU);
        if (next == off)
            break;
        off = next;
    }
}

static void bind_ehci(struct pci_device *dev, const struct g560_boot_flags *flags) {
    if (g560_hw.ehci_count >= 2U)
        return;
    struct g560_ehci_binding *e = &g560_hw.ehci[g560_hw.ehci_count];
    e->present = 1U;
    e->bus = dev->bus;
    e->slot = dev->slot;
    e->func = dev->function;
    if (!g560_feature_enabled(flags, G560_FLAG_NO_EHCI)) {
        klog("ZEROOS: G560 EHCI %02x:%02x.%u skipped by boot flag.",
             dev->bus, dev->slot, dev->function);
        g560_hw.ehci_count++;
        return;
    }
    if (dev->claimed || !pci_device_present(dev)) {
        g560_hw.ehci_count++;
        return;
    }
    uint64_t va = pci_map_bar(dev, 0U, 0x1000ULL);
    if (!va) {
        klog("ZEROOS: G560 EHCI %02x:%02x.%u BAR0 map failed.",
             dev->bus, dev->slot, dev->function);
        g560_hw.ehci_count++;
        return;
    }
    pci_enable_device(dev, 0);
    uint8_t caplen = mmio_read8(va, G560_EHCI_CAP_LENGTH);
    uint32_t hcsparams = mmio_read32(va, G560_EHCI_HCSPARAMS);
    uint32_t hccparams = mmio_read32(va, G560_EHCI_HCCPARAMS);
    if (caplen < 0x10U || caplen > 0x80U || hcsparams == 0xFFFFFFFFU) {
        klog("ZEROOS: G560 EHCI %02x:%02x.%u invalid caplen=0x%x.",
             dev->bus, dev->slot, dev->function, caplen);
        g560_hw.ehci_count++;
        return;
    }
    e->mmio_va = va;
    e->hcsparams = hcsparams;
    e->hccparams = hccparams;
    e->n_ports = g560_ehci_port_count(hcsparams);
    e->eecp_offset = g560_ehci_eecp_offset(hccparams);
    if (e->eecp_offset)
        ehci_attempt_legsup(dev, e);

    uint64_t op_base = va + caplen;
    for (uint8_t p = 0; p < e->n_ports; ++p) {
        uint32_t portsc_off = G560_EHCI_OP_PORTSC_OFF + (uint32_t)p * 4U;
        if ((uint64_t)caplen + portsc_off + 4ULL > 0x1000ULL)
            break;
        uint32_t portsc = mmio_read32(op_base, portsc_off);
        enum ehci_port_route route = ehci_port_classify(portsc);
        if (route == EHCI_ROUTE_EHCI_HS)
            e->hs_ports++;
        else if (route == EHCI_ROUTE_UHCI_COMPANION)
            e->uhci_ports++;
    }
    e->bound = 1U;
    dev->claimed = 1U;
    g560_hw.ehci_count++;
    g560_hw.bound_count++;
    klog("ZEROOS: G560 bind EHCI %02x:%02x.%u ports=%u hs=%u uhci=%u legsup_os=%u.",
         dev->bus, dev->slot, dev->function, e->n_ports, e->hs_ports,
         e->uhci_ports, e->os_owned);
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 3U,
                            ((uint64_t)dev->vendor << 16) | dev->device,
                            ((uint64_t)e->n_ports << 16) | e->os_owned);
}

static void bind_lan(struct pci_device *dev, int is_realtek) {
    struct g560_lan_binding *l = &g560_hw.lan;
    if (l->present)
        return;
    l->present = 1U;
    l->is_realtek = (uint8_t)(is_realtek != 0);
    l->is_atheros = (uint8_t)(is_realtek == 0);
    l->bus = dev->bus;
    l->slot = dev->slot;
    l->func = dev->function;
    if (dev->claimed || !pci_device_present(dev))
        return;

    uint32_t chosen_bar = 6U;
    for (uint32_t b = 0; b < 6U; ++b) {
        if (g560_select_lan_bar_valid(dev->bars[b].size, dev->bars[b].is_io,
                                      dev->bars[b].present)) {
            chosen_bar = b;
            break;
        }
    }
    if (chosen_bar >= 6U) {
        klog("ZEROOS: G560 LAN %02x:%02x.%u has no suitable MMIO BAR.",
             dev->bus, dev->slot, dev->function);
        return;
    }
    uint64_t map_len = dev->bars[chosen_bar].size < 0x1000ULL ?
                       dev->bars[chosen_bar].size : 0x1000ULL;
    uint64_t va = pci_map_bar(dev, chosen_bar, map_len);
    if (!va) {
        klog("ZEROOS: G560 LAN %02x:%02x.%u BAR%u map failed.",
             dev->bus, dev->slot, dev->function, chosen_bar);
        return;
    }
    pci_enable_device(dev, 0);
    l->mmio_va = va;
    if (is_realtek && map_len >= 0x44ULL) {
        l->chip_cmd = mmio_read8(va, G560_RTL_REG_CHIPCMD);
        l->hw_rev = mmio_read32(va, G560_RTL_REG_TXCONFIG);
        if (l->chip_cmd == 0xFFU && l->hw_rev == 0xFFFFFFFFU) {
            klog("ZEROOS: G560 LAN(realtek) %02x:%02x.%u returned all-ones (absent).",
                 dev->bus, dev->slot, dev->function);
            return;
        }
    }
    znapi_init(&l->napi, ZNAPI_DEFAULT_BUDGET, ZNAPI_ENTER_POLL_THRESHOLD);
    zpulsenet_dns_init(&l->dns_cache);
    zshield_dns_init(&l->dns_shield, 1);
    l->bound = 1U;
    dev->claimed = 1U;
    g560_hw.bound_count++;
    klog("ZEROOS: G560 bind LAN(%s) %02x:%02x.%u BAR%u cmd=0x%x rev=0x%x znapi_budget=%u.",
         is_realtek ? "realtek" : "atheros", dev->bus, dev->slot, dev->function,
         chosen_bar, l->chip_cmd, l->hw_rev, l->napi.budget);
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 4U,
                            ((uint64_t)dev->vendor << 16) | dev->device,
                            l->hw_rev);
}

static void bind_wifi_broadcom(struct pci_device *dev) {
    struct g560_wifi_record *w = &g560_hw.wifi;
    if (w->present)
        return;
    w->present = 1U;
    w->bus = dev->bus;
    w->slot = dev->slot;
    w->func = dev->function;
    w->subsys_vendor = pci_config_read16(dev, 0x2CU);
    w->subsys_device = pci_config_read16(dev, 0x2EU);
    int exact = bcm4313_matches_g560_sku(dev->vendor, dev->device,
                                         w->subsys_vendor, w->subsys_device);
    if (dev->bars[0].present && !dev->bars[0].is_io && dev->bars[0].size >= 0x1000ULL) {
        uint64_t va = pci_map_bar(dev, 0U, 0x1000ULL);
        if (va) {
            uint32_t chipid = mmio_read32(va, BCM4313_CC_CHIPID_REG);
            if (chipid != 0xFFFFFFFFU)
                bcm4313_decode_chipid(chipid, &w->chip);
        }
    }
    klog("ZEROOS: G560 Wi-Fi BCM4313 %02x:%02x.%u subsys=%04x:%04x exact=%d chip=0x%x rev=%u (fw-blob pending).",
         dev->bus, dev->slot, dev->function, w->subsys_vendor, w->subsys_device,
         exact, w->chip.chip_id, w->chip.chip_rev);
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x60U,
                            ((uint64_t)w->subsys_vendor << 16) | w->subsys_device,
                            w->chip.chip_id);
}

static void probe_ahci_readonly(struct pci_device *dev) {
    g560_hw.ahci.present = 1U;
    g560_hw.ahci.bus = dev->bus;
    g560_hw.ahci.slot = dev->slot;
    g560_hw.ahci.func = dev->function;
    uint64_t bar5 = dev->bars[5].present && !dev->bars[5].is_io ?
                    dev->bars[5].base : 0ULL;
    uint32_t cap = 0U, ghc = 0U, ports = 0U;
    uint8_t sncq = 0U;
    if (bar5 && dev->bars[5].size >= 0x100ULL && pci_device_present(dev)) {
        uint64_t va = pci_map_bar(dev, 5U, 0x100ULL);
        if (va) {
            cap = mmio_read32(va, 0x00U);   /* AHCI CAP */
            ghc = mmio_read32(va, 0x04U);   /* AHCI GHC */
            ports = mmio_read32(va, 0x0CU); /* AHCI PI (Ports Implemented) */
            if (cap != 0xFFFFFFFFU)
                sncq = (uint8_t)((cap & AHCI_CAP_SNCQ) ? 1U : 0U);
        }
    }
    klog("ZEROOS: G560 AHCI %02x:%02x.%u BAR5=0x%llx cap=0x%x ghc=0x%x ae=%u sncq=%u ports=0x%x (read-only ST9500325AS probe).",
         dev->bus, dev->slot, dev->function, (unsigned long long)bar5,
         cap, ghc, (ghc & AHCI_GHC_AE) ? 1U : 0U, sncq, ports);
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x50U,
                            ((uint64_t)dev->vendor << 16) | dev->device,
                            bar5);
}

int g560_hw_bind_all(const struct g560_boot_flags *flags) {
    if (g560_hw.initialized)
        return (int)g560_hw.bound_count;
    g560_hw = (struct g560_hw_state){0};
    g560_hw.initialized = 1U;

    if (flags && ((flags->mask & G560_FLAG_SAFE_MODE) ||
                  (flags->mask & G560_FLAG_DISABLE_G560))) {
        g560_hw.safe_mode_skipped = 1U;
        klog("ZEROOS: G560 live HW bind skipped (safe_mode/g560=0).");
        return 0;
    }

    uint32_t count = pci_device_count();
    for (uint32_t i = 0; i < count; ++i) {
        struct pci_device *dev = pci_device_at(i);
        if (!dev)
            continue;
        const char *name = 0;
        enum g560_device_role role =
            g560_classify_pci(dev->vendor, dev->device, &name);
        switch (role) {
        case G560_DEV_IGPU_IRONLAKE:
            bind_igpu_readonly(dev);
            break;
        case G560_DEV_AHCI_HM55:
            probe_ahci_readonly(dev);
            break;
        case G560_DEV_HDA_HM55:
            bind_hda(dev, flags);
            break;
        case G560_DEV_EHCI_HM55:
            bind_ehci(dev, flags);
            break;
        case G560_DEV_LAN_REALTEK:
            bind_lan(dev, 1);
            break;
        case G560_DEV_LAN_ATHEROS:
            bind_lan(dev, 0);
            break;
        case G560_DEV_WIFI_BROADCOM:
            bind_wifi_broadcom(dev);
            break;
        default:
            /* Discover USB 1.1 UHCI companion controllers (class 0C.03.00). */
            if (dev->class_code == 0x0CU && dev->subclass == 0x03U &&
                dev->prog_if == 0x00U && g560_hw.uhci_count < 4U) {
                struct g560_uhci_record *u = &g560_hw.uhci[g560_hw.uhci_count++];
                u->bus = dev->bus;
                u->slot = dev->slot;
                u->func = dev->function;
                u->io_base = dev->bars[4].is_io ? (uint32_t)dev->bars[4].base : 0U;
                klog("ZEROOS: G560 UHCI companion %02x:%02x.%u io=0x%x.",
                     u->bus, u->slot, u->func, u->io_base);
            }
            break;
        }
    }

    klog("ZEROOS: G560 live HW bind complete (bound=%u igpu=%u hda=%u ehci=%u uhci=%u lan=%u ahci=%u wifi=%u).",
         g560_hw.bound_count, g560_hw.igpu.present, g560_hw.hda.bound,
         g560_hw.ehci_count, g560_hw.uhci_count, g560_hw.lan.bound,
         g560_hw.ahci.present, g560_hw.wifi.present);
    return (int)g560_hw.bound_count;
}

const struct g560_hw_state *g560_hw_state_get(void) {
    return &g560_hw;
}

struct g560_hw_state *g560_hw_state_mut(void) {
    return &g560_hw;
}

int g560_hw_record_hda_idle_tick(uint64_t now_ms, int stream_active,
                                 uint8_t *new_state_out) {
    if (!g560_hw.hda.bound)
        return 0;
    uint8_t ns = g560_hw.hda.power.current_state;
    int changed = hda_power_tick(&g560_hw.hda.power, stream_active, now_ms, &ns);
    if (changed)
        kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x20U, ns, now_ms);
    if (new_state_out)
        *new_state_out = ns;
    return changed;
}
