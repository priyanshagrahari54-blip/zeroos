#include <assert.h>
#include <stdio.h>
#define ZEROOS_HOST_TEST 1
#include "g560_hw_engines.h"

int main(void) {
    /* 1. Safe arming guard. */
    assert(g560_engine_should_arm(0, 1, 1) == 1);
    assert(g560_engine_should_arm(1, 1, 1) == 0);
    assert(g560_engine_should_arm(0, 0, 1) == 0);
    assert(g560_engine_should_arm(0, 1, 0) == 0);

    /* 2. HDA OSS0 offset calculation from GCAP.ISS (bits 11:8). */
    assert(g560_hda_oss0_offset(0x4401U) == 0x80U + 4U * 0x20U); /* 0x100 */
    assert(g560_hda_oss0_offset(0x0000U) == 0x80U);

    /* 3. Realtek PHY link & MAC packing. */
    assert(g560_r8169_phy_link_up(RTL_PHY_LINK_UP) == 1);
    assert(g560_r8169_phy_link_up(0x00U) == 0);
    uint8_t mac[6] = {0x00U, 0x26U, 0xB9U, 0x11U, 0x22U, 0x33U};
    assert(g560_r8169_mac_pack(mac) == 0x0026B9112233ULL);

    /* 4. Ironlake PWM backlight merge (preserves upper 16-bit period). */
    uint32_t merged = g560_ilk_pwm_merge_duty(0x03E80000U, 1000U, 50U);
    assert((merged >> 16) == 1000U);
    assert((merged & 0xFFFFU) == 500U);
    assert((g560_ilk_pwm_merge_duty(0x03E80000U, 1000U, 200U) & 0xFFFFU) == 1000U);

    /* 5. EHCI PORTSC offset math. */
    assert(g560_ehci_portsc_offset(0x20U, 0U) == 0x64U);
    assert(g560_ehci_portsc_offset(0x20U, 3U) == 0x70U);

    /* 6. Realtek RX FS|LS + CRC-4 strip & dynamic ring wrap guard. */
    uint32_t fs_ls = (1U << 29) | (1U << 28);
    assert(g560_r8169_rx_payload_len(fs_ls, 64U) == 60U);
    assert(g560_r8169_rx_payload_len(fs_ls, 16U) == 0U); /* runt */
    assert(g560_r8169_rx_payload_len((1U << 29), 64U) == 0U); /* missing LS */
    assert(g560_r8169_rx_payload_len(fs_ls, 2000U) == 0U); /* oversize */
    assert(g560_r8169_ring_wrap(7U, 8U) == 0U);
    assert(g560_r8169_ring_wrap(3U, 8U) == 4U);
    assert(g560_r8169_ring_wrap(0U, 0U) == 0U);

    /* 7. UHCI companion I/O base, PORTSC decode, and HID boot key-diff. */
    assert(g560_uhci_io_base_valid(0xC020U) == 1);
    assert(g560_uhci_io_base_valid(0U) == 0);
    assert(g560_uhci_io_base_valid(0xC021U) == 0);
    assert(g560_uhci_io_base_valid(0xFFF0U) == 0);
    assert(g560_uhci_portsc_offset(0U) == UHCI_REG_PORTSC1);
    assert(g560_uhci_portsc_offset(1U) == UHCI_REG_PORTSC2);
    assert(g560_uhci_port_state_encode(0x0101U) == 0x03U); /* conn + low-speed */
    assert(g560_uhci_port_state_encode(0x0001U) == 0x01U); /* conn + full-speed */
    assert(g560_uhci_port_state_encode(0x0000U) == 0x00U);

    uint8_t prev[6] = {0x04U, 0x05U, 0, 0, 0, 0}; /* A, B */
    uint8_t cur[6]  = {0x05U, 0x06U, 0, 0, 0, 0}; /* B, C */
    uint8_t rel[6] = {0}, prs[6] = {0}, rn = 0U, pn = 0U;
    g560_uhci_kbd_diff(prev, 2U, cur, 2U, rel, &rn, prs, &pn);
    assert(rn == 1U && rel[0] == 0x04U); /* A released */
    assert(pn == 1U && prs[0] == 0x06U); /* C pressed */

    /* 8. Real Lenovo G560 (20042) HDA codec identification & scan bounds. */
    assert(g560_hda_codec_name(G560_CODEC_CONEXANT_CX20585)[0] == 'C');
    assert(g560_hda_codec_name(G560_CODEC_INTEL_HDMI_ILK)[0] == 'I');
    assert(g560_hda_codec_name(0xDEADBEEFU)[0] == 'U');
    assert(g560_hda_clamp_scan_count(24U) == 24U);
    assert(g560_hda_clamp_scan_count(200U) == G560_HDA_MAX_SCAN_NODES);
    assert(g560_hda_unsol_enable_param(0x10U) == 0x90U);
    assert(g560_hda_unsol_enable_param(0xFFU) == 0xBFU);
    assert(g560_hda_clamp_pct(70U) == 70U);
    assert(g560_hda_clamp_pct(150U) == 100U);
    assert(g560_hda_sd_ctl0_encode(0, 0) == 0x00U);
    assert(g560_hda_sd_ctl0_encode(1, 1) == (HDA_SD_CTL_RUN | HDA_SD_CTL_IOCE));
    assert(g560_hda_sd_ctl2_encode(G560_HDA_STREAM_TAG) == 0x10U);
    assert(g560_hda_lpib_to_period(0U, 1920U, 4U) == 0U);
    assert(g560_hda_lpib_to_period(1920U, 1920U, 4U) == 1U);
    assert(g560_hda_lpib_to_period(7679U, 1920U, 4U) == 3U);
    assert(g560_hda_lpib_to_period(7680U, 1920U, 4U) == 0U);

    puts("g560-hw-engines-test: PASS");
    return 0;
}
