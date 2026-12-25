#include "zdrv_d2_core.h"

static uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint64_t read_be64(const uint8_t *p)
{
    uint64_t v = 0ULL;
    for (uint32_t i = 0U; i < 8U; ++i) {
        v = (v << 8) | (uint64_t)p[i];
    }
    return v;
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void write_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static int16_t read_le16s(const uint8_t *p)
{
    uint16_t u = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
    return (int16_t)u;
}

/* ---- 1. Wi-Fi WPA2-PSK EAPOL-Key & 4-Way Handshake FSM ---- */

int zwpa_parse_eapol_key(const uint8_t *buf, uint32_t len,
                         struct zwpa_eapol_key *out)
{
    uint32_t i;
    if (!buf || !out || len < 95U) {
        return -1;
    }
    if (buf[0] != 2U) {
        return -1; /* RSN (WPA2) descriptor type must be 2 */
    }
    out->desc_type = buf[0];
    out->key_info = read_be16(buf + 1);
    out->key_length = read_be16(buf + 3);
    out->replay_counter = read_be64(buf + 5);
    for (i = 0U; i < 32U; ++i) {
        out->nonce[i] = buf[13U + i];
    }
    /* Skip 16-byte Key IV (45..60), 8-byte RSC (61..68), 8-byte Rsvd (69..76). */
    for (i = 0U; i < 16U; ++i) {
        out->mic[i] = buf[77U + i];
    }
    out->key_data_len = read_be16(buf + 93);
    if (95U + (uint32_t)out->key_data_len > len) {
        return -1;
    }
    return 0;
}

int zwpa_mic_equal_ct(const uint8_t a[16], const uint8_t b[16])
{
    uint8_t diff = 0U;
    if (!a || !b) {
        return 0;
    }
    for (uint32_t i = 0U; i < 16U; ++i) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return (diff == 0U) ? 1 : 0;
}

void zwpa_hs_init(struct zwpa_hs_ctx *ctx, const uint8_t snonce[32])
{
    uint32_t i;
    if (!ctx) {
        return;
    }
    ctx->state = (uint8_t)ZWPA_ST_WAIT_M1;
    ctx->replay_primed = 0U;
    ctx->errors = 0U;
    ctx->last_replay = 0ULL;
    for (i = 0U; i < 32U; ++i) {
        ctx->anonce[i] = 0U;
        ctx->snonce[i] = snonce ? snonce[i] : 0U;
    }
    ctx->ptk_installed = 0U;
    ctx->gtk_installed = 0U;
    ctx->reserved = 0U;
}

int zwpa_hs_on_rx(struct zwpa_hs_ctx *ctx, const struct zwpa_eapol_key *rx,
                  int mic_verified, uint8_t *tx_msg_out)
{
    uint16_t ki;
    if (!ctx || !rx || !tx_msg_out) {
        return -1;
    }
    *tx_msg_out = 0U;
    ki = rx->key_info;

    /* Must be pairwise + ACK from authenticator. */
    if ((ki & (ZWPA_KEY_INFO_PAIRWISE | ZWPA_KEY_INFO_ACK)) !=
        (ZWPA_KEY_INFO_PAIRWISE | ZWPA_KEY_INFO_ACK)) {
        ctx->errors++;
        return -1;
    }

    /* Strict monotonic replay counter guard. */
    if (ctx->replay_primed && rx->replay_counter <= ctx->last_replay) {
        ctx->errors++;
        return -1;
    }

    if (ctx->state == (uint8_t)ZWPA_ST_WAIT_M1) {
        /* Message 1: Pairwise=1, ACK=1, MIC=0, Install=0. */
        if ((ki & (ZWPA_KEY_INFO_MIC | ZWPA_KEY_INFO_INSTALL)) != 0U) {
            ctx->errors++;
            return -1;
        }
        for (uint32_t i = 0U; i < 32U; ++i) {
            ctx->anonce[i] = rx->nonce[i];
        }
        ctx->replay_primed = 1U;
        ctx->last_replay = rx->replay_counter;
        ctx->state = (uint8_t)ZWPA_ST_WAIT_M3;
        *tx_msg_out = 2U; /* Respond with Message 2 (SNonce + MIC) */
        return 0;
    }

    if (ctx->state == (uint8_t)ZWPA_ST_WAIT_M3) {
        /* Message 3: Pairwise=1, ACK=1, MIC=1, Install=1, Secure=1. */
        if ((ki & (ZWPA_KEY_INFO_MIC | ZWPA_KEY_INFO_INSTALL | ZWPA_KEY_INFO_SECURE)) !=
            (ZWPA_KEY_INFO_MIC | ZWPA_KEY_INFO_INSTALL | ZWPA_KEY_INFO_SECURE)) {
            ctx->errors++;
            return -1;
        }
        if (!mic_verified) {
            ctx->errors++;
            ctx->state = (uint8_t)ZWPA_ST_ERROR;
            return -1;
        }
        ctx->last_replay = rx->replay_counter;
        ctx->ptk_installed = 1U;
        ctx->gtk_installed = (rx->key_data_len > 0U) ? 1U : 0U;
        ctx->state = (uint8_t)ZWPA_ST_INSTALLED;
        *tx_msg_out = 4U; /* Respond with Message 4 (MIC ack) */
        return 0;
    }

    ctx->errors++;
    return -1;
}

/* ---- 2. USB Tethering (CDC-ECM / CDC-NCM / RNDIS) ---- */

enum zusb_net_kind zusb_classify_net_iface(uint8_t cls, uint8_t sub, uint8_t proto)
{
    if (cls == 0x02U && sub == 0x06U && proto == 0x00U) {
        return ZUSB_NET_CDC_ECM;
    }
    if (cls == 0x02U && sub == 0x0DU && proto == 0x00U) {
        return ZUSB_NET_CDC_NCM;
    }
    if ((cls == 0xE0U && sub == 0x01U && proto == 0x03U) ||
        (cls == 0xEFU && sub == 0x04U && proto == 0x01U)) {
        return ZUSB_NET_RNDIS;
    }
    return ZUSB_NET_NONE;
}

int zusb_rndis_encode_hdr(uint32_t eth_len, uint8_t out_hdr[ZRNDIS_HDR_LEN])
{
    if (!out_hdr || eth_len == 0U || eth_len > ZRNDIS_MAX_ETH_FRAME) {
        return -1;
    }
    for (uint32_t i = 0U; i < ZRNDIS_HDR_LEN; ++i) {
        out_hdr[i] = 0U;
    }
    write_le32(out_hdr + 0, ZRNDIS_MSG_PACKET);
    write_le32(out_hdr + 4, ZRNDIS_HDR_LEN + eth_len);
    write_le32(out_hdr + 8, ZRNDIS_DATA_OFF);
    write_le32(out_hdr + 12, eth_len);
    return (int)ZRNDIS_HDR_LEN;
}

int zusb_rndis_decode_hdr(const uint8_t *pkt, uint32_t pkt_len,
                          uint32_t *eth_off_out, uint32_t *eth_len_out)
{
    uint32_t msg_type, msg_len, data_off, data_len, abs_off;
    if (!pkt || !eth_off_out || !eth_len_out || pkt_len < ZRNDIS_HDR_LEN) {
        return -1;
    }
    msg_type = read_le32(pkt + 0);
    msg_len = read_le32(pkt + 4);
    data_off = read_le32(pkt + 8);
    data_len = read_le32(pkt + 12);
    if (msg_type != ZRNDIS_MSG_PACKET || msg_len > pkt_len ||
        data_len == 0U || data_len > ZRNDIS_MAX_ETH_FRAME) {
        return -1;
    }
    abs_off = 8U + data_off;
    if (abs_off < ZRNDIS_HDR_LEN || abs_off > pkt_len ||
        data_len > pkt_len - abs_off) {
        return -1;
    }
    *eth_off_out = abs_off;
    *eth_len_out = data_len;
    return 0;
}

/* ---- 3. USB XInput Gamepad Parser ---- */

int zusb_is_xinput_iface(uint8_t cls, uint8_t sub, uint8_t proto)
{
    return (cls == 0xFFU && sub == 0x5DU && proto == 0x01U) ? 1 : 0;
}

int16_t zgamepad_apply_deadzone(int16_t axis, int16_t deadzone)
{
    int32_t a = (int32_t)axis;
    int32_t dz = (deadzone < 0) ? 0 : (int32_t)deadzone;
    int32_t mag = (a < 0) ? -a : a;
    if (mag <= dz) {
        return 0;
    }
    return axis;
}

int zgamepad_parse_xinput(const uint8_t report[20], int16_t deadzone,
                          struct zgamepad_state *out)
{
    if (!report || !out || report[0] != 0x00U || report[1] != 0x14U) {
        return -1;
    }
    out->buttons = (uint16_t)report[2] | ((uint16_t)report[3] << 8);
    out->lt = report[4];
    out->rt = report[5];
    out->lx = zgamepad_apply_deadzone(read_le16s(report + 6), deadzone);
    out->ly = zgamepad_apply_deadzone(read_le16s(report + 8), deadzone);
    out->rx = zgamepad_apply_deadzone(read_le16s(report + 10), deadzone);
    out->ry = zgamepad_apply_deadzone(read_le16s(report + 12), deadzone);
    return 0;
}

/* ---- 4. CPU EIST P-State, C-State Governor & S3 Suspend/Resume FSM ---- */

void zcpu_plan_pstate_p6100(uint8_t util_pct, uint8_t cpu_temp_c,
                            int ac_online, int perf_mode,
                            struct zcpu_pstate_plan *out)
{
    uint8_t span = ZCPU_P6100_MAX_MULT - ZCPU_P6100_MIN_MULT;
    uint8_t mult;
    uint8_t capped = 0U;
    if (!out) {
        return;
    }
    if (perf_mode && ac_online) {
        mult = ZCPU_P6100_MAX_MULT;
    } else if (util_pct >= 80U) {
        mult = ZCPU_P6100_MAX_MULT;
    } else if (util_pct <= 15U) {
        mult = ZCPU_P6100_MIN_MULT;
    } else {
        mult = (uint8_t)(ZCPU_P6100_MIN_MULT +
                         ((uint32_t)util_pct * (uint32_t)span) / 100U);
    }
    if (!ac_online && !perf_mode && mult > 12U) {
        mult = 12U; /* Battery life cap ~1.6 GHz */
    }
    if (cpu_temp_c >= 85U) {
        mult = ZCPU_P6100_MIN_MULT;
        capped = 1U;
    } else if (cpu_temp_c >= 80U && mult > 11U) {
        mult = 11U;
        capped = 1U;
    }
    out->mult = mult;
    out->freq_mhz = (uint16_t)((uint32_t)mult * ZCPU_BCLK_MHZ);
    out->msr_perf_ctl = ((uint64_t)mult << 8);
    out->thermal_capped = capped;
    out->reserved[0] = 0U;
    out->reserved[1] = 0U;
    out->reserved[2] = 0U;
}

enum zcpu_cstate zcpu_pick_cstate(uint32_t expected_idle_us,
                                  int rt_deadline_active)
{
    if (rt_deadline_active || expected_idle_us < 10U) {
        return ZCPU_C0_ACTIVE;
    }
    if (expected_idle_us < 100U) {
        return ZCPU_C1_HALT;
    }
    if (expected_idle_us < 1000U) {
        return ZCPU_C3_SLEEP;
    }
    return ZCPU_C6_DEEP;
}

void zs3_init(struct zs3_suspend_ctx *ctx)
{
    if (!ctx) {
        return;
    }
    ctx->suspended_mask = 0U;
    ctx->phase = 0U;
    ctx->failed_stage = 0xFFU;
    ctx->reserved = 0U;
    ctx->cycles_ok = 0U;
    ctx->cycles_failed = 0U;
}

int zs3_next_suspend_stage(const struct zs3_suspend_ctx *ctx)
{
    int s;
    if (!ctx) {
        return -1;
    }
    for (s = (int)ZS3_STAGE_COUNT - 1; s >= 0; --s) {
        if ((ctx->suspended_mask & (1U << (uint32_t)s)) == 0U) {
            return s;
        }
    }
    return -1;
}

int zs3_mark_suspended(struct zs3_suspend_ctx *ctx, enum zs3_stage st, int ok)
{
    if (!ctx || (uint32_t)st >= ZS3_STAGE_COUNT) {
        return -1;
    }
    if (!ok) {
        ctx->failed_stage = (uint8_t)st;
        ctx->cycles_failed++;
        ctx->phase = 3U; /* Caller should roll back/resume suspended stages */
        return -1;
    }
    ctx->suspended_mask |= (uint8_t)(1U << (uint32_t)st);
    ctx->phase = (ctx->suspended_mask == ((1U << ZS3_STAGE_COUNT) - 1U)) ? 2U : 1U;
    return 0;
}

int zs3_next_resume_stage(const struct zs3_suspend_ctx *ctx)
{
    uint32_t s;
    if (!ctx) {
        return -1;
    }
    for (s = 0U; s < ZS3_STAGE_COUNT; ++s) {
        if ((ctx->suspended_mask & (1U << s)) != 0U) {
            return (int)s;
        }
    }
    return -1;
}

int zs3_mark_resumed(struct zs3_suspend_ctx *ctx, enum zs3_stage st, int ok)
{
    if (!ctx || (uint32_t)st >= ZS3_STAGE_COUNT) {
        return -1;
    }
    ctx->suspended_mask &= (uint8_t)~(1U << (uint32_t)st);
    if (!ok) {
        ctx->failed_stage = (uint8_t)st;
        ctx->cycles_failed++;
        return -1;
    }
    if (ctx->suspended_mask == 0U) {
        ctx->phase = 0U;
        ctx->cycles_ok++;
    } else {
        ctx->phase = 3U;
    }
    return 0;
}
