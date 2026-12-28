#ifndef ZEROOS_EHCI_CORE_H
#define ZEROOS_EHCI_CORE_H

#include "types.h"

/*
 * USB 2.0 EHCI (Intel HM55 8086:3B34 / 8086:3B3C) Minimal Logic Core.
 *
 * Reuses kernel/usb_core.h for USB descriptor validation (zero duplication).
 * Freestanding, integer-only, zero heap:
 *  - BIOS/SMM USBLEGSUP OS-Owned Semaphore handoff state check
 *  - 32-byte-aligned qTD (Queue Element Transfer Descriptor) builder
 *  - PORTSC decoder distinguishing HS devices from LS/FS (companion UHCI handoff)
 */

#define EHCI_USBLEGSUP_BIOS_OWNED (1U << 16)
#define EHCI_USBLEGSUP_OS_OWNED   (1U << 24)

#define EHCI_PORTSC_CONNECT       (1U << 0)
#define EHCI_PORTSC_ENABLE        (1U << 2)
#define EHCI_PORTSC_RESET         (1U << 8)
#define EHCI_PORTSC_LINE_MASK     (3U << 10)
#define EHCI_PORTSC_LINE_K        (1U << 10) /* Low-speed J-state -> UHCI */
#define EHCI_PORTSC_POWER         (1U << 12)
#define EHCI_PORTSC_OWNER         (1U << 13) /* 1 = hand off to companion UHCI */

#define EHCI_QTD_TERMINATE        1U
#define EHCI_QTD_STATUS_ACTIVE    (1U << 7)
#define EHCI_QTD_PID_OUT          0U
#define EHCI_QTD_PID_IN           1U
#define EHCI_QTD_PID_SETUP        2U
#define EHCI_QTD_IOC              (1U << 15)
#define EHCI_QTD_MAX_BYTES        (5U * 4096U) /* 5 page pointers max */

#pragma pack(push, 1)
struct ZEROOS_ALIGN_STRUCT(32) ehci_qtd {
    uint32_t next;
    uint32_t alt_next;
    uint32_t token;
    uint32_t buffer[5];
};
#pragma pack(pop)

enum ehci_port_route {
    EHCI_ROUTE_EMPTY = 0,
    EHCI_ROUTE_EHCI_HS,
    EHCI_ROUTE_UHCI_COMPANION
};

/* Compute USBLEGSUP value to request OS ownership from BIOS/SMM. */
uint32_t ehci_legsup_request_os(uint32_t cur_legsup);
int ehci_legsup_os_acquired(uint32_t cur_legsup);

/* Build a single bounded qTD spanning up to 5 x 4 KiB pages (32-bit DMA addr). */
int ehci_qtd_build(struct ehci_qtd *qtd, uint32_t next_phys, uint8_t pid,
                   uint8_t data_toggle, int ioc, uint64_t buf_phys,
                   uint32_t length);

/* Classify a PORTSC snapshot for High-Speed vs companion UHCI ownership. */
enum ehci_port_route ehci_port_classify(uint32_t portsc);

/* Build standard 8-byte USB 2.0 GET_DESCRIPTOR SETUP packet (1=DEVICE, 2=CONFIG). */
int ehci_build_get_desc_setup(uint8_t desc_type, uint8_t desc_idx,
                              uint16_t max_len, uint8_t out_setup[8]);

/* --- Win7/10 Parity+: qTD Burst Chain, Periodic BW Guard & Suspend --- */
/* Build a chained qTD sequence splitting up to 256 KiB across 20 KiB qTDs.
 * Returns number of qTDs built, or -1 on error / insufficient capacity. */
int ehci_plan_qtd_chain(struct ehci_qtd *qtds, uint32_t qtd_cap,
                        uint64_t qtd_ring_phys, uint8_t pid,
                        uint64_t buf_phys, uint32_t total_len);

/* Enforce USB 2.0 80% periodic microframe bandwidth ceiling (125 us frame). */
int ehci_check_hs_bw_pct(uint32_t used_ns_in_uframe, uint32_t req_ns);

/* Selective suspend: 1 if idle port may enter low-power suspend safely. */
int ehci_selective_suspend_decide(uint32_t idle_ms, int is_hid_wakeup_armed,
                                  int transfer_active);

#endif
