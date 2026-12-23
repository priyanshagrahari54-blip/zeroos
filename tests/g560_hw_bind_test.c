#include <assert.h>
#include <stdio.h>
#define ZEROOS_HOST_TEST 1
#include "g560_hw_bind.h"

int main(void) {
    /* 1. HDA STATESTS codec bitmap counting (15 SDI slots max). */
    assert(g560_hda_codec_count(0x0000U) == 0U);
    assert(g560_hda_codec_count(0x0001U) == 1U);
    assert(g560_hda_codec_count(0x0005U) == 2U); /* ALC269 + HDMI codec */
    assert(g560_hda_codec_count(0xFFFFU) == 15U); /* bit 15 reserved */

    /* 2. EHCI HCSPARAMS port count and clamping. */
    assert(g560_ehci_port_count(0x00000006U) == 6U);
    assert(g560_ehci_port_count(0x0000000FU) == 15U);
    assert(g560_ehci_port_count(0x00001008U) == 8U);

    /* 3. EHCI HCCPARAMS EECP offset validation. */
    assert(g560_ehci_eecp_offset(0x00000000U) == 0U);
    assert(g560_ehci_eecp_offset(0x00003F00U) == 0U); /* < 0x40 invalid */
    assert(g560_ehci_eecp_offset(0x00006100U) == 0U); /* unaligned */
    assert(g560_ehci_eecp_offset(0x00006800U) == 0x68U);

    /* 4. LAN MMIO BAR selection guard. */
    assert(g560_select_lan_bar_valid(0x1000ULL, 0U, 1U) == 1);
    assert(g560_select_lan_bar_valid(0x100ULL, 0U, 1U) == 1);
    assert(g560_select_lan_bar_valid(0x80ULL, 0U, 1U) == 0);   /* too small */
    assert(g560_select_lan_bar_valid(0x1000ULL, 1U, 1U) == 0); /* I/O BAR */
    assert(g560_select_lan_bar_valid(0x1000ULL, 0U, 0U) == 0); /* absent */

    /* 5. Intel Nehalem/Arrandale/Westmere+ gate for IA32_POWER_CTL (0x1FC). */
    assert(g560_cpu_supports_power_ctl_msr(1, 6U, 0x25U) == 1); /* Arrandale i3/i5 */
    assert(g560_cpu_supports_power_ctl_msr(1, 6U, 0x1AU) == 1); /* Nehalem floor */
    assert(g560_cpu_supports_power_ctl_msr(1, 6U, 0x17U) == 0); /* Core2 Penryn */
    assert(g560_cpu_supports_power_ctl_msr(1, 6U, 0x06U) == 0); /* QEMU generic */
    assert(g560_cpu_supports_power_ctl_msr(0, 6U, 0x25U) == 0); /* non-Intel */

    puts("g560-hw-bind-test: PASS");
    return 0;
}
