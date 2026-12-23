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

    puts("ehci-core-test: PASS");
    return 0;
}
