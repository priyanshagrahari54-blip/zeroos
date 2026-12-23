#ifndef ZEROOS_G560_HW_ENGINES_H
#define ZEROOS_G560_HW_ENGINES_H

#include "types.h"
#include "g560_profile.h"
#include "i915_ironlake_core.h"

/*
 * Lenovo G560 / HM55 End-to-End Hardware MMIO Engines.
 *
 * Completes the register-programming layer on top of g560_hw_bind (PCI/BAR)
 * and g560_hw_dma (< 4 GiB rings + MSI):
 *  1) Realtek r8169/r810x: soft reset, MAC read, RDSAR/TNPDS programming,
 *     RxMaxSize/MaxTxPktSize/IMR, PHY link status, TX kick & Z-NAPI RX poll.
 *  2) Intel HDA (8086:3B56): GCTL.CRST reset, CORB/RIRB DMA start, OSS0 offset
 *     from GCAP, verb submit / RIRB poll, 48 kHz stereo stream format setup.
 *  3) Intel EHCI (8086:3B34/3B3C): halt/HCRESET, CTRLDSSEGMENT=0,
 *     ASYNCLISTADDR, CONFIGFLAG=1, bounded port status scan.
 *  4) Intel Ironlake Gen5 (8086:0046): guarded opt-in MMIO writers for
 *     Pipe-A Gamma LUT (0% CPU night mode), HW cursor pos, PWM backlight.
 *
 * Safety contract:
 *  - Pure integer, zero heap, -mgeneral-regs-only compatible.
 *  - Bounded spin limits on every hardware poll (never hangs on broken HW).
 *  - Never touches unbound devices, safe=1 boots, or live GOP/VESA scanout.
 */

/* --- Realtek r8169/r810x MMIO register offsets --- */
#define RTL_REG_IDR0          0x00U /* 6-byte MAC address */
#define RTL_REG_TNPDS_LO      0x20U
#define RTL_REG_TNPDS_HI      0x24U
#define RTL_REG_CHIPCMD       0x37U
#define RTL_REG_TPPOLL        0x38U
#define RTL_REG_IMR           0x3CU
#define RTL_REG_ISR           0x3EU
#define RTL_REG_TXCONFIG      0x40U
#define RTL_REG_RXCONFIG      0x44U
#define RTL_REG_CFG9346       0x50U
#define RTL_REG_PHYSTATUS     0x6CU
#define RTL_REG_RXMAXSIZE     0xDAU
#define RTL_REG_RDSAR_LO      0xE4U
#define RTL_REG_RDSAR_HI      0xE8U
#define RTL_REG_MAXTXPKT      0xECU

#define RTL_CMD_RESET         (1U << 4)
#define RTL_CMD_RX_ENABLE     (1U << 3)
#define RTL_CMD_TX_ENABLE     (1U << 2)
#define RTL_TPPOLL_NPQ        (1U << 6)
#define RTL_CFG9346_UNLOCK    0xC0U
#define RTL_CFG9346_LOCK      0x00U
#define RTL_PHY_LINK_UP       (1U << 1)
#define RTL_IRQ_ROK           (1U << 0)
#define RTL_IRQ_TOK           (1U << 2)
#define RTL_IRQ_LINKCHG       (1U << 5)
#define RTL_RXCFG_ACCEPT_DEF  0x0000000EU /* APM + AM + AB (no promiscuous) */
#define RTL_RX_MAX_FRAME      0x05F2U     /* 1522 B (VLAN-safe Ethernet) */
#define RTL_TX_MAX_128B_UNITS 0x3BU

/* --- Intel HDA controller MMIO offsets --- */
#define HDA_REG_GCTL          0x08U
#define HDA_REG_WAKEEN        0x0CU
#define HDA_REG_STATESTS      0x0EU
#define HDA_REG_INTCTL        0x20U
#define HDA_REG_INTSTS        0x24U
#define HDA_REG_CORBLBASE     0x40U
#define HDA_REG_CORBUBASE     0x44U
#define HDA_REG_CORBWP        0x48U
#define HDA_REG_CORBRP        0x4AU
#define HDA_REG_CORBCTL       0x4CU
#define HDA_REG_CORBSIZE      0x4EU
#define HDA_REG_RIRBLBASE     0x50U
#define HDA_REG_RIRBUBASE     0x54U
#define HDA_REG_RIRBWP        0x58U
#define HDA_REG_RINTCNT       0x5AU
#define HDA_REG_RIRBCTL       0x5CU
#define HDA_REG_RIRBSTS       0x5DU
#define HDA_REG_RIRBSIZE      0x5EU

#define HDA_GCTL_CRST         (1U << 0)
#define HDA_INTCTL_GIE        (1U << 31)
#define HDA_INTCTL_CIE        (1U << 30)
#define HDA_CORBRP_RST        (1U << 15)
#define HDA_RIRBWP_RST        (1U << 15)
#define HDA_CORBCTL_RUN       (1U << 1)
#define HDA_RIRBCTL_RUN       (1U << 1)
#define HDA_RIRBCTL_INTEN     (1U << 0)
#define HDA_RING_SIZE_256     0x02U

/* Real Lenovo G560 (20042 / 29CN38WW) HDA codec vendor:device IDs. */
#define G560_CODEC_CONEXANT_CX20585 0x14F15069U /* Codec 0 (analog spkr/hp/mic) */
#define G560_CODEC_INTEL_HDMI_ILK   0x80862804U /* Codec 3 (Ironlake HDMI) */
#define G560_CODEC_REALTEK_ALC269   0x10EC0269U /* Alt SKU reference */

static inline const char *g560_hda_codec_name(uint32_t vendor_id) {
    switch (vendor_id) {
    case G560_CODEC_CONEXANT_CX20585: return "Conexant CX20585";
    case G560_CODEC_INTEL_HDMI_ILK:   return "Intel Ironlake HDMI";
    case G560_CODEC_REALTEK_ALC269:   return "Realtek ALC269";
    default:                          return "Unknown HDA Codec";
    }
}

/* Output stream descriptor register offsets relative to OSS0. */
#define HDA_SD_CTL            0x00U /* 24-bit: CTL0/CTL1/CTL2 */
#define HDA_SD_CTL2           0x02U
#define HDA_SD_STS            0x03U
#define HDA_SD_LPIB           0x04U /* Link Position In Buffer (32-bit) */
#define HDA_SD_CBL            0x08U
#define HDA_SD_LVI            0x0CU
#define HDA_SD_FMT            0x12U
#define HDA_SD_BDPL           0x18U
#define HDA_SD_BDPU           0x1CU
#define HDA_SD_STS_W1C_MASK   0x1CU
#define HDA_SD_CTL_RUN        (1U << 1)
#define HDA_SD_CTL_IOCE       (1U << 2)
#define G560_HDA_DEFAULT_VOL_PCT 70U
#define G560_HDA_SAFE_AMP_STEPS  63U
#define G560_HDA_STREAM_TAG      1U

/* --- Intel EHCI operational offsets (relative to op_base = mmio + caplen) --- */
#define EHCI_OP_USBCMD        0x00U
#define EHCI_OP_USBSTS        0x04U
#define EHCI_OP_USBINTR       0x08U
#define EHCI_OP_CTRLDSSEG     0x10U
#define EHCI_OP_ASYNCLISTADDR 0x18U
#define EHCI_OP_CONFIGFLAG    0x40U

#define EHCI_CMD_RS           (1U << 0)
#define EHCI_CMD_HCRESET      (1U << 1)
#define EHCI_CMD_PSE          (1U << 4)
#define EHCI_CMD_ASE          (1U << 5)
#define EHCI_STS_HCH          (1U << 12)
#define EHCI_INTR_DEFAULT     0x07U /* USBINT | USBERRINT | PCD */

#define G560_ENGINE_POLL_LIMIT 50000U

/* --- Intel UHCI 1.1 companion I/O register offsets (BAR4 I/O space) --- */
#define UHCI_REG_USBCMD       0x00U /* 16-bit */
#define UHCI_REG_USBSTS       0x02U /* 16-bit */
#define UHCI_REG_USBINTR      0x04U /* 16-bit */
#define UHCI_REG_FRNUM        0x06U /* 16-bit */
#define UHCI_REG_FLBASEADD    0x08U /* 32-bit (< 4 GiB, 4 KiB aligned) */
#define UHCI_REG_SOFMOD       0x0CU /* 8-bit */
#define UHCI_REG_PORTSC1      0x10U /* 16-bit */
#define UHCI_REG_PORTSC2      0x12U /* 16-bit */

#define UHCI_CMD_RS           (1U << 0)
#define UHCI_CMD_HCRESET      (1U << 1)
#define UHCI_CMD_CF           (1U << 6)
#define UHCI_STS_HCHALTED     (1U << 5)
#define UHCI_PORT_CSC         (1U << 1) /* W1C connect status change */
#define UHCI_PORT_PEDC        (1U << 3) /* W1C port enable change */
#define UHCI_LEGSUP_OFF       0xC0U     /* PCI config legacy BIOS handoff */
#define UHCI_LEGSUP_CLEAR     0x8F00U
#define UHCI_SOFMOD_DEFAULT   0x40U
#define UHCI_INPUT_DEVICE_ID  0x55484349U /* "UHCI" */

/* --- Pure host-testable integer helpers --- */
static inline int g560_engine_should_arm(int safe_mode, int bound, int dma_ready) {
    return !safe_mode && bound && dma_ready;
}

static inline uint32_t g560_hda_oss0_offset(uint16_t gcap) {
    uint32_t iss = ((uint32_t)gcap >> 8) & 0x0FU; /* input stream count */
    return 0x80U + iss * 0x20U;
}

static inline int g560_r8169_phy_link_up(uint8_t phystatus) {
    return (phystatus & RTL_PHY_LINK_UP) != 0U;
}

static inline uint64_t g560_r8169_mac_pack(const uint8_t mac[6]) {
    if (!mac)
        return 0ULL;
    return ((uint64_t)mac[0] << 40) | ((uint64_t)mac[1] << 32) |
           ((uint64_t)mac[2] << 24) | ((uint64_t)mac[3] << 16) |
           ((uint64_t)mac[4] << 8)  | (uint64_t)mac[5];
}

/* Preserve upper 16-bit backlight PWM period while updating lower duty cycle. */
static inline uint32_t g560_ilk_pwm_merge_duty(uint32_t cur_ctl,
                                               uint16_t max_period,
                                               uint32_t brightness_pct) {
    uint16_t duty = ilk_pwm_duty_encode(max_period, brightness_pct);
    return (cur_ctl & 0xFFFF0000U) | (uint32_t)duty;
}

static inline uint32_t g560_ehci_portsc_offset(uint8_t caplen, uint8_t port_idx) {
    return (uint32_t)caplen + 0x44U + (uint32_t)port_idx * 4U;
}

/* Strip 4-byte Ethernet CRC & enforce FS|LS single-frame descriptor bits. */
static inline uint16_t g560_r8169_rx_payload_len(uint32_t opts1, uint16_t raw_len) {
    const uint32_t fs_ls = (1U << 29) | (1U << 28);
    if ((opts1 & fs_ls) != fs_ls || raw_len < 18U || raw_len > 1522U)
        return 0U;
    return (uint16_t)(raw_len - 4U);
}

/* Dynamic wrap guard prevents touching unallocated tail slots under low RAM. */
static inline uint32_t g560_r8169_ring_wrap(uint32_t idx, uint32_t ring_count) {
    return ring_count ? ((idx + 1U) % ring_count) : 0U;
}

/* UHCI I/O BAR4 sanity check (non-zero, 32-byte aligned, fits 16-bit I/O space). */
static inline int g560_uhci_io_base_valid(uint32_t io_base) {
    return io_base != 0U && io_base <= 0xFFE0U && (io_base & 0x1FU) == 0U;
}

static inline uint16_t g560_uhci_portsc_offset(uint8_t port_idx) {
    return (uint16_t)(UHCI_REG_PORTSC1 + (uint16_t)(port_idx & 1U) * 2U);
}

/* Encode connect (bit 0) and low-speed (bit 1) from raw UHCI PORTSC. */
static inline uint8_t g560_uhci_port_state_encode(uint16_t portsc) {
    uint8_t s = 0U;
    if (portsc & (1U << 0))
        s |= 0x01U; /* connected */
    if (portsc & (1U << 8))
        s |= 0x02U; /* low-speed */
    return s;
}

/* Diff two 6-key HID boot keyboard reports into press/release usage lists. */
static inline void g560_uhci_kbd_diff(const uint8_t prev[6], uint8_t prev_n,
                                      const uint8_t cur[6], uint8_t cur_n,
                                      uint8_t released_out[6], uint8_t *rel_n,
                                      uint8_t pressed_out[6], uint8_t *prs_n) {
    uint8_t rn = 0U, pn = 0U;
    if (prev_n > 6U) prev_n = 6U;
    if (cur_n > 6U) cur_n = 6U;
    for (uint8_t i = 0U; i < prev_n; ++i) {
        if (!prev[i]) continue;
        int found = 0;
        for (uint8_t j = 0U; j < cur_n; ++j)
            if (cur[j] == prev[i]) { found = 1; break; }
        if (!found && released_out)
            released_out[rn++] = prev[i];
    }
    for (uint8_t i = 0U; i < cur_n; ++i) {
        if (!cur[i]) continue;
        int found = 0;
        for (uint8_t j = 0U; j < prev_n; ++j)
            if (prev[j] == cur[i]) { found = 1; break; }
        if (!found && pressed_out)
            pressed_out[pn++] = cur[i];
    }
    if (rel_n) *rel_n = rn;
    if (prs_n) *prs_n = pn;
}

/* Bounded AFG widget scan cap (prevents runaway CORB storms on broken codecs). */
#define G560_HDA_MAX_SCAN_NODES 64U
#define G560_HDA_EAPD_ENABLE    0x02U
#define G560_HDA_HP_UNSOL_TAG   0x10U

enum g560_hda_scan_state {
    HDA_SCAN_IDLE = 0,
    HDA_SCAN_WAIT_VENDOR,
    HDA_SCAN_WAIT_SUBNODES,
    HDA_SCAN_WAIT_AWC,
    HDA_SCAN_WAIT_PINCFG,
    HDA_SCAN_DONE
};

static inline uint8_t g560_hda_clamp_scan_count(uint8_t count) {
    return count > G560_HDA_MAX_SCAN_NODES ? G560_HDA_MAX_SCAN_NODES : count;
}

static inline uint8_t g560_hda_unsol_enable_param(uint8_t tag) {
    return (uint8_t)(0x80U | (tag & 0x3FU));
}

static inline uint8_t g560_hda_clamp_pct(uint32_t pct) {
    return (uint8_t)(pct > 100U ? 100U : pct);
}

static inline uint8_t g560_hda_sd_ctl0_encode(int run, int ioce) {
    uint8_t v = 0U;
    if (run)  v |= HDA_SD_CTL_RUN;
    if (ioce) v |= HDA_SD_CTL_IOCE;
    return v;
}

static inline uint8_t g560_hda_sd_ctl2_encode(uint8_t stream_tag) {
    return (uint8_t)((stream_tag & 0x0FU) << 4);
}

static inline uint32_t g560_hda_lpib_to_period(uint32_t lpib,
                                               uint32_t period_bytes,
                                               uint32_t period_count) {
    if (!period_bytes || !period_count)
        return 0U;
    return (lpib / period_bytes) % period_count;
}

#ifndef ZEROOS_HOST_TEST
struct usb_bot_cbw;
struct uhci_td;

struct g560_hw_engines_state {
    uint8_t initialized;
    uint8_t r8169_active;
    uint8_t r8169_link_up;
    uint8_t hda_active;
    uint8_t hda_scan_state;
    uint8_t hda_afg_start_nid;
    uint8_t hda_afg_node_count;
    uint8_t hda_scan_idx;
    uint8_t hda_scan_codec;
    uint8_t hda_pin_spk_nid;
    uint8_t hda_pin_hp_nid;
    uint8_t hda_pin_mic_int_nid;
    uint8_t hda_pin_mic_ext_nid;
    uint8_t hda_pin_hdmi_nid;
    uint8_t hda_dac_nid;
    uint8_t hda_eapd_armed;
    uint8_t hda_volume_pct;
    uint8_t hda_muted;
    uint8_t hda_hp_plugged;
    uint8_t hda_stream_running;
    uint8_t hda_pin_sense_pending;
    uint8_t ehci_active;
    uint8_t ehci_active_mask;
    uint8_t uhci_active_mask;
    uint8_t uhci_connected_ports;
    uint8_t ilk_mmio_armed;
    uint8_t uhci_port_bitmap[4];
    uint8_t r8169_mac[6];
    uint32_t r8169_tx_head;
    uint32_t r8169_rx_head;
    uint32_t hda_oss0_off;
    uint32_t hda_rirb_rp;
    uint32_t hda_codec_vendor;
    uint32_t hda_last_period;
    uint64_t hda_periods_refilled;
    uint64_t hda_pcm_underruns;
    uint64_t r8169_tx_packets;
    uint64_t r8169_rx_packets;
    uint64_t hda_verbs_sent;
    uint64_t uhci_hotplug_events;
    uint64_t uhci_hid_events;
    uint64_t uhci_bot_cmds_built;
    uint64_t ilk_bar0_va;
};

/* Start all bound & DMA-ready G560 engines safely (idempotent, never panics). */
int g560_hw_engines_start_all(const struct g560_boot_flags *flags);

/* Realtek r8169-lite active TX/RX data-path helpers. */
int g560_r8169_tx_frame(uint64_t buf_phys, uint16_t length);
int g560_r8169_send_netif(const uint8_t *frame, uint32_t length);
int g560_r8169_rx_poll(uint32_t budget, uint32_t *received_out);

/* Start ultra-lean background runtime service (LAN/HDA/D3/PROCHOT). */
void g560_runtime_service_start(void);

/* Intel HDA active verb/RIRB & CX20585 routing/volume/stream controls. */
int g560_hda_submit_verb(uint32_t verb);
int g560_hda_poll_rirb(uint32_t *response_out, int *is_unsol_out, uint8_t *tag_out);
int g560_hda_set_master_volume_pct(uint32_t pct);
int g560_hda_set_mute(int muted);
int g560_hda_set_hp_route(int hp_plugged);
int g560_hda_set_stream_run(int run);
/* Reuses kernel/audio_core.h PCM ring to refill completed 10 ms HDA BDL periods. */
uint32_t g560_hda_write_pcm(const int16_t *stereo_frames, uint32_t frames);
int g560_hda_service_bdl(void);

/* Intel UHCI HID boot keyboard + Mass-Storage BOT bridge helpers. */
int g560_uhci_submit_hid_kbd_report(const uint8_t raw[8]);
int g560_uhci_build_bot_read_td(struct usb_bot_cbw *cbw_out,
                                uint64_t cbw_phys,
                                struct uhci_td *td_out,
                                uint32_t tag, uint8_t lun,
                                uint32_t lba, uint16_t blocks,
                                uint32_t block_size,
                                uint8_t dev_addr, uint8_t out_ep,
                                uint8_t toggle, int lowspeed);

/* Guarded opt-in Ironlake Pipe-A display MMIO writers (no blind scanout touch). */
int g560_ilk_arm_mmio(uint64_t bar0_va);
int g560_ilk_apply_gamma_lut(const uint32_t lut[ILK_GAMMA_LUT_ENTRIES]);
int g560_ilk_set_cursor_pos(int32_t x, int32_t y);
int g560_ilk_set_backlight_pct(uint32_t pct);
int g560_ilk_flip_surface(uint64_t surf_phys, uint32_t stride_bytes);

const struct g560_hw_engines_state *g560_hw_engines_state_get(void);
#endif

#endif
