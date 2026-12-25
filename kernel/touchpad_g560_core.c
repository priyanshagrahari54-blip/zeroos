#include "touchpad_g560_core.h"

enum touchpad_vendor touchpad_classify_id(uint8_t b0, uint8_t b1, uint8_t b2) {
    (void)b2;
    if (b1 == 0x47U)
        return TP_VENDOR_SYNAPTICS;
    if ((b0 == 0x73U || b0 == 0x63U) && b1 == 0x02U)
        return TP_VENDOR_ALPS;
    if (b0 == 0x3CU && b1 == 0x03U)
        return TP_VENDOR_ELAN;
    return TP_VENDOR_UNKNOWN;
}

int touchpad_is_palm(uint16_t x, uint8_t z, uint8_t w) {
    if (w >= TP_SYN_PALM_MIN_W && z >= 30U)
        return 1;
    if ((x < TP_SYN_EDGE_LEFT_X || x > TP_SYN_EDGE_RIGHT_X) &&
        z >= TP_SYN_PALM_EDGE_Z)
        return 1;
    return 0;
}

int touchpad_parse_synaptics_abs(const uint8_t pkt[6],
                                 struct touchpad_abs_packet *out) {
    if (!pkt || !out)
        return -1;
    /* Mandatory Synaptics absolute framing bits (Synaptics Interfacing Guide). */
    if ((pkt[0] & 0xC8U) != 0x80U || (pkt[3] & 0xC8U) != 0xC0U)
        return -1;

    uint16_t x = (uint16_t)(((uint16_t)(pkt[3] & 0x10U) << 8) |
                            ((uint16_t)(pkt[1] & 0x0FU) << 8) |
                            (uint16_t)pkt[4]);
    uint16_t y = (uint16_t)(((uint16_t)(pkt[3] & 0x20U) << 7) |
                            ((uint16_t)(pkt[1] & 0xF0U) << 4) |
                            (uint16_t)pkt[5]);
    uint8_t z = pkt[2];
    uint8_t w = (uint8_t)(((pkt[0] & 0x30U) >> 2) |
                          ((pkt[0] & 0x04U) >> 1) |
                          ((pkt[3] & 0x04U) >> 2));

    uint8_t fingers = 0U;
    if (z > 0U) {
        if (w == 0U)
            fingers = 2U;
        else if (w == 1U)
            fingers = 3U;
        else
            fingers = 1U;
    }

    out->x = x;
    out->y = y;
    out->z = z;
    out->w = w;
    out->fingers = fingers;
    out->btn_left = (uint8_t)(pkt[0] & 0x01U);
    out->btn_right = (uint8_t)((pkt[0] >> 1) & 0x01U);
    out->palm = (uint8_t)(z > 0U ? touchpad_is_palm(x, z, w) : 0);
    return 0;
}

/* Classify Elantech ETD0600 PS/2 firmware version reply (GET_FW_VERSION 0x01). */
int touchpad_elantech_hw_version(uint8_t fw_byte0, uint8_t fw_byte1, uint8_t fw_byte2) {
    uint32_t fw = ((uint32_t)fw_byte0 << 16) | ((uint32_t)fw_byte1 << 8) | fw_byte2;
    if ((fw & 0x0F0000U) == 0x020000U && fw != 0x020030U && fw != 0x020022U)
        return 2;
    if ((fw & 0x0F0000U) == 0x050000U)
        return 3; /* Typical Lenovo G560 ETD0600 (HW v3) */
    if ((fw & 0x0F0000U) == 0x060000U || (fw & 0x0F0000U) == 0x070000U ||
        (fw & 0x0F0000U) == 0x080000U)
        return 4;
    return 0;
}

/* Parse a 6-byte Elantech HW v3 (ETD0600) head absolute packet. */
int touchpad_parse_elantech_v3_abs(const uint8_t pkt[6],
                                   struct touchpad_abs_packet *out) {
    if (!pkt || !out)
        return -1;
    /* Elantech v3 sync bits: pkt[0] bit 2 = 0, bit 3 = 1; pkt[3] bit 3 = 1. */
    if ((pkt[0] & 0x0CU) != 0x08U || (pkt[3] & 0x0CU) != 0x08U)
        return -1;
    uint8_t fingers = (uint8_t)((pkt[0] & 0xC0U) >> 6);
    uint16_t x = (uint16_t)(((uint16_t)(pkt[1] & 0x0FU) << 8) | (uint16_t)pkt[2]);
    uint16_t y = (uint16_t)(((uint16_t)(pkt[4] & 0x0FU) << 8) | (uint16_t)pkt[5]);
    out->x = x;
    out->y = y;
    out->z = fingers ? 64U : 0U;
    out->w = fingers ? 4U : 0U;
    out->fingers = fingers;
    out->btn_left = (uint8_t)(pkt[0] & 0x01U);
    out->btn_right = (uint8_t)((pkt[0] >> 1) & 0x01U);
    out->palm = 0U;
    return 0;
}

void touchpad_elantech_v3_init(struct touchpad_elantech_v3_decoder *dec) {
    if (!dec)
        return;
    for (uint32_t i = 0; i < 6U; ++i)
        dec->buf[i] = 0U;
    dec->idx = 0U;
    dec->reserved = 0U;
    dec->resync_drops = 0U;
}

int touchpad_elantech_v3_feed(struct touchpad_elantech_v3_decoder *dec,
                              uint8_t byte, struct touchpad_abs_packet *out) {
    if (!dec || !out)
        return 0;
    /* Byte 0 sync: bits [3:2] == 10b (0x08). */
    if (dec->idx == 0U && (byte & 0x0CU) != 0x08U) {
        dec->resync_drops++;
        return 0;
    }
    /* Byte 3 sync: bits [3:2] == 10b (0x08). */
    if (dec->idx == 3U && (byte & 0x0CU) != 0x08U) {
        dec->resync_drops++;
        dec->idx = 0U;
        return 0;
    }
    dec->buf[dec->idx++] = byte;
    if (dec->idx < 6U)
        return 0;
    dec->idx = 0U;
    if (touchpad_parse_elantech_v3_abs(dec->buf, out) != 0) {
        dec->resync_drops++;
        return 0;
    }
    return 1;
}

void touchpad_scroll_init(struct touchpad_scroll_state *st, int32_t step_threshold) {
    if (!st)
        return;
    st->active = 0U;
    st->reserved[0] = st->reserved[1] = st->reserved[2] = 0U;
    st->last_x = 0;
    st->last_y = 0;
    st->acc_x = 0;
    st->acc_y = 0;
    st->step_threshold = step_threshold > 0 ? step_threshold : 64;
}

void touchpad_scroll_step(struct touchpad_scroll_state *st,
                          const struct touchpad_abs_packet *pkt,
                          int32_t *scroll_dx_out, int32_t *scroll_dy_out) {
    if (scroll_dx_out) *scroll_dx_out = 0;
    if (scroll_dy_out) *scroll_dy_out = 0;
    if (!st || !pkt || pkt->palm || pkt->fingers != 2U) {
        if (st) {
            st->active = 0U;
            st->acc_x = 0;
            st->acc_y = 0;
        }
        return;
    }
    if (!st->active) {
        st->active = 1U;
        st->last_x = (int32_t)pkt->x;
        st->last_y = (int32_t)pkt->y;
        return;
    }
    int32_t dx = (int32_t)pkt->x - st->last_x;
    int32_t dy = (int32_t)pkt->y - st->last_y;
    st->last_x = (int32_t)pkt->x;
    st->last_y = (int32_t)pkt->y;

    if (dx > TP_SCROLL_JUMP_MAX || dx < -TP_SCROLL_JUMP_MAX ||
        dy > TP_SCROLL_JUMP_MAX || dy < -TP_SCROLL_JUMP_MAX)
        return;

    st->acc_x += dx;
    st->acc_y += dy;
    int32_t step = st->step_threshold > 0 ? st->step_threshold : 64;
    int32_t out_x = st->acc_x / step;
    int32_t out_y = st->acc_y / step;
    st->acc_x -= out_x * step;
    st->acc_y -= out_y * step;
    if (scroll_dx_out) *scroll_dx_out = out_x;
    if (scroll_dy_out) *scroll_dy_out = out_y;
}

void touchpad_gesture_init(struct touchpad_gesture_state *st,
                           int32_t swipe_thresh, int32_t pinch_thresh) {
    if (!st) return;
    st->active_fingers = 0U;
    st->fired = 0U;
    st->reserved = 0U;
    st->start_x = 0;
    st->start_y = 0;
    st->start_span = 0;
    st->swipe_thresh = (swipe_thresh > 0) ? swipe_thresh : 180;
    st->pinch_thresh = (pinch_thresh > 0) ? pinch_thresh : 120;
}

enum touchpad_gesture touchpad_gesture_step(struct touchpad_gesture_state *st,
                                            uint8_t fingers, int32_t x,
                                            int32_t y, int32_t finger_span) {
    if (!st) return TP_GEST_NONE;
    if (fingers < 2U) {
        st->active_fingers = 0U;
        st->fired = 0U;
        return TP_GEST_NONE;
    }
    if (st->active_fingers != fingers) {
        st->active_fingers = fingers;
        st->fired = 0U;
        st->start_x = x;
        st->start_y = y;
        st->start_span = finger_span;
        return TP_GEST_NONE;
    }
    if (st->fired)
        return TP_GEST_NONE;

    if (fingers == 3U) {
        int32_t dx = x - st->start_x;
        int32_t dy = y - st->start_y;
        int32_t adx = (dx >= 0) ? dx : -dx;
        int32_t ady = (dy >= 0) ? dy : -dy;
        if (adx >= st->swipe_thresh && adx >= ady) {
            st->fired = 1U;
            return (dx > 0) ? TP_GEST_SWIPE_RIGHT : TP_GEST_SWIPE_LEFT;
        }
        if (ady >= st->swipe_thresh && ady > adx) {
            st->fired = 1U;
            return (dy > 0) ? TP_GEST_SWIPE_UP : TP_GEST_SWIPE_DOWN;
        }
    } else if (fingers == 2U && finger_span > 0 && st->start_span > 0) {
        int32_t ds = finger_span - st->start_span;
        if (ds >= st->pinch_thresh) {
            st->fired = 1U;
            return TP_GEST_PINCH_OUT;
        }
        if (ds <= -st->pinch_thresh) {
            st->fired = 1U;
            return TP_GEST_PINCH_IN;
        }
    }
    return TP_GEST_NONE;
}

int32_t touchpad_accel_q8(int32_t delta, uint8_t sensitivity_pct)
{
    int32_t mag = (delta < 0) ? -delta : delta;
    int32_t gain_q8;
    int32_t out;
    if (delta == 0) {
        return 0;
    }
    if (sensitivity_pct == 0U) {
        sensitivity_pct = 100U;
    }
    /* Precision at small delta (<3), smooth quadratic ramp on fast flicks. */
    if (mag <= 2) {
        gain_q8 = 256;
    } else if (mag <= 8) {
        gain_q8 = 256 + (mag - 2) * 32;
    } else {
        gain_q8 = 448 + (mag - 8) * 16;
        if (gain_q8 > 768) {
            gain_q8 = 768; /* 3.0x max safe cap */
        }
    }
    out = (delta * gain_q8) / 256;
    out = (out * (int32_t)sensitivity_pct) / 100;
    return out;
}

int touchpad_dwt_should_suppress(uint64_t now_ms, uint64_t last_key_ms,
                                 uint32_t guard_ms)
{
    if (last_key_ms == 0ULL || now_ms < last_key_ms) {
        return 0;
    }
    return ((now_ms - last_key_ms) < (uint64_t)guard_ms) ? 1 : 0;
}

void touchpad_tap_init(struct touchpad_tap_fsm *fsm)
{
    if (!fsm) {
        return;
    }
    fsm->touching = 0U;
    fsm->reserved[0] = 0U;
    fsm->reserved[1] = 0U;
    fsm->reserved[2] = 0U;
    fsm->down_ms = 0ULL;
    fsm->last_tap_ms = 0ULL;
}

enum touchpad_tap_event touchpad_tap_step(struct touchpad_tap_fsm *fsm,
                                          int finger_down, uint64_t now_ms)
{
    if (!fsm) {
        return TP_TAP_NONE;
    }
    if (finger_down && !fsm->touching) {
        fsm->touching = 1U;
        fsm->down_ms = now_ms;
        return TP_TAP_NONE;
    }
    if (!finger_down && fsm->touching) {
        uint64_t dur = (now_ms >= fsm->down_ms) ? (now_ms - fsm->down_ms) : 0ULL;
        fsm->touching = 0U;
        if (dur > 0ULL && dur <= 180ULL) {
            if (fsm->last_tap_ms != 0ULL && now_ms >= fsm->last_tap_ms &&
                (now_ms - fsm->last_tap_ms) <= 320ULL) {
                fsm->last_tap_ms = 0ULL;
                return TP_TAP_DOUBLE;
            }
            fsm->last_tap_ms = now_ms;
            return TP_TAP_SINGLE;
        }
    }
    return TP_TAP_NONE;
}

void touchpad_inertia_init(struct touchpad_inertia_state *st, uint8_t friction_q8)
{
    if (!st) {
        return;
    }
    st->vel_y_q8 = 0;
    st->friction_q8 = (friction_q8 == 0U || friction_q8 >= 255U) ? 220U : friction_q8;
    st->active = 0U;
    st->reserved = 0U;
}

int32_t touchpad_inertia_step(struct touchpad_inertia_state *st, int finger_down,
                              int32_t live_dy)
{
    int32_t out_dy;
    if (!st) {
        return live_dy;
    }
    if (finger_down) {
        st->vel_y_q8 = live_dy * 256;
        st->active = (live_dy != 0) ? 1U : 0U;
        return live_dy;
    }
    if (!st->active) {
        return 0;
    }
    out_dy = st->vel_y_q8 / 256;
    st->vel_y_q8 = (st->vel_y_q8 * (int32_t)st->friction_q8) / 256;
    if (st->vel_y_q8 > -128 && st->vel_y_q8 < 128) {
        st->vel_y_q8 = 0;
        st->active = 0U;
    }
    return out_dy;
}

void touchpad_tap_drag_init(struct touchpad_tap_drag_fsm *fsm)
{
    if (!fsm) {
        return;
    }
    fsm->state = 0U;
    fsm->dragging = 0U;
    fsm->reserved = 0U;
    fsm->stamp_ms = 0ULL;
}

int touchpad_tap_drag_step(struct touchpad_tap_drag_fsm *fsm, int finger_down,
                           uint64_t now_ms)
{
    if (!fsm) {
        return 0;
    }
    switch (fsm->state) {
    case 0U: /* idle */
        if (finger_down) {
            fsm->state = 1U;
            fsm->stamp_ms = now_ms;
        }
        fsm->dragging = 0U;
        break;
    case 1U: /* first tap down */
        if (!finger_down) {
            if (now_ms >= fsm->stamp_ms && (now_ms - fsm->stamp_ms) <= 180ULL) {
                fsm->state = 2U;
                fsm->stamp_ms = now_ms;
            } else {
                fsm->state = 0U;
            }
        }
        fsm->dragging = 0U;
        break;
    case 2U: /* waiting for second touch within 280 ms */
        if (finger_down) {
            if (now_ms >= fsm->stamp_ms && (now_ms - fsm->stamp_ms) <= 280ULL) {
                fsm->state = 3U;
                fsm->dragging = 1U;
            } else {
                fsm->state = 1U;
                fsm->stamp_ms = now_ms;
                fsm->dragging = 0U;
            }
        } else if (now_ms >= fsm->stamp_ms && (now_ms - fsm->stamp_ms) > 280ULL) {
            fsm->state = 0U;
            fsm->dragging = 0U;
        }
        break;
    case 3U: /* dragging */
        if (!finger_down) {
            fsm->state = 0U;
            fsm->dragging = 0U;
        } else {
            fsm->dragging = 1U;
        }
        break;
    default:
        fsm->state = 0U;
        fsm->dragging = 0U;
        break;
    }
    return (int)fsm->dragging;
}
