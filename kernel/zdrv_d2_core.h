#ifndef ZEROOS_ZDRV_D2_CORE_H
#define ZEROOS_ZDRV_D2_CORE_H

#include "types.h"

/* ============================================================================
 * ZeroOS Stage D2 Driver Core (54th core — Connectivity, USB Classes & Power)
 *
 * Pure integer, zero-heap, zero-FP/SIMD (-mgeneral-regs-only, -nostdinc).
 *
 *   1. Wi-Fi WPA2-PSK (IEEE 802.11i) EAPOL-Key parser, monotonic replay-counter
 *      guard, constant-time MIC compare & 4-way handshake FSM.
 *      (Honest note: live RF TX/RX awaits user-supplied brcmsmac blob +
 *       HMAC-SHA1/AES-CCMP key schedule wiring in Stage D4.)
 *   2. USB Tethering (CDC-ECM / CDC-NCM / RNDIS) classifier + 44-byte
 *      RNDIS_PACKET_MSG encoder/decoder.
 *   3. USB Gamepad (XInput 0xFF/0x5D/0x01) 20-byte report parser + deadzone.
 *   4. CPU EIST (IA32_PERF_CTL P-State) & C-State idle governor (P6100 7x..15x)
 *      + deterministic S3 suspend/resume driver save/restore FSM.
 * ============================================================================ */

/* ---- 1. Wi-Fi WPA2-PSK EAPOL-Key & 4-Way Handshake FSM ---- */

#define ZWPA_KEY_INFO_TYPE_MASK   0x0007U
#define ZWPA_KEY_INFO_PAIRWISE    (1U << 3)
#define ZWPA_KEY_INFO_INSTALL     (1U << 6)
#define ZWPA_KEY_INFO_ACK         (1U << 7)
#define ZWPA_KEY_INFO_MIC         (1U << 8)
#define ZWPA_KEY_INFO_SECURE      (1U << 9)

enum zwpa_state {
    ZWPA_ST_IDLE = 0,
    ZWPA_ST_WAIT_M1,
    ZWPA_ST_WAIT_M3,
    ZWPA_ST_INSTALLED,
    ZWPA_ST_ERROR
};

struct zwpa_eapol_key {
    uint8_t  desc_type;     /* 2 = RSN (WPA2) */
    uint16_t key_info;
    uint16_t key_length;
    uint64_t replay_counter;
    uint8_t  nonce[32];
    uint8_t  mic[16];
    uint16_t key_data_len;
};

struct zwpa_hs_ctx {
    uint8_t  state;
    uint8_t  replay_primed;
    uint16_t errors;
    uint64_t last_replay;
    uint8_t  anonce[32];
    uint8_t  snonce[32];
    uint8_t  ptk_installed;
    uint8_t  gtk_installed;
    uint16_t reserved;
};

/* Parse wire-format IEEE 802.11i EAPOL-Key body (95+ bytes). */
int zwpa_parse_eapol_key(const uint8_t *buf, uint32_t len,
                         struct zwpa_eapol_key *out);
/* Constant-time 16-byte MIC equality check (returns 1 if equal, 0 else). */
int zwpa_mic_equal_ct(const uint8_t a[16], const uint8_t b[16]);
void zwpa_hs_init(struct zwpa_hs_ctx *ctx, const uint8_t snonce[32]);
/* Advance 4-way handshake FSM on validated EAPOL-Key RX frame.
 * Sets *tx_msg_out to 2 (send M2) or 4 (send M4), or 0 if none. */
int zwpa_hs_on_rx(struct zwpa_hs_ctx *ctx, const struct zwpa_eapol_key *rx,
                  int mic_verified, uint8_t *tx_msg_out);

/* ---- 2. USB Tethering (CDC-ECM / CDC-NCM / RNDIS) ---- */

#define ZRNDIS_MSG_PACKET      0x00000001U
#define ZRNDIS_HDR_LEN         44U
#define ZRNDIS_DATA_OFF        36U /* Offset from byte 8 (44 - 8) */
#define ZRNDIS_MAX_ETH_FRAME   1518U

enum zusb_net_kind {
    ZUSB_NET_NONE = 0,
    ZUSB_NET_CDC_ECM,
    ZUSB_NET_CDC_NCM,
    ZUSB_NET_RNDIS
};

enum zusb_net_kind zusb_classify_net_iface(uint8_t cls, uint8_t sub, uint8_t proto);
int zusb_rndis_encode_hdr(uint32_t eth_len, uint8_t out_hdr[ZRNDIS_HDR_LEN]);
int zusb_rndis_decode_hdr(const uint8_t *pkt, uint32_t pkt_len,
                          uint32_t *eth_off_out, uint32_t *eth_len_out);

/* ---- 3. USB XInput Gamepad Parser ---- */

struct zgamepad_state {
    uint16_t buttons;
    uint8_t  lt;
    uint8_t  rt;
    int16_t  lx, ly;
    int16_t  rx, ry;
};

int zusb_is_xinput_iface(uint8_t cls, uint8_t sub, uint8_t proto);
int16_t zgamepad_apply_deadzone(int16_t axis, int16_t deadzone);
int zgamepad_parse_xinput(const uint8_t report[20], int16_t deadzone,
                          struct zgamepad_state *out);

/* ---- 4. CPU EIST P-State, C-State Governor & S3 Suspend/Resume FSM ---- */

#define ZCPU_P6100_MIN_MULT    7U   /* ~933 MHz @ 133 MHz BCLK */
#define ZCPU_P6100_MAX_MULT    15U  /* ~2000 MHz @ 133 MHz BCLK */
#define ZCPU_BCLK_MHZ          133U
#define ZCPU_MSR_PERF_CTL      0x199U

enum zcpu_cstate {
    ZCPU_C0_ACTIVE = 0,
    ZCPU_C1_HALT,
    ZCPU_C3_SLEEP,
    ZCPU_C6_DEEP
};

struct zcpu_pstate_plan {
    uint8_t  mult;           /* 7..15 */
    uint16_t freq_mhz;       /* mult * 133 */
    uint64_t msr_perf_ctl;   /* value for IA32_PERF_CTL (0x199) */
    uint8_t  thermal_capped;
    uint8_t  reserved[3];
};

void zcpu_plan_pstate_p6100(uint8_t util_pct, uint8_t cpu_temp_c,
                            int ac_online, int perf_mode,
                            struct zcpu_pstate_plan *out);
enum zcpu_cstate zcpu_pick_cstate(uint32_t expected_idle_us,
                                  int rt_deadline_active);

#define ZS3_STAGE_COUNT 6U

enum zs3_stage {
    ZS3_EC = 0,
    ZS3_GPU,
    ZS3_USB,
    ZS3_NET,
    ZS3_AUDIO,
    ZS3_INPUT
};

struct zs3_suspend_ctx {
    uint8_t suspended_mask; /* bit per enum zs3_stage */
    uint8_t phase;          /* 0=awake, 1=suspending, 2=suspended, 3=resuming */
    uint8_t failed_stage;
    uint8_t reserved;
    uint32_t cycles_ok;
    uint32_t cycles_failed;
};

void zs3_init(struct zs3_suspend_ctx *ctx);
/* Saves stages in reverse order (INPUT -> ... -> EC). Returns stage id or -1. */
int  zs3_next_suspend_stage(const struct zs3_suspend_ctx *ctx);
int  zs3_mark_suspended(struct zs3_suspend_ctx *ctx, enum zs3_stage st, int ok);
/* Restores stages in forward order (EC -> ... -> INPUT). Returns stage id or -1. */
int  zs3_next_resume_stage(const struct zs3_suspend_ctx *ctx);
int  zs3_mark_resumed(struct zs3_suspend_ctx *ctx, enum zs3_stage st, int ok);

#endif /* ZEROOS_ZDRV_D2_CORE_H */
