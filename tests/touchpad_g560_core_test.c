#include <assert.h>
#include <stdio.h>
#include "touchpad_g560_core.h"

static void encode_syn_abs(uint8_t pkt[6], uint16_t x, uint16_t y,
                           uint8_t z, uint8_t w, uint8_t bl, uint8_t br) {
    pkt[0] = (uint8_t)(0x80U | (((w >> 2) & 3U) << 4) | (((w >> 1) & 1U) << 2) |
                       ((br & 1U) << 1) | (bl & 1U));
    pkt[1] = (uint8_t)((((y >> 8) & 0x0FU) << 4) | ((x >> 8) & 0x0FU));
    pkt[2] = z;
    pkt[3] = (uint8_t)(0xC0U | (((y >> 12) & 1U) << 5) | (((x >> 12) & 1U) << 4) |
                       ((w & 1U) << 2));
    pkt[4] = (uint8_t)(x & 0xFFU);
    pkt[5] = (uint8_t)(y & 0xFFU);
}

int main(void) {
    /* 1. Probe ID classification. */
    assert(touchpad_classify_id(0x01U, 0x47U, 0x18U) == TP_VENDOR_SYNAPTICS);
    assert(touchpad_classify_id(0x73U, 0x02U, 0x64U) == TP_VENDOR_ALPS);
    assert(touchpad_classify_id(0x3CU, 0x03U, 0x00U) == TP_VENDOR_ELAN);
    assert(touchpad_classify_id(0x00U, 0x00U, 0x00U) == TP_VENDOR_UNKNOWN);

    /* 2. Synaptics 6-byte absolute decode & invalid framing rejection. */
    uint8_t pkt[6];
    struct touchpad_abs_packet p;
    encode_syn_abs(pkt, 3200U, 2500U, 60U, 4U, 1U, 0U);
    assert(touchpad_parse_synaptics_abs(pkt, &p) == 0);
    assert(p.x == 3200U && p.y == 2500U && p.z == 60U && p.w == 4U);
    assert(p.fingers == 1U && p.btn_left == 1U && p.btn_right == 0U && p.palm == 0U);
    pkt[0] ^= 0x80U;
    assert(touchpad_parse_synaptics_abs(pkt, &p) == -1);

    /* 3. Palm rejection (wide contact + high-pressure left/right edges). */
    encode_syn_abs(pkt, 3200U, 2500U, 50U, 12U, 0U, 0U);
    assert(touchpad_parse_synaptics_abs(pkt, &p) == 0 && p.palm == 1U);
    encode_syn_abs(pkt, 1200U, 2500U, 120U, 4U, 0U, 0U);
    assert(touchpad_parse_synaptics_abs(pkt, &p) == 0 && p.palm == 1U);

    /* 4. Two-finger smooth scroll accumulator + jump suppression. */
    struct touchpad_scroll_state sc;
    int32_t dx = 0, dy = 0;
    touchpad_scroll_init(&sc, 50);
    encode_syn_abs(pkt, 3000U, 2000U, 55U, 0U, 0U, 0U);
    assert(touchpad_parse_synaptics_abs(pkt, &p) == 0 && p.fingers == 2U);
    touchpad_scroll_step(&sc, &p, &dx, &dy);
    assert(dx == 0 && dy == 0);
    encode_syn_abs(pkt, 3010U, 2120U, 55U, 0U, 0U, 0U);
    assert(touchpad_parse_synaptics_abs(pkt, &p) == 0);
    touchpad_scroll_step(&sc, &p, &dx, &dy);
    assert(dx == 0 && dy == 2); /* 120 / 50 = 2 ticks, remainder 20 */
    encode_syn_abs(pkt, 3010U, 3500U, 55U, 0U, 0U, 0U); /* huge jump -> ignored */
    assert(touchpad_parse_synaptics_abs(pkt, &p) == 0);
    touchpad_scroll_step(&sc, &p, &dx, &dy);
    assert(dx == 0 && dy == 0);

    /* 5. Elantech ETD0600 (real Lenovo G560 20042 touchpad) v3 abs decode. */
    assert(touchpad_elantech_hw_version(0x05U, 0x06U, 0x01U) == 3);
    assert(touchpad_elantech_hw_version(0x02U, 0x08U, 0x00U) == 2);
    assert(touchpad_elantech_hw_version(0x06U, 0x00U, 0x01U) == 4);
    assert(touchpad_elantech_hw_version(0x00U, 0x00U, 0x00U) == 0);

    uint8_t epkt[6] = {
        (uint8_t)((1U << 6) | 0x08U | 0x01U), /* 1 finger, sync=0x08, left btn */
        0x04U, 0x20U,                        /* x = 0x420 = 1056 */
        0x08U,                               /* sync=0x08 */
        0x02U, 0x10U                         /* y = 0x210 = 528 */
    };
    assert(touchpad_parse_elantech_v3_abs(epkt, &p) == 0);
    assert(p.fingers == 1U && p.btn_left == 1U && p.btn_right == 0U);
    assert(p.x == 0x420U && p.y == 0x210U);
    epkt[3] = 0x00U; /* bad sync */
    assert(touchpad_parse_elantech_v3_abs(epkt, &p) == -1);

    /* 6. Streaming Elantech v3 decoder with noise-byte resync recovery. */
    struct touchpad_elantech_v3_decoder edec;
    touchpad_elantech_v3_init(&edec);
    epkt[3] = 0x08U; /* restore valid byte 3 sync */
    assert(touchpad_elantech_v3_feed(&edec, 0x00U, &p) == 0); /* garbage dropped */
    assert(edec.resync_drops == 1U && edec.idx == 0U);
    for (int i = 0; i < 5; ++i)
        assert(touchpad_elantech_v3_feed(&edec, epkt[i], &p) == 0);
    assert(touchpad_elantech_v3_feed(&edec, epkt[5], &p) == 1);
    assert(p.x == 0x420U && p.y == 0x210U && p.fingers == 1U && p.btn_left == 1U);
    /* Corrupted byte 3 resets index immediately. */
    assert(touchpad_elantech_v3_feed(&edec, epkt[0], &p) == 0);
    assert(touchpad_elantech_v3_feed(&edec, epkt[1], &p) == 0);
    assert(touchpad_elantech_v3_feed(&edec, epkt[2], &p) == 0);
    assert(touchpad_elantech_v3_feed(&edec, 0x00U, &p) == 0);
    assert(edec.idx == 0U && edec.resync_drops == 2U);

    /* 7. Modern multi-finger gestures (3-finger swipes + 2-finger pinch-to-zoom). */
    struct touchpad_gesture_state gs;
    touchpad_gesture_init(&gs, 150, 100);
    assert(touchpad_gesture_step(&gs, 3U, 500, 300, 0) == TP_GEST_NONE);
    assert(touchpad_gesture_step(&gs, 3U, 680, 310, 0) == TP_GEST_SWIPE_RIGHT);
    assert(touchpad_gesture_step(&gs, 3U, 900, 310, 0) == TP_GEST_NONE); /* single-fire latch */
    assert(touchpad_gesture_step(&gs, 0U, 0, 0, 0) == TP_GEST_NONE);
    assert(touchpad_gesture_step(&gs, 3U, 500, 300, 0) == TP_GEST_NONE);
    assert(touchpad_gesture_step(&gs, 3U, 500, 120, 0) == TP_GEST_SWIPE_DOWN);
    assert(touchpad_gesture_step(&gs, 2U, 400, 300, 200) == TP_GEST_NONE);
    assert(touchpad_gesture_step(&gs, 2U, 400, 300, 320) == TP_GEST_PINCH_OUT);
    assert(touchpad_gesture_step(&gs, 0U, 0, 0, 0) == TP_GEST_NONE);
    assert(touchpad_gesture_step(&gs, 2U, 400, 300, 320) == TP_GEST_NONE);
    assert(touchpad_gesture_step(&gs, 2U, 400, 300, 200) == TP_GEST_PINCH_IN);

    /* Ballistic pointer accel, DWT guard & single/double-tap FSM. */
    assert(touchpad_accel_q8(1, 100U) == 1);
    assert(touchpad_accel_q8(12, 100U) > 20);
    assert(touchpad_accel_q8(-12, 100U) == -touchpad_accel_q8(12, 100U));
    assert(touchpad_dwt_should_suppress(1100U, 1000U, 250U) == 1);
    assert(touchpad_dwt_should_suppress(1300U, 1000U, 250U) == 0);

    struct touchpad_tap_fsm tf;
    touchpad_tap_init(&tf);
    assert(touchpad_tap_step(&tf, 1, 1000U) == TP_TAP_NONE);
    assert(touchpad_tap_step(&tf, 0, 1080U) == TP_TAP_SINGLE);
    assert(touchpad_tap_step(&tf, 1, 1200U) == TP_TAP_NONE);
    assert(touchpad_tap_step(&tf, 0, 1260U) == TP_TAP_DOUBLE);

    /* Stage D1: momentum/inertia scroll decay & tap-and-drag hold FSM. */
    struct touchpad_inertia_state inh;
    touchpad_inertia_init(&inh, 200U);
    assert(touchpad_inertia_step(&inh, 1, 16) == 16);
    int32_t c1 = touchpad_inertia_step(&inh, 0, 0);
    int32_t c2 = touchpad_inertia_step(&inh, 0, 0);
    assert(c1 > 0 && c2 > 0 && c2 < c1); /* smooth decay */
    assert(touchpad_inertia_step(&inh, 1, 0) == 0 && inh.active == 0U);

    struct touchpad_tap_drag_fsm td;
    touchpad_tap_drag_init(&td);
    assert(touchpad_tap_drag_step(&td, 1, 1000U) == 0);
    assert(touchpad_tap_drag_step(&td, 0, 1090U) == 0);
    assert(touchpad_tap_drag_step(&td, 1, 1200U) == 1); /* drag engaged! */
    assert(touchpad_tap_drag_step(&td, 1, 1600U) == 1);
    assert(touchpad_tap_drag_step(&td, 0, 1700U) == 0); /* release */

    puts("touchpad-g560-core-test: PASS");
    return 0;
}
