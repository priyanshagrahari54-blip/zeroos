#include "ehci_core.h"

uint32_t ehci_legsup_request_os(uint32_t cur_legsup) {
    return cur_legsup | EHCI_USBLEGSUP_OS_OWNED;
}

int ehci_legsup_os_acquired(uint32_t cur_legsup) {
    return (cur_legsup & EHCI_USBLEGSUP_OS_OWNED) != 0U &&
           (cur_legsup & EHCI_USBLEGSUP_BIOS_OWNED) == 0U;
}

int ehci_qtd_build(struct ehci_qtd *qtd, uint32_t next_phys, uint8_t pid,
                   uint8_t data_toggle, int ioc, uint64_t buf_phys,
                   uint32_t length) {
    if (!qtd || pid > EHCI_QTD_PID_SETUP || length > EHCI_QTD_MAX_BYTES)
        return -1;
    if (length > 0U && (buf_phys == 0ULL || buf_phys > 0xFFFFFFFFULL ||
                        (buf_phys + length) > 0x100000000ULL))
        return -1;

    qtd->next = next_phys ? (next_phys & ~0x1FU) : EHCI_QTD_TERMINATE;
    qtd->alt_next = EHCI_QTD_TERMINATE;
    uint32_t token = EHCI_QTD_STATUS_ACTIVE |
                     ((uint32_t)pid << 8) |
                     (3U << 10) | /* cerr = 3 retries */
                     ((length & 0x7FFFU) << 16) |
                     ((uint32_t)(data_toggle & 1U) << 31);
    if (ioc)
        token |= EHCI_QTD_IOC;
    qtd->token = token;

    for (uint32_t i = 0; i < 5U; ++i)
        qtd->buffer[i] = 0U;

    if (length > 0U) {
        uint32_t addr = (uint32_t)buf_phys;
        uint32_t page = addr & ~0xFFFU;
        uint32_t remaining = length;
        uint32_t first_chunk = 4096U - (addr & 0xFFFU);
        qtd->buffer[0] = addr;
        if (remaining > first_chunk)
            remaining -= first_chunk;
        else
            remaining = 0U;
        for (uint32_t i = 1U; i < 5U && remaining > 0U; ++i) {
            page += 4096U;
            qtd->buffer[i] = page;
            remaining = remaining > 4096U ? (remaining - 4096U) : 0U;
        }
        if (remaining > 0U)
            return -1; /* crossed more than 5 pages due to unaligned start */
    }
    return 0;
}

enum ehci_port_route ehci_port_classify(uint32_t portsc) {
    if ((portsc & EHCI_PORTSC_CONNECT) == 0U)
        return EHCI_ROUTE_EMPTY;
    /* Low-speed K-state line signal must be released to companion UHCI. */
    if ((portsc & EHCI_PORTSC_LINE_MASK) == EHCI_PORTSC_LINE_K)
        return EHCI_ROUTE_UHCI_COMPANION;
    if ((portsc & EHCI_PORTSC_OWNER) != 0U)
        return EHCI_ROUTE_UHCI_COMPANION;
    return EHCI_ROUTE_EHCI_HS;
}

int ehci_build_get_desc_setup(uint8_t desc_type, uint8_t desc_idx,
                              uint16_t max_len, uint8_t out_setup[8]) {
    if (!out_setup || !desc_type || !max_len)
        return -1;
    out_setup[0] = 0x80U; /* Device-to-Host | Standard | Device */
    out_setup[1] = 0x06U; /* GET_DESCRIPTOR */
    out_setup[2] = desc_idx;
    out_setup[3] = desc_type;
    out_setup[4] = 0x00U; /* wIndex = 0 */
    out_setup[5] = 0x00U;
    out_setup[6] = (uint8_t)(max_len & 0xFFU);
    out_setup[7] = (uint8_t)((max_len >> 8) & 0xFFU);
    return 8;
}

int ehci_plan_qtd_chain(struct ehci_qtd *qtds, uint32_t qtd_cap,
                        uint64_t qtd_ring_phys, uint8_t pid,
                        uint64_t buf_phys, uint32_t total_len)
{
    uint32_t rem = total_len;
    uint32_t count = 0U;
    uint8_t toggle = 0U;
    if (!qtds || qtd_cap == 0U || total_len == 0U ||
        (qtd_ring_phys & 0x1FU) != 0U || (buf_phys >> 32) != 0U) {
        return -1;
    }
    while (rem > 0U) {
        uint32_t chunk = (rem > EHCI_QTD_MAX_BYTES) ? EHCI_QTD_MAX_BYTES : rem;
        uint32_t next_phys = (rem > chunk)
                                 ? (uint32_t)(qtd_ring_phys + (uint64_t)(count + 1U) * 32ULL)
                                 : 0U;
        int ioc = (rem <= chunk) ? 1 : 0;
        if (count >= qtd_cap) {
            return -1;
        }
        if (ehci_qtd_build(&qtds[count], next_phys, pid, toggle, ioc,
                           buf_phys, chunk) != 0) {
            return -1;
        }
        buf_phys += chunk;
        rem -= chunk;
        toggle ^= 1U;
        count++;
    }
    return (int)count;
}

int ehci_check_hs_bw_pct(uint32_t used_ns_in_uframe, uint32_t req_ns)
{
    /* USB 2.0 HS microframe = 125,000 ns; 80% max periodic budget = 100,000 ns. */
    if (req_ns > 100000U || used_ns_in_uframe > 100000U) {
        return 0;
    }
    return (used_ns_in_uframe + req_ns <= 100000U) ? 1 : 0;
}

int ehci_selective_suspend_decide(uint32_t idle_ms, int is_hid_wakeup_armed,
                                  int transfer_active)
{
    if (transfer_active) {
        return 0;
    }
    if (is_hid_wakeup_armed && idle_ms >= 5000U) {
        return 1;
    }
    return (idle_ms >= 10000U) ? 1 : 0;
}
