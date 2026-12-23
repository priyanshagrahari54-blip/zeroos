#ifndef ZEROOS_G560_HW_BIND_H
#define ZEROOS_G560_HW_BIND_H

#include "types.h"
#include "pat_wc.h"
#include "g560_profile.h"
#include "hda_core.h"
#include "ehci_core.h"
#include "net_g560_core.h"
#include "zshield_dns.h"
#include "bcm4313_g560_core.h"

/*
 * Lenovo G560 / Intel HM55 Live PCI/BAR/MMIO Bind Layer.
 *
 * Bridges the pure host-tested silicon logic cores (hda_core, ehci_core,
 * net_g560_core, zshield_dns, i915_ironlake_core) to enumerated PCI devices
 * through pci_map_bar() (strictly UC+NX MMIO) with bounded register probes:
 *
 *  - Display invariant: Ironlake (class 03h) is NEVER BAR-resized or remapped
 *    over the live firmware framebuffer; only its BDF and read-only BAR0 base
 *    are recorded here.
 *  - Graceful degradation: missing devices, safe=1, or per-device no_* flags
 *    skip cleanly without panicking (safe under QEMU and non-G560 hosts).
 *  - Zero heap, integer-only, -mgeneral-regs-only compatible.
 */

/* Intel HDA controller register offsets (HD Audio Spec 1.0a, Table 2). */
#define G560_HDA_REG_GCAP      0x00U /* 16-bit */
#define G560_HDA_REG_GCTL      0x08U /* 32-bit */
#define G560_HDA_REG_STATESTS  0x0EU /* 16-bit codec wake/present bitmap */

/* EHCI capability register offsets (EHCI 1.0, Section 2.2). */
#define G560_EHCI_CAP_LENGTH    0x00U /* 8-bit */
#define G560_EHCI_HCSPARAMS     0x04U /* 32-bit */
#define G560_EHCI_HCCPARAMS     0x08U /* 32-bit */
#define G560_EHCI_OP_PORTSC_OFF 0x44U /* from op base = cap_base + caplen */
#define G560_EHCI_MAX_PORTS     15U
#define G560_EHCI_CAP_LEGACY_ID 0x01U /* USBLEGSUP capability ID */

/* Realtek r8169/r810x safe read-only probe offsets. */
#define G560_RTL_REG_CHIPCMD   0x37U /* 8-bit */
#define G560_RTL_REG_TXCONFIG  0x40U /* 32-bit (includes HW rev bits) */

/* Bounded BIOS/SMM handoff spin count (never hangs on broken firmware). */
#define G560_EHCI_HANDOFF_POLLS 10000U

struct g560_hda_binding {
    uint8_t present;
    uint8_t bound;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint8_t codec_count;
    uint16_t gcap;
    uint16_t statests;
    uint32_t gctl;
    uint64_t mmio_va;
    struct hda_corb_state corb;
    struct hda_power_state power;
};

struct g560_ehci_binding {
    uint8_t present;
    uint8_t bound;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint8_t n_ports;
    uint8_t hs_ports;
    uint8_t uhci_ports;
    uint8_t eecp_offset;
    uint8_t os_owned;
    uint8_t handoff_attempted;
    uint8_t reserved;
    uint32_t hcsparams;
    uint32_t hccparams;
    uint64_t mmio_va;
};

struct g560_lan_binding {
    uint8_t present;
    uint8_t bound;
    uint8_t is_realtek;
    uint8_t is_atheros;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint8_t chip_cmd;
    uint32_t hw_rev;
    uint64_t mmio_va;
    struct znapi_state napi;
    struct zpulsenet_dns_cache dns_cache;
    struct zshield_dns_filter dns_shield;
};

struct g560_igpu_record {
    uint8_t present;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint64_t bar0_phys;
    uint32_t mode_1366_valid;
};

struct g560_ahci_record {
    uint8_t present;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
};

struct g560_uhci_record {
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint8_t reserved;
    uint32_t io_base;
};

struct g560_wifi_record {
    uint8_t present;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint16_t subsys_vendor;
    uint16_t subsys_device;
    struct bcm4313_chip_info chip;
};

struct g560_hw_state {
    uint8_t initialized;
    uint8_t safe_mode_skipped;
    uint8_t reserved[2];
    uint32_t bound_count;
    struct g560_igpu_record igpu;
    struct g560_ahci_record ahci;
    struct g560_wifi_record wifi;
    struct g560_hda_binding hda;
    struct g560_ehci_binding ehci[2];
    uint32_t ehci_count;
    struct g560_uhci_record uhci[4];
    uint32_t uhci_count;
    struct g560_lan_binding lan;
};

/* Pure integer decoders shared between live bind code and host unit tests. */
static inline uint8_t g560_hda_codec_count(uint16_t statests) {
    uint8_t n = 0;
    for (uint32_t bit = 0; bit < 15U; ++bit) {
        if (statests & (uint16_t)(1U << bit))
            ++n;
    }
    return n;
}

static inline uint8_t g560_ehci_port_count(uint32_t hcsparams) {
    uint32_t n = hcsparams & 0x0FU;
    if (n > G560_EHCI_MAX_PORTS)
        n = G560_EHCI_MAX_PORTS;
    return (uint8_t)n;
}

static inline uint8_t g560_ehci_eecp_offset(uint32_t hccparams) {
    uint32_t eecp = (hccparams >> 8) & 0xFFU;
    return (eecp >= 0x40U && (eecp & 3U) == 0U) ? (uint8_t)eecp : 0U;
}

static inline int g560_select_lan_bar_valid(uint64_t size, uint8_t is_io,
                                            uint8_t present) {
    return present && !is_io && size >= 0x100ULL;
}

/* Intel Nehalem/Arrandale/Westmere+ gate for read-only IA32_POWER_CTL (0x1FC). */
static inline int g560_cpu_supports_power_ctl_msr(int is_intel, uint32_t family,
                                                  uint32_t model) {
    return pat_cpu_supports_power_ctl_msr(is_intel, family, model);
}

#ifndef ZEROOS_HOST_TEST
/* Bind discovered G560/HM55 PCI devices safely. Idempotent; never panics. */
int g560_hw_bind_all(const struct g560_boot_flags *flags);

/* Read-only snapshot of live hardware bindings. */
const struct g560_hw_state *g560_hw_state_get(void);
/* Mutable accessor for sibling kernel hardware layers (DMA/engines). */
struct g560_hw_state *g560_hw_state_mut(void);

/* Advance HDA idle D0 <-> D3 state machine (returns 1 on transition). */
int g560_hw_record_hda_idle_tick(uint64_t now_ms, int stream_active,
                                 uint8_t *new_state_out);

/* Kernel hooks exported by kernel/kernel.c for flight-recorder telemetry. */
struct zblackbox_ring;
struct zboottrace_plan;
const struct g560_boot_flags *kernel_g560_flags(void);
void kernel_zblackbox_record(uint16_t kind, uint16_t code,
                             uint64_t data0, uint64_t data1);
void kernel_zblackbox_mark_healthy(void);
const struct zblackbox_ring *kernel_zblackbox_ring(void);
int kernel_zblackbox_merge_persisted(const struct zblackbox_ring *saved);
void kernel_zboottrace_record(uint64_t lba, uint32_t sectors);
int kernel_zboottrace_finalize(void);
const struct zboottrace_plan *kernel_zboottrace_plan(void);
#endif

#endif
