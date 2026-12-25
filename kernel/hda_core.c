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

uint8_t hda_encode_stream_ch(uint8_t stream_tag, uint8_t channel_idx) {
    return (uint8_t)(((stream_tag & 0x0FU) << 4) | (channel_idx & 0x0FU));
}

uint16_t hda_encode_amp_payload(int set_out, int set_in,
                                int set_left, int set_right,
                                uint8_t index, int mute, uint8_t gain) {
    uint16_t p = 0U;
    if (set_out)   p |= (1U << 15);
    if (set_in)    p |= (1U << 14);
    if (set_left)  p |= (1U << 13);
    if (set_right) p |= (1U << 12);
    p |= (uint16_t)((uint16_t)(index & 0x0FU) << 8);
    if (mute)      p |= (1U << 7);
    p |= (uint16_t)(gain & 0x7FU);
    return p;
}

uint8_t hda_decode_conn_list_len(uint32_t param_val, int *long_form_out) {
    if (long_form_out)
        *long_form_out = (param_val & 0x80U) != 0U;
    return (uint8_t)(param_val & 0x7FU);
}

uint8_t hda_decode_conn_list_entry(uint32_t entry_word, uint8_t entry_idx,
                                   int long_form) {
    if (long_form) {
        uint32_t shift = (uint32_t)(entry_idx & 1U) * 16U;
        return (uint8_t)((entry_word >> shift) & 0x7FU);
    }
    uint32_t shift = (uint32_t)(entry_idx & 3U) * 8U;
    return (uint8_t)((entry_word >> shift) & 0x7FU);
}

uint8_t hda_percent_to_amp_gain(uint32_t pct, uint8_t max_steps) {
    if (pct == 0U || max_steps == 0U)
        return 0U;
    if (pct >= 100U)
        return max_steps & 0x7FU;
    uint32_t scaled = (pct * (uint32_t)max_steps + 50U) / 100U;
    if (scaled > (uint32_t)max_steps)
        scaled = max_steps;
    return (uint8_t)(scaled & 0x7FU);
}

int hda_encode_format_rate(uint32_t sample_rate_hz, uint8_t bits_per_sample,
                           uint8_t channels, uint16_t *fmt_out)
{
    uint16_t base_mul;
    uint16_t bits_enc;
    if (!fmt_out || channels == 0U || channels > 8U) {
        return -1;
    }
    switch (sample_rate_hz) {
    case 44100U: base_mul = (1U << 14); break;            /* 44.1 kHz base, 1x */
    case 48000U: base_mul = 0U; break;                    /* 48 kHz base, 1x */
    case 96000U: base_mul = (1U << 11); break;            /* 48 kHz base, 2x */
    default:     return -1;
    }
    switch (bits_per_sample) {
    case 16U: bits_enc = (1U << 4); break;
    case 24U: bits_enc = (3U << 4); break;
    default:  return -1;
    }
    *fmt_out = (uint16_t)(base_mul | bits_enc | (uint16_t)(channels - 1U));
    return 0;
}

void hda_jack_automute_route(int hp_plugged, int ext_mic_plugged,
                             struct hda_jack_route *out)
{
    if (!out) {
        return;
    }
    out->spkr_mute = hp_plugged ? 1U : 0U;
    out->hp_enable = hp_plugged ? 1U : 0U;
    out->active_mic_ext = ext_mic_plugged ? 1U : 0U;
    out->reserved = 0U;
}

uint8_t hda_antipop_ramp_gain(uint8_t current_gain, uint8_t target_gain,
                              uint8_t max_step)
{
    if (max_step == 0U || current_gain == target_gain) {
        return target_gain;
    }
    if (target_gain > current_gain) {
        uint32_t next = (uint32_t)current_gain + (uint32_t)max_step;
        return (next > target_gain) ? target_gain : (uint8_t)next;
    }
    if (current_gain - target_gain > max_step) {
        return (uint8_t)(current_gain - max_step);
    }
    return target_gain;
}
