#ifndef ZEROOS_HDA_CORE_H
#define ZEROOS_HDA_CORE_H

#include "types.h"

/*
 * Intel High Definition Audio (HDA, HM55 8086:3B56) Hardware Logic Core.
 *
 * Reuses kernel/audio_core.h for PCM sample rings (zero duplication).
 * Freestanding, integer-only, zero heap:
 *  - CORB/RIRB verb encoding & ring-index progression
 *  - Unsolicited 3.5 mm jack-sense event decoding
 *  - BDL (Buffer Descriptor List) builder for safe 25 ms default buffering
 *  - Stream format register encoder (48 kHz base, 16/24-bit stereo)
 *  - Idle D3 codec power-down state machine (silence timeout -> D3 sleep)
 */

#define HDA_CORB_MAX_ENTRIES   256U
#define HDA_RIRB_MAX_ENTRIES   256U
#define HDA_BDL_MAX_ENTRIES    32U
#define HDA_DEFAULT_BUFFER_MS  25U
#define HDA_DEFAULT_IDLE_D3_MS 5000U

/* Common HDA codec verbs (HD Audio Spec 1.0a). */
#define HDA_VERB_GET_PARAM        0xF00U
#define HDA_VERB_GET_CONN_ENTRY   0xF02U
#define HDA_VERB_GET_CONFIG_DEF   0xF1CU
#define HDA_VERB_SET_CONN_SELECT  0x701U
#define HDA_VERB_SET_POWER_STATE  0x705U
#define HDA_VERB_GET_PIN_SENSE    0xF09U
#define HDA_VERB_SET_PIN_CTL      0x707U
#define HDA_VERB_SET_UNSOL_ENABLE 0x708U
#define HDA_VERB_SET_STREAM_CH    0x706U
#define HDA_VERB_SET_EAPD_BTL     0x70CU
#define HDA_VERB_SET_CONV_FORMAT  0x200U
#define HDA_VERB4_SET_CONV_FORMAT 0x02U
#define HDA_VERB4_SET_AMP_GAIN    0x03U

/* Common HDA GET_PARAM IDs (HD Audio Spec 1.0a, Table 52). */
#define HDA_PARAM_VENDOR_ID       0x00U
#define HDA_PARAM_SUB_NODE_COUNT  0x04U
#define HDA_PARAM_FUNC_GROUP_TYPE 0x05U
#define HDA_PARAM_AUDIO_WIDGET_CAP 0x09U
#define HDA_PARAM_CONN_LIST_LEN   0x0EU
#define HDA_PARAM_OUT_AMP_CAP     0x12U

/* Audio Widget Capabilities widget types (bits 23:20). */
#define HDA_WIDGET_TYPE_AUDIO_OUT   0x00U
#define HDA_WIDGET_TYPE_AUDIO_IN    0x01U
#define HDA_WIDGET_TYPE_MIXER       0x02U
#define HDA_WIDGET_TYPE_SELECTOR    0x03U
#define HDA_WIDGET_TYPE_PIN_COMPLEX 0x04U

/* Pin Widget Control register bits (SET_PIN_WIDGET_CONTROL 0x707). */
#define HDA_PIN_CTRL_IN_EN        (1U << 5)
#define HDA_PIN_CTRL_OUT_EN       (1U << 6)
#define HDA_PIN_CTRL_HP_EN        (1U << 7)

/* Pin Sense presence bit (GET_PIN_SENSE 0xF09 reply bit 31). */
#define HDA_PIN_SENSE_PRESENCE    (1U << 31)

/* Pin complex default roles classified from GET_CONFIG_DEFAULT (0xF1C). */
enum hda_pin_role {
    HDA_PIN_ROLE_OTHER = 0,
    HDA_PIN_ROLE_SPEAKER_INT,
    HDA_PIN_ROLE_HEADPHONE_OUT,
    HDA_PIN_ROLE_MIC_INT,
    HDA_PIN_ROLE_MIC_EXT,
    HDA_PIN_ROLE_HDMI_OUT
};

/* Power states (D0 active, D3 sleep). */
#define HDA_POWER_D0 0U
#define HDA_POWER_D3 3U

/* Unsolicited response flag in RIRB response_ex word. */
#define HDA_RIRB_EX_UNSOL (1U << 4)

struct hda_bdl_entry {
    uint64_t addr;
    uint32_t length;
    uint32_t ioc; /* bit 0: interrupt on completion */
} __attribute__((packed));

struct hda_rirb_entry {
    uint32_t response;
    uint32_t response_ex;
} __attribute__((packed));

struct hda_corb_state {
    uint16_t entries;
    uint16_t wp;
    uint16_t rp;
};

struct hda_power_state {
    uint8_t current_state; /* HDA_POWER_D0 or HDA_POWER_D3 */
    uint8_t stream_active;
    uint16_t reserved;
    uint32_t idle_timeout_ms;
    uint64_t last_active_ms;
    uint32_t d3_transitions;
    uint32_t d0_wakes;
};

/* Encode a 32-bit HDA verb command (supports 12-bit verb / 8-bit payload). */
uint32_t hda_encode_verb12(uint8_t codec_addr, uint8_t nid,
                           uint16_t verb12, uint8_t param8);

/* Encode a 32-bit HDA verb command (4-bit verb / 16-bit payload, e.g. format). */
uint32_t hda_encode_verb4(uint8_t codec_addr, uint8_t nid,
                          uint8_t verb4, uint16_t param16);

/* Encode HD Audio stream format register for 48 kHz base, 16/24-bit, 1..8 ch. */
int hda_encode_format_48k(uint8_t bits_per_sample, uint8_t channels,
                          uint16_t *fmt_out);

/* CORB ring helper: compute next write slot; returns -1 if full or invalid. */
int hda_corb_init(struct hda_corb_state *corb, uint16_t entries);
int hda_corb_push_slot(struct hda_corb_state *corb, uint16_t *slot_out);

/* Decode a RIRB entry; sets *is_unsol=1 and extracts 6-bit tag for jack-sense. */
int hda_rirb_decode(const struct hda_rirb_entry *entry, uint8_t *codec_out,
                    int *is_unsol_out, uint8_t *tag_out, uint32_t *payload_out);

/* Build BDL entries over a contiguous physical DMA buffer (128-byte aligned). */
int hda_bdl_build(struct hda_bdl_entry *bdl, uint32_t bdl_capacity,
                  uint64_t phys_base, uint32_t total_bytes,
                  uint32_t period_bytes, uint32_t *count_out);

/* Idle D3 codec power-down state machine. */
void hda_power_init(struct hda_power_state *ps, uint32_t idle_timeout_ms);
int hda_power_tick(struct hda_power_state *ps, int stream_active,
                   uint64_t now_ms, uint8_t *new_state_out);

/* Dynamic widget-tree / pin-default helpers (zero guessed NIDs for CX20585). */
void hda_decode_sub_node_count(uint32_t param_val, uint8_t *start_nid,
                               uint8_t *count_out);
uint8_t hda_decode_widget_type(uint32_t awc_param);
enum hda_pin_role hda_classify_pin_default(uint32_t cfg_default);

/* Stream, connection list, and amplifier gain/mute encoding helpers. */
uint8_t hda_encode_stream_ch(uint8_t stream_tag, uint8_t channel_idx);
uint16_t hda_encode_amp_payload(int set_out, int set_in,
                                int set_left, int set_right,
                                uint8_t index, int mute, uint8_t gain);
uint8_t hda_decode_conn_list_len(uint32_t param_val, int *long_form_out);
uint8_t hda_decode_conn_list_entry(uint32_t entry_word, uint8_t entry_idx,
                                   int long_form);
uint8_t hda_percent_to_amp_gain(uint32_t pct, uint8_t max_steps);

/* --- Win7/10 Parity+: Multi-Rate Format, Jack Auto-Mute & Anti-Pop Ramp --- */
/* Encode HD Audio stream format for 44100, 48000, or 96000 Hz (16/24-bit, 1..8 ch). */
int hda_encode_format_rate(uint32_t sample_rate_hz, uint8_t bits_per_sample,
                           uint8_t channels, uint16_t *fmt_out);

struct hda_jack_route {
    uint8_t spkr_mute;
    uint8_t hp_enable;
    uint8_t active_mic_ext;
    uint8_t reserved;
};

/* Instant 3.5 mm jack auto-mute policy (speaker muted on HP plug, preserves mic). */
void hda_jack_automute_route(int hp_plugged, int ext_mic_plugged,
                             struct hda_jack_route *out);

/* Smooth anti-pop gain step (clamps delta per period to eliminate click/pop). */
uint8_t hda_antipop_ramp_gain(uint8_t current_gain, uint8_t target_gain,
                              uint8_t max_step);

#endif
