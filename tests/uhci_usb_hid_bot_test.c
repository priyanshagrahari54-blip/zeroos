#include <assert.h>
#include <stdio.h>
#include "uhci_usb_hid_bot.h"

int main(void) {
    assert(sizeof(struct uhci_td) == 16U);
    assert(sizeof(struct usb_bot_cbw) == 31U);
    assert(sizeof(struct usb_bot_csw) == 13U);

    /* 1. UHCI PORTSC & TD builder (32-bit DMA guard). */
    assert(uhci_port_connected(UHCI_PORTSC_CONNECT | UHCI_PORTSC_LOWSPEED) == 1);
    assert(uhci_port_lowspeed(UHCI_PORTSC_CONNECT | UHCI_PORTSC_LOWSPEED) == 1);
    struct uhci_td td;
    assert(uhci_td_build(&td, 0U, UHCI_TD_PID_IN, 3U, 1U, 1U,
                         0x200000ULL, 8U, 1) == 0);
    assert(td.link_ptr == UHCI_TD_TERMINATE);
    assert((td.token & 0xFFU) == UHCI_TD_PID_IN);
    assert(((td.token >> 21) & 0x7FFU) == 7U); /* maxlen = len - 1 */
    assert(uhci_td_build(&td, 0U, UHCI_TD_PID_IN, 1U, 1U, 0U,
                         0x100000000ULL, 8U, 0) == -1);

    /* 2. HID boot keyboard & mouse decoders. */
    uint8_t kbd_raw[8] = {0x02U, 0x00U, 0x04U, 0x05U, 0U, 0U, 0U, 0U};
    struct hid_kbd_report kr;
    assert(hid_decode_kbd_boot(kbd_raw, &kr) == 0);
    assert(kr.modifiers == 0x02U && kr.key_count == 2U && kr.rollover_error == 0U);
    kbd_raw[2] = HID_KBD_ROLLOVER_ERR;
    assert(hid_decode_kbd_boot(kbd_raw, &kr) == 0 && kr.rollover_error == 1U);

    uint8_t ms_raw[3] = {0x01U, 0xFBU, 0x0AU}; /* left btn, dx=-5, dy=+10 */
    struct hid_mouse_report mr;
    assert(hid_decode_mouse_boot(ms_raw, &mr) == 0);
    assert(mr.buttons == 1U && mr.dx == -5 && mr.dy == 10);

    /* 3. USB Mass-Storage BOT CBW/CSW + SCSI READ (10). */
    struct usb_bot_cbw cbw;
    assert(usb_bot_build_read10_cbw(&cbw, 0x1234U, 0U, 0x00010203U, 4U, 512U) == 0);
    assert(cbw.signature == USB_BOT_CBW_SIGNATURE && cbw.data_len == 2048U);
    assert(cbw.cb[0] == 0x28U && cbw.cb[2] == 0x00U && cbw.cb[3] == 0x01U &&
           cbw.cb[4] == 0x02U && cbw.cb[5] == 0x03U && cbw.cb[8] == 0x04U);

    struct usb_bot_csw csw = {USB_BOT_CSW_SIGNATURE, 0x1234U, 0U, 0U};
    uint32_t residue = 99U;
    assert(usb_bot_validate_csw(&csw, 0x1234U, &residue) == 0 && residue == 0U);
    assert(usb_bot_validate_csw(&csw, 0x9999U, &residue) == -1);
    csw.status = 1U;
    assert(usb_bot_validate_csw(&csw, 0x1234U, &residue) == -1);

    puts("uhci-usb-hid-bot-test: PASS");
    return 0;
}
