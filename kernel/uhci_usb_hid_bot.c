#include "uhci_usb_hid_bot.h"

int uhci_port_connected(uint16_t portsc) {
    return (portsc & UHCI_PORTSC_CONNECT) != 0U;
}

int uhci_port_lowspeed(uint16_t portsc) {
    return (portsc & UHCI_PORTSC_LOWSPEED) != 0U;
}

int uhci_td_build(struct uhci_td *td, uint32_t next_phys, uint8_t pid,
                  uint8_t dev_addr, uint8_t endpoint, uint8_t toggle,
                  uint64_t buf_phys, uint16_t length, int lowspeed) {
    if (!td || length > 1280U)
        return -1;
    if (length > 0U && (buf_phys >= 0x100000000ULL ||
                        length > 0x100000000ULL - buf_phys))
        return -1;
    if (pid != UHCI_TD_PID_OUT && pid != UHCI_TD_PID_IN && pid != UHCI_TD_PID_SETUP)
        return -1;

    td->link_ptr = next_phys ? ((next_phys & 0xFFFFFFF0U) | UHCI_TD_DEPTH_FIRST)
                             : UHCI_TD_TERMINATE;
    uint32_t ctrl = UHCI_TD_STATUS_ACTIVE | (3U << 27); /* C_ERR = 3 */
    if (lowspeed)
        ctrl |= (1U << 26); /* LS */
    td->ctrl_sts = ctrl;

    uint32_t maxlen = length == 0U ? 0x7FFU : (uint32_t)(length - 1U);
    td->token = ((maxlen & 0x7FFU) << 21) |
                ((uint32_t)(toggle & 1U) << 19) |
                ((uint32_t)(endpoint & 0x0FU) << 15) |
                ((uint32_t)(dev_addr & 0x7FU) << 8) |
                (uint32_t)pid;
    td->buf_ptr = length ? (uint32_t)buf_phys : 0U;
    return 0;
}

int hid_decode_kbd_boot(const uint8_t raw[8], struct hid_kbd_report *out) {
    if (!raw || !out)
        return -1;
    out->modifiers = raw[0];
    out->rollover_error = 0U;
    out->key_count = 0U;
    for (uint32_t i = 0U; i < 6U; ++i) {
        uint8_t k = raw[2U + i];
        out->keys[i] = k;
        if (k == HID_KBD_ROLLOVER_ERR)
            out->rollover_error = 1U;
        else if (k != 0U)
            out->key_count++;
    }
    return 0;
}

int hid_decode_mouse_boot(const uint8_t raw[3], struct hid_mouse_report *out) {
    if (!raw || !out)
        return -1;
    out->buttons = (uint8_t)(raw[0] & 0x07U);
    out->dx = (int8_t)raw[1];
    out->dy = (int8_t)raw[2];
    return 0;
}

int usb_bot_build_read10_cbw(struct usb_bot_cbw *cbw, uint32_t tag, uint8_t lun,
                             uint32_t lba, uint16_t blocks, uint32_t block_size) {
    if (!cbw || !blocks || !block_size || lun > 15U)
        return -1;
    if ((uint64_t)blocks * (uint64_t)block_size > 0xFFFFFFFFULL)
        return -1;
    for (uint32_t i = 0U; i < 16U; ++i)
        cbw->cb[i] = 0U;
    cbw->signature = USB_BOT_CBW_SIGNATURE;
    cbw->tag = tag;
    cbw->data_len = (uint32_t)blocks * block_size;
    cbw->flags = USB_BOT_FLAG_IN;
    cbw->lun = lun;
    cbw->cb_len = 10U;
    /* SCSI READ (10): opcode 0x28, big-endian LBA + transfer length. */
    cbw->cb[0] = 0x28U;
    cbw->cb[2] = (uint8_t)(lba >> 24);
    cbw->cb[3] = (uint8_t)(lba >> 16);
    cbw->cb[4] = (uint8_t)(lba >> 8);
    cbw->cb[5] = (uint8_t)(lba);
    cbw->cb[7] = (uint8_t)(blocks >> 8);
    cbw->cb[8] = (uint8_t)(blocks);
    return 0;
}

int usb_bot_validate_csw(const struct usb_bot_csw *csw, uint32_t expected_tag,
                         uint32_t *residue_out) {
    if (!csw || csw->signature != USB_BOT_CSW_SIGNATURE)
        return -1;
    if (csw->tag != expected_tag || csw->status != USB_BOT_STATUS_PASS)
        return -1;
    if (residue_out)
        *residue_out = csw->residue;
    return 0;
}
