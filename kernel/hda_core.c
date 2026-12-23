#include "hda_core.h"

uint32_t hda_encode_verb12(uint8_t codec_addr, uint8_t nid,
                           uint16_t verb12, uint8_t param8) {
    return ((uint32_t)(codec_addr & 0x0FU) << 28) |
           ((uint32_t)(nid & 0x7FU) << 20) |
           ((uint32_t)(verb12 & 0x0FFFU) << 8) |
           (uint32_t)param8;
}

uint32_t hda_encode_verb4(uint8_t codec_addr, uint8_t nid,
                          uint8_t verb4, uint16_t param16) {
    return ((uint32_t)(codec_addr & 0x0FU) << 28) |
           ((uint32_t)(nid & 0x7FU) << 20) |
           ((uint32_t)(verb4 & 0x0FU) << 16) |
           (uint32_t)param16;
}

int hda_encode_format_48k(uint8_t bits_per_sample, uint8_t channels,
                          uint16_t *fmt_out) {
    if (!fmt_out || channels == 0U || channels > 8U)
        return -1;
    uint16_t bits_code;
    if (bits_per_sample == 16U)
        bits_code = 1U;
    else if (bits_per_sample == 24U)
        bits_code = 3U;
    else if (bits_per_sample == 32U)
        bits_code = 4U;
    else
        return -1;
    /* Bit 14 = 0 (48 kHz base), mult=0 (x1), div=0 (/1), bits[6:4], ch-1[3:0]. */
    *fmt_out = (uint16_t)((bits_code << 4) | (uint16_t)(channels - 1U));
    return 0;
}

int hda_corb_init(struct hda_corb_state *corb, uint16_t entries) {
    if (!corb)
        return -1;
    if (entries != 2U && entries != 16U && entries != 256U)
        return -1;
    corb->entries = entries;
    corb->wp = 0U;
    corb->rp = 0U;
    return 0;
}

int hda_corb_push_slot(struct hda_corb_state *corb, uint16_t *slot_out) {
    if (!corb || !slot_out || corb->entries == 0U)
        return -1;
    uint16_t next = (uint16_t)((corb->wp + 1U) % corb->entries);
    if (next == corb->rp)
        return -1; /* ring full */
    corb->wp = next;
    *slot_out = next;
    return 0;
}

int hda_rirb_decode(const struct hda_rirb_entry *entry, uint8_t *codec_out,
                    int *is_unsol_out, uint8_t *tag_out, uint32_t *payload_out) {
    if (!entry)
        return -1;
    int unsol = (entry->response_ex & HDA_RIRB_EX_UNSOL) != 0U;
    if (codec_out)
        *codec_out = (uint8_t)(entry->response_ex & 0x0FU);
    if (is_unsol_out)
        *is_unsol_out = unsol;
    if (tag_out)
        *tag_out = unsol ? (uint8_t)((entry->response >> 26) & 0x3FU) : 0U;
    if (payload_out)
        *payload_out = entry->response;
    return 0;
}

int hda_bdl_build(struct hda_bdl_entry *bdl, uint32_t bdl_capacity,
                  uint64_t phys_base, uint32_t total_bytes,
                  uint32_t period_bytes, uint32_t *count_out) {
    if (!bdl || !count_out || bdl_capacity < 2U || bdl_capacity > HDA_BDL_MAX_ENTRIES)
        return -1;
    if ((phys_base & 127ULL) != 0ULL)
        return -1; /* HD Audio requires 128-byte buffer alignment. */
    if (period_bytes == 0U || total_bytes == 0U || (total_bytes % period_bytes) != 0U)
        return -1;
    uint32_t count = total_bytes / period_bytes;
    if (count < 2U || count > bdl_capacity)
        return -1;
    if (phys_base > (0xFFFFFFFFFFFFFFFFULL - (uint64_t)total_bytes))
        return -1;

    for (uint32_t i = 0; i < count; ++i) {
        bdl[i].addr = phys_base + (uint64_t)i * period_bytes;
        bdl[i].length = period_bytes;
        bdl[i].ioc = 1U; /* interrupt after every period for stable clock */
    }
    *count_out = count;
    return 0;
}

void hda_power_init(struct hda_power_state *ps, uint32_t idle_timeout_ms) {
    if (!ps)
        return;
    ps->current_state = HDA_POWER_D0;
    ps->stream_active = 0U;
    ps->reserved = 0U;
    ps->idle_timeout_ms = idle_timeout_ms ? idle_timeout_ms : HDA_DEFAULT_IDLE_D3_MS;
    ps->last_active_ms = 0ULL;
    ps->d3_transitions = 0U;
    ps->d0_wakes = 0U;
}

int hda_power_tick(struct hda_power_state *ps, int stream_active,
                   uint64_t now_ms, uint8_t *new_state_out) {
    if (!ps)
        return -1;
    int changed = 0;
    if (stream_active) {
        ps->stream_active = 1U;
        ps->last_active_ms = now_ms;
        if (ps->current_state == HDA_POWER_D3) {
            ps->current_state = HDA_POWER_D0;
            ps->d0_wakes++;
            changed = 1;
        }
    } else {
        ps->stream_active = 0U;
        if (ps->current_state == HDA_POWER_D0 &&
            now_ms >= ps->last_active_ms &&
            (now_ms - ps->last_active_ms) >= (uint64_t)ps->idle_timeout_ms) {
            ps->current_state = HDA_POWER_D3;
            ps->d3_transitions++;
            changed = 1;
        }
    }
    if (new_state_out)
        *new_state_out = ps->current_state;
    return changed;
}

void hda_decode_sub_node_count(uint32_t param_val, uint8_t *start_nid,
                               uint8_t *count_out) {
    if (start_nid)
        *start_nid = (uint8_t)((param_val >> 16) & 0xFFU);
    if (count_out)
        *count_out = (uint8_t)(param_val & 0xFFU);
}

uint8_t hda_decode_widget_type(uint32_t awc_param) {
    return (uint8_t)((awc_param >> 20) & 0x0FU);
}

enum hda_pin_role hda_classify_pin_default(uint32_t cfg_default) {
    uint8_t connectivity = (uint8_t)((cfg_default >> 30) & 0x03U);
    if (connectivity == 1U) /* No physical connection */
        return HDA_PIN_ROLE_OTHER;
    uint8_t def_dev = (uint8_t)((cfg_default >> 20) & 0x0FU);
    uint8_t location_hi = (uint8_t)((cfg_default >> 24) & 0x30U);
    if (def_dev == 0x01U)
        return HDA_PIN_ROLE_SPEAKER_INT;
    if (def_dev == 0x02U)
        return HDA_PIN_ROLE_HEADPHONE_OUT;
    if (def_dev == 0x05U) /* Digital Other Out (HDMI / DP / S/PDIF) */
        return HDA_PIN_ROLE_HDMI_OUT;
    if (def_dev == 0x0AU)
        return (location_hi == 0x10U) ? HDA_PIN_ROLE_MIC_INT : HDA_PIN_ROLE_MIC_EXT;
    return HDA_PIN_ROLE_OTHER;
}
