#include <assert.h>
#include <stdio.h>
#include "hda_core.h"

int main(void) {
    uint16_t fmt = 0;
    uint16_t slot = 0;
    uint32_t bdl_count = 0;
    uint8_t codec = 0, tag = 0, pwr = 0;
    int unsol = 0;
    uint32_t payload = 0;

    /* 1. Verb encoding. */
    assert(hda_encode_verb12(0U, 2U, HDA_VERB_SET_POWER_STATE, HDA_POWER_D0) ==
           ((2U << 20) | (0x705U << 8) | 0U));
    assert(hda_encode_verb4(1U, 3U, 0x02U, 0x0011U) ==
           ((1U << 28) | (3U << 20) | (2U << 16) | 0x0011U));

    /* 2. Native 48 kHz format encoding. */
    assert(hda_encode_format_48k(16U, 2U, &fmt) == 0 && fmt == 0x0011U);
    assert(hda_encode_format_48k(24U, 2U, &fmt) == 0 && fmt == 0x0031U);
    assert(hda_encode_format_48k(12U, 2U, &fmt) == -1);
    assert(hda_encode_format_48k(16U, 0U, &fmt) == -1);

    /* 3. CORB ring push + wraparound safety. */
    struct hda_corb_state corb;
    assert(hda_corb_init(&corb, 3U) == -1);
    assert(hda_corb_init(&corb, 2U) == 0);
    assert(hda_corb_push_slot(&corb, &slot) == 0 && slot == 1U);
    assert(hda_corb_push_slot(&corb, &slot) == -1); /* full until rp advances */

    /* 4. Unsolicited 3.5 mm jack-sense RIRB decode (6-bit tag in [31:26]). */
    struct hda_rirb_entry ev = { (0x15U << 26) | 0x00000001U, HDA_RIRB_EX_UNSOL | 0x02U };
    assert(hda_rirb_decode(&ev, &codec, &unsol, &tag, &payload) == 0);
    assert(codec == 2U && unsol == 1 && tag == 0x15U);

    /* 5. BDL safe 25 ms buffering (48 kHz stereo 16-bit = 4800 B/period). */
    struct hda_bdl_entry bdl[HDA_BDL_MAX_ENTRIES];
    assert(hda_bdl_build(bdl, 8U, 0x100040ULL, 19200U, 4800U, &bdl_count) == -1); /* unaligned */
    assert(hda_bdl_build(bdl, 8U, 0x100000ULL, 19200U, 4800U, &bdl_count) == 0);
    assert(bdl_count == 4U);
    assert(bdl[0].addr == 0x100000ULL && bdl[3].addr == 0x100000ULL + 3ULL * 4800ULL);
    assert(bdl[0].ioc == 1U && bdl[3].ioc == 1U);

    /* 6. Idle D3 sleep + wake transition. */
    struct hda_power_state ps;
    hda_power_init(&ps, 5000U);
    assert(hda_power_tick(&ps, 0, 4999ULL, &pwr) == 0 && pwr == HDA_POWER_D0);
    assert(hda_power_tick(&ps, 0, 5000ULL, &pwr) == 1 && pwr == HDA_POWER_D3);
    assert(ps.d3_transitions == 1U);
    assert(hda_power_tick(&ps, 1, 5100ULL, &pwr) == 1 && pwr == HDA_POWER_D0);
    assert(ps.d0_wakes == 1U);

    /* 7. Dynamic widget-tree & pin-default role classification (CX20585). */
    uint8_t start_nid = 0U, node_count = 0U;
    hda_decode_sub_node_count(0x00100018U, &start_nid, &node_count);
    assert(start_nid == 0x10U && node_count == 0x18U);
    assert(hda_decode_widget_type(0x00400000U) == 0x04U); /* Pin Complex */
    assert(hda_classify_pin_default(0x90170110U) == HDA_PIN_ROLE_SPEAKER_INT);
    assert(hda_classify_pin_default(0x02211020U) == HDA_PIN_ROLE_HEADPHONE_OUT);
    assert(hda_classify_pin_default(0x18560010U) == HDA_PIN_ROLE_HDMI_OUT);
    assert(hda_classify_pin_default(0x90A60130U) == HDA_PIN_ROLE_MIC_INT);
    assert(hda_classify_pin_default(0x02A11040U) == HDA_PIN_ROLE_MIC_EXT);
    assert(hda_classify_pin_default(0x411111F0U) == HDA_PIN_ROLE_OTHER); /* unconnected */

    /* 8. Stream/ch, amp gain/mute, and connection-list decoding helpers. */
    assert(hda_encode_stream_ch(1U, 0U) == 0x10U);
    assert(hda_encode_stream_ch(0x12U, 0x03U) == 0x23U);
    assert(hda_encode_amp_payload(1, 0, 1, 1, 0U, 0, 0x30U) == 0xB030U);
    assert(hda_encode_amp_payload(1, 0, 1, 1, 0U, 1, 0x00U) == 0xB080U);
    assert(hda_encode_verb4(0U, 0x10U, HDA_VERB4_SET_AMP_GAIN, 0xB080U) ==
           ((0x10U << 20) | (0x03U << 16) | 0xB080U));
    int long_form = 0;
    assert(hda_decode_conn_list_len(0x04U, &long_form) == 4U && !long_form);
    assert(hda_decode_conn_list_len(0x83U, &long_form) == 3U && long_form);
    assert(hda_decode_conn_list_entry(0x00120B03U, 1U, 0) == 0x0BU);
    assert(hda_decode_conn_list_entry(0x00120B03U, 2U, 0) == 0x12U);
    assert(hda_decode_conn_list_entry(0x00240011U, 1U, 1) == 0x24U);
    assert(hda_percent_to_amp_gain(0U, 63U) == 0U);
    assert(hda_percent_to_amp_gain(100U, 63U) == 63U);
    assert(hda_percent_to_amp_gain(150U, 63U) == 63U);
    assert(hda_percent_to_amp_gain(50U, 64U) == 32U);

    /* Multi-rate format (44.1 / 48 / 96 kHz), jack auto-mute & anti-pop ramp. */
    uint16_t fmt2 = 0U;
    assert(hda_encode_format_rate(44100U, 16U, 2U, &fmt2) == 0 && (fmt2 & (1U << 14)) != 0U);
    assert(hda_encode_format_rate(48000U, 24U, 2U, &fmt2) == 0 && (fmt2 & (3U << 4)) != 0U);
    assert(hda_encode_format_rate(96000U, 24U, 2U, &fmt2) == 0 && (fmt2 & (1U << 11)) != 0U);
    assert(hda_encode_format_rate(32000U, 16U, 2U, &fmt2) == -1);
    struct hda_jack_route jr;
    hda_jack_automute_route(1, 1, &jr);
    assert(jr.spkr_mute == 1U && jr.hp_enable == 1U && jr.active_mic_ext == 1U);
    hda_jack_automute_route(0, 0, &jr);
    assert(jr.spkr_mute == 0U && jr.hp_enable == 0U && jr.active_mic_ext == 0U);
    assert(hda_antipop_ramp_gain(10U, 50U, 8U) == 18U);
    assert(hda_antipop_ramp_gain(50U, 10U, 12U) == 38U);
    assert(hda_antipop_ramp_gain(10U, 14U, 8U) == 14U);

    puts("hda-core-test: PASS");
    return 0;
}
