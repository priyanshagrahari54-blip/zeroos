#include <assert.h>
#include <stdio.h>
#include "ehci_core.h"

int main(void) {
    /* 1. BIOS/SMM USBLEGSUP handoff. */
    uint32_t leg = EHCI_USBLEGSUP_BIOS_OWNED;
    assert(ehci_legsup_os_acquired(leg) == 0);
    leg = ehci_legsup_request_os(leg);
    assert((leg & EHCI_USBLEGSUP_OS_OWNED) != 0U);
    assert(ehci_legsup_os_acquired(leg) == 0); /* BIOS still hasn't released */
    leg &= ~EHCI_USBLEGSUP_BIOS_OWNED;
    assert(ehci_legsup_os_acquired(leg) == 1);

    /* 2. qTD builder alignment & page spanning. */
    struct ehci_qtd qtd;
    assert(sizeof(struct ehci_qtd) == 32U);
    assert(ehci_qtd_build(&qtd, 0x200020U, EHCI_QTD_PID_IN, 1U, 1,
                          0x300800ULL, 8192U) == 0);
    assert(qtd.next == 0x200020U);
    assert(qtd.alt_next == EHCI_QTD_TERMINATE);
    assert((qtd.token & EHCI_QTD_STATUS_ACTIVE) != 0U);
    assert((qtd.token & EHCI_QTD_IOC) != 0U);
    assert(qtd.buffer[0] == 0x300800U);
    assert(qtd.buffer[1] == 0x301000U);
    assert(qtd.buffer[2] == 0x302000U);

    /* Reject unaligned 20 KiB transfer that overflows 5 page pointers. */
    assert(ehci_qtd_build(&qtd, 0U, EHCI_QTD_PID_OUT, 0U, 0,
                          0x300100ULL, 20480U) == -1);
    /* Reject DMA buffer above 4 GiB. */
    assert(ehci_qtd_build(&qtd, 0U, EHCI_QTD_PID_IN, 0U, 0,
                          0x100000000ULL, 64U) == -1);

    /* 3. PORTSC High-Speed vs companion UHCI routing. */
    assert(ehci_port_classify(EHCI_PORTSC_POWER) == EHCI_ROUTE_EMPTY);
    assert(ehci_port_classify(EHCI_PORTSC_POWER | EHCI_PORTSC_CONNECT |
                              EHCI_PORTSC_LINE_K) == EHCI_ROUTE_UHCI_COMPANION);
    assert(ehci_port_classify(EHCI_PORTSC_POWER | EHCI_PORTSC_CONNECT |
                              EHCI_PORTSC_OWNER) == EHCI_ROUTE_UHCI_COMPANION);
    assert(ehci_port_classify(EHCI_PORTSC_POWER | EHCI_PORTSC_CONNECT) ==
           EHCI_ROUTE_EHCI_HS);

    /* 4. Standard USB 2.0 GET_DESCRIPTOR SETUP packet (for BT auto-probe). */
    uint8_t setup[8];
    assert(ehci_build_get_desc_setup(0x01U, 0U, 18U, setup) == 8);
    assert(setup[0] == 0x80U && setup[1] == 0x06U && setup[3] == 0x01U && setup[6] == 18U);
    assert(ehci_build_get_desc_setup(0x02U, 0U, 255U, setup) == 8);
    assert(setup[3] == 0x02U && setup[6] == 255U);

    /* 5. Multi-qTD burst chain, HS 80% periodic BW guard & selective suspend. */
    struct ehci_qtd chain[8];
    int nq = ehci_plan_qtd_chain(chain, 8U, 0x00200000ULL, EHCI_QTD_PID_IN,
                                 0x00300000ULL, 50000U);
    assert(nq == 3);
    assert((chain[2].next & EHCI_QTD_TERMINATE) == 1U);
    assert((chain[2].token & EHCI_QTD_IOC) != 0U);
    assert((chain[0].token & EHCI_QTD_IOC) == 0U);
    assert(ehci_check_hs_bw_pct(60000U, 30000U) == 1);
    assert(ehci_check_hs_bw_pct(80000U, 25000U) == 0);
    assert(ehci_selective_suspend_decide(6000U, 1, 0) == 1);
    assert(ehci_selective_suspend_decide(6000U, 0, 0) == 0);
    assert(ehci_selective_suspend_decide(20000U, 1, 1) == 0);

    puts("ehci-core-test: PASS");
    return 0;
}
