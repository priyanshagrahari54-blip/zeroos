#ifndef ZEROOS_TOUCHPAD_G560_CORE_H
#define ZEROOS_TOUCHPAD_G560_CORE_H

#include "types.h"

/*
 * Lenovo G560 PS/2 Touchpad Multitouch Core (Synaptics / ALPS / Elan).
 *
 * Complements kernel/mouse_core.h (3-byte relative PS/2 mouse) without
 * duplicating it:
 *  - Probe ID classifier for Synaptics, ALPS, and Elan laptop touchpads.
 *  - 6-byte Synaptics absolute packet framing/decode (13-bit X/Y, pressure Z,
 *    width/finger-count W, left/right physical buttons).
 *  - Edge palm-rejection filter (wide contact or heavy border pressure).
 *  - Integer-only 2-finger smooth scroll delta accumulator (glitch-guarded).
 */

enum touchpad_vendor {
    TP_VENDOR_UNKNOWN = 0,
    TP_VENDOR_SYNAPTICS,
    TP_VENDOR_ALPS,
    TP_VENDOR_ELAN
};

/* Standard Synaptics active surface margins used for palm rejection. */
#define TP_SYN_EDGE_LEFT_X     1800U
#define TP_SYN_EDGE_RIGHT_X    5400U
#define TP_SYN_PALM_MIN_W        11U
#define TP_SYN_PALM_EDGE_Z      100U
#define TP_SCROLL_JUMP_MAX      512

struct touchpad_abs_packet {
    uint16_t x;
    uint16_t y;
    uint8_t z;
    uint8_t w;
    uint8_t fingers;     /* 0 = lifted, 1/2/3 = estimated finger count */
    uint8_t btn_left;
    uint8_t btn_right;
    uint8_t palm;
};

struct touchpad_scroll_state {
    uint8_t active;
    uint8_t reserved[3];
    int32_t last_x;
    int32_t last_y;
    int32_t acc_x;
    int32_t acc_y;
    int32_t step_threshold;
};

/* Classify a 3-byte PS/2 touchpad ID probe reply. */
enum touchpad_vendor touchpad_classify_id(uint8_t b0, uint8_t b1, uint8_t b2);

/* Parse a 6-byte Synaptics absolute mode packet. Returns 0 on success, -1 invalid framing. */
int touchpad_parse_synaptics_abs(const uint8_t pkt[6],
                                 struct touchpad_abs_packet *out);

/* Elantech ETD0600 (HW v2/v3/v4) 6-byte absolute packet framing & decode. */
struct touchpad_elantech_v3_decoder {
    uint8_t buf[6];
    uint8_t idx;
    uint8_t reserved;
    uint32_t resync_drops;
};

int touchpad_elantech_hw_version(uint8_t fw_byte0, uint8_t fw_byte1, uint8_t fw_byte2);
int touchpad_parse_elantech_v3_abs(const uint8_t pkt[6],
                                   struct touchpad_abs_packet *out);
void touchpad_elantech_v3_init(struct touchpad_elantech_v3_decoder *dec);
/* Feed one IRQ12 byte; returns 1 when *out holds a valid 6-byte packet, 0 otherwise. */
int touchpad_elantech_v3_feed(struct touchpad_elantech_v3_decoder *dec,
                              uint8_t byte, struct touchpad_abs_packet *out);

/* Returns 1 if contact looks like an accidental palm rest. */
int touchpad_is_palm(uint16_t x, uint8_t z, uint8_t w);

/* Integer-only 2-finger scroll accumulator (no FP/SIMD). */
void touchpad_scroll_init(struct touchpad_scroll_state *st, int32_t step_threshold);
void touchpad_scroll_step(struct touchpad_scroll_state *st,
                          const struct touchpad_abs_packet *pkt,
                          int32_t *scroll_dx_out, int32_t *scroll_dy_out);

/* Modern multi-finger gesture classifier (3-finger swipes + pinch-to-zoom). */
enum touchpad_gesture {
    TP_GEST_NONE = 0,
    TP_GEST_SWIPE_LEFT,   /* 3-finger swipe left  -> next tab / window */
    TP_GEST_SWIPE_RIGHT,  /* 3-finger swipe right -> prev tab / window */
    TP_GEST_SWIPE_UP,     /* 3-finger swipe up    -> overview / task view */
    TP_GEST_SWIPE_DOWN,   /* 3-finger swipe down  -> minimize / show desktop */
    TP_GEST_PINCH_IN,     /* 2-finger pinch in    -> zoom out */
    TP_GEST_PINCH_OUT     /* 2-finger pinch out   -> zoom in */
};

struct touchpad_gesture_state {
    uint8_t active_fingers;
    uint8_t fired;
    uint16_t reserved;
    int32_t start_x;
    int32_t start_y;
    int32_t start_span;
    int32_t swipe_thresh;
    int32_t pinch_thresh;
};

void touchpad_gesture_init(struct touchpad_gesture_state *st,
                           int32_t swipe_thresh, int32_t pinch_thresh);
enum touchpad_gesture touchpad_gesture_step(struct touchpad_gesture_state *st,
                                            uint8_t fingers, int32_t x,
                                            int32_t y, int32_t finger_span);

/* --- Win7/10 Parity+: Ballistic Accel, Tap/Double-Tap & DWT Guard --- */
/* Pure-integer ballistic pointer acceleration (slow = exact, fast = flick). */
int32_t touchpad_accel_q8(int32_t delta, uint8_t sensitivity_pct);

/* Disable-While-Typing guard: returns 1 if touchpad click/tap should be ignored. */
int touchpad_dwt_should_suppress(uint64_t now_ms, uint64_t last_key_ms,
                                 uint32_t guard_ms);

enum touchpad_tap_event {
    TP_TAP_NONE = 0,
    TP_TAP_SINGLE,
    TP_TAP_DOUBLE
};

struct touchpad_tap_fsm {
    uint8_t  touching;
    uint8_t  reserved[3];
    uint64_t down_ms;
    uint64_t last_tap_ms;
};

void touchpad_tap_init(struct touchpad_tap_fsm *fsm);
enum touchpad_tap_event touchpad_tap_step(struct touchpad_tap_fsm *fsm,
                                          int finger_down, uint64_t now_ms);

/* --- Stage D1: Momentum / Inertia Scroll & Tap-and-Drag Hold FSM --- */
struct touchpad_inertia_state {
    int32_t vel_y_q8;       /* current vertical momentum (Q8) */
    uint8_t friction_q8;    /* e.g. 220/256 (~0.86 decay per tick) */
    uint8_t active;
    uint16_t reserved;
};

void touchpad_inertia_init(struct touchpad_inertia_state *st, uint8_t friction_q8);
/* Feed finger_down=1 with live scroll dy, or finger_down=0 to coast smoothly. */
int32_t touchpad_inertia_step(struct touchpad_inertia_state *st, int finger_down,
                              int32_t live_dy);

struct touchpad_tap_drag_fsm {
    uint8_t  state;        /* 0=idle, 1=first_down, 2=wait_second, 3=dragging */
    uint8_t  dragging;
    uint16_t reserved;
    uint64_t stamp_ms;
};

void touchpad_tap_drag_init(struct touchpad_tap_drag_fsm *fsm);
/* Returns 1 while dragging (left button logically held), 0 otherwise. */
int  touchpad_tap_drag_step(struct touchpad_tap_drag_fsm *fsm, int finger_down,
                            uint64_t now_ms);

#endif
