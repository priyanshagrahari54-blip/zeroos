#ifndef ZEROOS_UHCI_USB_HID_BOT_H
#define ZEROOS_UHCI_USB_HID_BOT_H

#include "types.h"

/*
 * USB 1.1 UHCI Companion + HID Boot Protocol + Mass-Storage BOT Core.
 *
 * Complements kernel/ehci_core.h and kernel/usb_core.h with zero duplication:
 *  - UHCI (8086:3B36..3B3B) 16-byte TD builder (< 4 GiB DMA safe) + PORTSC decode.
 *  - USB HID boot keyboard (8B) & mouse (3B) report decoders.
 *  - USB Mass-Storage Bulk-Only Transport (BOT): 31B CBW ("USBC"), 13B CSW
 *    ("USBS") validator, and SCSI READ (10) 10-byte CDB builder.
 */

/* UHCI PORTSC bits (Intel UHCI 1.1 Design Guide). */
#define UHCI_PORTSC_CONNECT   (1U << 0)
#define UHCI_PORTSC_ENABLE    (1U << 2)
#define UHCI_PORTSC_LOWSPEED  (1U << 8)
#define UHCI_PORTSC_RESET     (1U << 9)

/* UHCI TD link/control/token constants. */
#define UHCI_TD_TERMINATE     (1U << 0)
#define UHCI_TD_DEPTH_FIRST   (1U << 2)
#define UHCI_TD_STATUS_ACTIVE (1U << 23)
#define UHCI_TD_PID_OUT       0xE1U
#define UHCI_TD_PID_IN        0x69U
#define UHCI_TD_PID_SETUP     0x2DU

#pragma pack(push, 1)
struct ZEROOS_ALIGN_STRUCT(16) uhci_td {
    uint32_t link_ptr;
    uint32_t ctrl_sts;
    uint32_t token;
    uint32_t buf_ptr;
};
#pragma pack(pop)

/* HID boot protocol reports. */
#define HID_KBD_ROLLOVER_ERR  0x01U

struct hid_kbd_report {
    uint8_t modifiers;
    uint8_t rollover_error;
    uint8_t key_count;
    uint8_t keys[6];
};

struct hid_mouse_report {
    uint8_t buttons;
    int8_t dx;
    int8_t dy;
};

/* USB Mass-Storage Bulk-Only Transport (BOT) signatures & structs. */
#define USB_BOT_CBW_SIGNATURE 0x43425355U /* "USBC" */
#define USB_BOT_CSW_SIGNATURE 0x53425355U /* "USBS" */
#define USB_BOT_FLAG_IN       0x80U
#define USB_BOT_FLAG_OUT      0x00U
#define USB_BOT_STATUS_PASS   0x00U

#pragma pack(push, 1)
struct usb_bot_cbw {
    uint32_t signature;
    uint32_t tag;
    uint32_t data_len;
    uint8_t flags;
    uint8_t lun;
    uint8_t cb_len;
    uint8_t cb[16];
};

struct usb_bot_csw {
    uint32_t signature;
    uint32_t tag;
    uint32_t residue;
    uint8_t status;
};
#pragma pack(pop)

/* UHCI helpers. */
int uhci_port_connected(uint16_t portsc);
int uhci_port_lowspeed(uint16_t portsc);
int uhci_td_build(struct uhci_td *td, uint32_t next_phys, uint8_t pid,
                  uint8_t dev_addr, uint8_t endpoint, uint8_t toggle,
                  uint64_t buf_phys, uint16_t length, int lowspeed);

/* HID boot decoders. */
int hid_decode_kbd_boot(const uint8_t raw[8], struct hid_kbd_report *out);
int hid_decode_mouse_boot(const uint8_t raw[3], struct hid_mouse_report *out);

/* USB Mass-Storage BOT + SCSI READ (10). */
int usb_bot_build_read10_cbw(struct usb_bot_cbw *cbw, uint32_t tag, uint8_t lun,
                             uint32_t lba, uint16_t blocks, uint32_t block_size);
int usb_bot_validate_csw(const struct usb_bot_csw *csw, uint32_t expected_tag,
                         uint32_t *residue_out);

#endif
