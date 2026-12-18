/* Media decode + A/V sync tests (Stage 7 media path). */
#include "test_harness.h"
#include <zeroos/desktop/avcodec.h>

static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

/* Build a minimal RIFF/WAVE: fmt (16-byte PCM) + data. */
static uint32_t build_wav(uint8_t *b, uint32_t capacity,
                          uint16_t format, uint16_t channels,
                          uint32_t rate, uint16_t bits, uint32_t data_bytes,
                          int data_before_fmt) {
    uint32_t fmt_size = 16;
    uint32_t pos = 12;
    uint32_t body;

    /* RIFF header + fmt header/body + data header + payload. */
    if (!b || 44ULL + (uint64_t)data_bytes > capacity)
        return 0;
    body = 4 + (8 + fmt_size) + (8 + data_bytes);

    memcpy(b, "RIFF", 4);
    put_u32(b + 4, body);
    memcpy(b + 8, "WAVE", 4);
    if (data_before_fmt) {
        memcpy(b + pos, "data", 4);
        put_u32(b + pos + 4, data_bytes);
        pos += 8 + data_bytes;
    }
    memcpy(b + pos, "fmt ", 4);
    put_u32(b + pos + 4, fmt_size);
    put_u16(b + pos + 8, format);
    put_u16(b + pos + 10, channels);
    put_u32(b + pos + 12, rate);
    put_u32(b + pos + 16, rate * channels * (bits / 8 ? bits / 8 : 1));
    put_u16(b + pos + 20, (uint16_t)(channels * (bits / 8 ? bits / 8 : 2)));
    put_u16(b + pos + 22, bits);
    pos += 8 + fmt_size;
    if (!data_before_fmt) {
        memcpy(b + pos, "data", 4);
        put_u32(b + pos + 4, data_bytes);
        pos += 8;
    }
    memset(b + pos, 0, data_bytes);
    pos += data_bytes;
    return pos;
}

static void test_wav_parse(void) {
    static uint8_t buf[8192];
    static uint8_t too_small[43];
    struct zd_wav_fmt fmt;
    uint32_t n;

    /* Reject a destination that cannot hold both RIFF headers and payload. */
    ZD_CHECK_EQ(build_wav(too_small, sizeof(too_small),
                          ZD_WAV_FORMAT_PCM, 2, 44100, 16, 64, 0), 0u);

    /* Valid PCM16 stereo. */
    n = build_wav(buf, sizeof(buf), ZD_WAV_FORMAT_PCM, 2, 44100, 16, 4096, 0);
    ZD_CHECK_EQ(n, 4140u);
    ZD_CHECK_EQ(zd_wav_parse(buf, n, &fmt), 0);
    ZD_CHECK_EQ(fmt.format, ZD_WAV_FORMAT_PCM);
    ZD_CHECK_EQ(fmt.channels, 2);
    ZD_CHECK_EQ(fmt.sample_rate, 44100u);
    ZD_CHECK_EQ(fmt.bits_per_sample, 16);
    ZD_CHECK_EQ(fmt.data_bytes, 4096u);
    ZD_CHECK_EQ(fmt.frame_count, 1024u);

    /* data before fmt: malformed. */
    n = build_wav(buf, sizeof(buf), ZD_WAV_FORMAT_PCM, 2, 44100, 16, 64, 1);
    ZD_CHECK_EQ(zd_wav_parse(buf, n, &fmt), -22);

    /* Truncated chunk (data size past the buffer). */
    n = build_wav(buf, sizeof(buf), ZD_WAV_FORMAT_PCM, 2, 44100, 16, 64, 0);
    ZD_CHECK_EQ(zd_wav_parse(buf, 30, &fmt), -22);

    /* Unsupported codec never reaches a decoder. */
    n = build_wav(buf, sizeof(buf), 0x55, 2, 44100, 16, 64, 0);
    ZD_CHECK_EQ(zd_wav_parse(buf, n, &fmt), -75);

    /* Out-of-range parameters rejected. */
    n = build_wav(buf, sizeof(buf), ZD_WAV_FORMAT_PCM, 2, 400, 16, 64, 0);
    ZD_CHECK_EQ(zd_wav_parse(buf, n, &fmt), -75);
    n = build_wav(buf, sizeof(buf), ZD_WAV_FORMAT_PCM, 2, 44100, 8, 64, 0);
    ZD_CHECK_EQ(zd_wav_parse(buf, n, &fmt), -75);

    /* Odd payload: partial final frame. */
    n = build_wav(buf, sizeof(buf), ZD_WAV_FORMAT_PCM, 2, 44100, 16, 65, 0);
    ZD_CHECK_EQ(zd_wav_parse(buf, n, &fmt), -22);

    /* Valid IMA-ADPCM mono header. */
    n = build_wav(buf, sizeof(buf), ZD_WAV_FORMAT_IMA_ADPCM, 1, 8000, 4, 64, 0);
    ZD_CHECK_EQ(zd_wav_parse(buf, n, &fmt), 0);
    ZD_CHECK_EQ(fmt.format, ZD_WAV_FORMAT_IMA_ADPCM);

    /* IMA with channels > 1 unsupported in this build. */
    n = build_wav(buf, sizeof(buf), ZD_WAV_FORMAT_IMA_ADPCM, 2, 8000, 4, 64, 0);
    ZD_CHECK_EQ(zd_wav_parse(buf, n, &fmt), -75);

    ZD_CHECK_EQ(zd_wav_parse(0, 64, &fmt), -22);
    ZD_CHECK_EQ(zd_wav_parse(buf, 4, &fmt), -22);
    ZD_CHECK_EQ(zd_wav_parse(buf, n, 0), -22);
}

static void test_adpcm_vector_and_clamps(void) {
    static const uint8_t block[6] = {0x00, 0x00, 0x00, 0x00, 0x04, 0x0C};
    struct zd_adpcm_state st;
    int16_t out[32];
    int32_t got;

    /* Hand-computed reference against the canonical 89-entry IMA
     * step table (7,8,9,...) and index table: header sample 0,
     * nibble 4 -> +7, nibble 0 -> +1, nibble 12 -> -9,
     * nibble 0 -> +1  =>  0,7,8,-1,0  (final step index 2) */
    zd_adpcm_init(&st, 0, 0);
    got = zd_adpcm_decode_block(&st, block, sizeof(block), out, 32);
    ZD_CHECK_EQ(got, 5);
    ZD_CHECK_EQ(out[0], 0);
    ZD_CHECK_EQ(out[1], 7);
    ZD_CHECK_EQ(out[2], 8);
    ZD_CHECK_EQ(out[3], -1);
    ZD_CHECK_EQ(out[4], 0);
    ZD_CHECK_EQ(st.samples_out, 5u);
    ZD_CHECK_EQ(st.step_index, 2);

    /* State carried across calls; predictor/index clamp. */
    zd_adpcm_init(&st, 40000, 88); /* clamped init */
    ZD_CHECK_EQ(st.predictor, 32767);
    ZD_CHECK_EQ(st.step_index, 88);
    got = zd_adpcm_decode_block(&st, block, sizeof(block), out, 32);
    ZD_CHECK_EQ(got, 5);
    ZD_CHECK(st.predictor >= -32768 && st.predictor <= 32767);
    ZD_CHECK(st.step_index >= 0 && st.step_index <= 88);

    /* Malformed blocks fail closed. */
    zd_adpcm_init(&st, 0, 0);
    ZD_CHECK_EQ(zd_adpcm_decode_block(&st, block, 3, out, 32), -22);
    {
        static const uint8_t bad_reserved[4] = {0, 0, 0, 1};
        ZD_CHECK_EQ(zd_adpcm_decode_block(&st, bad_reserved, 4, out, 32),
                    -22);
    }
    {
        static const uint8_t bad_index[4] = {0, 0, 200, 0};
        ZD_CHECK_EQ(zd_adpcm_decode_block(&st, bad_index, 4, out, 32),
                    -22);
    }
    ZD_CHECK_EQ(zd_adpcm_decode_block(&st, block, sizeof(block), out, 2),
                -22); /* short output buffer */
    ZD_CHECK_EQ(zd_adpcm_decode_block(0, block, sizeof(block), out, 32),
                -22);
    ZD_CHECK_EQ(zd_adpcm_decode_block(&st, 0, sizeof(block), out, 32),
                -22);
}

static void test_av_sync_clock(void) {
    struct zd_av_sync av;

    zd_av_init(&av, 16, 30, 10);
    ZD_CHECK_EQ(av.frame_duration_ms, 16u);

    /* On time -> render. */
    ZD_CHECK_EQ(zd_av_schedule(&av, 0), ZD_AV_RENDER);
    /* Early beyond the window -> wait; inside the window -> render. */
    ZD_CHECK_EQ(zd_av_schedule(&av, 100), ZD_AV_WAIT);
    ZD_CHECK_EQ(zd_av_schedule(&av, 10), ZD_AV_RENDER);

    /* Clock moves; a frame 50ms in the past (drop window 30) drops. */
    ZD_CHECK_EQ(zd_av_advance(&av, 50), 1);
    ZD_CHECK_EQ(zd_av_schedule(&av, 0), ZD_AV_DROP);
    ZD_CHECK_EQ(av.stats.drops, 1u);
    ZD_CHECK_EQ(av.stats.renders, 2u);
    ZD_CHECK_EQ(av.stats.waits, 1u);

    /* Underrun freezes the clock: no advance, no manufactured drops. */
    zd_av_audio_underrun(&av);
    ZD_CHECK_EQ(av.stats.underruns, 1u);
    ZD_CHECK_EQ(zd_av_advance(&av, 50), 0);
    ZD_CHECK_EQ(zd_av_schedule(&av, 0), ZD_AV_WAIT);
    ZD_CHECK_EQ(av.stats.drops, 1u); /* unchanged while stalled */
    zd_av_audio_ready(&av);
    ZD_CHECK_EQ(zd_av_advance(&av, 50), 1);
    ZD_CHECK_EQ(zd_av_schedule(&av, 0), ZD_AV_DROP);
    ZD_CHECK_EQ(av.stats.drops, 2u);

    ZD_CHECK_EQ(zd_av_schedule(0, 0), ZD_AV_DROP);
    zd_av_init(0, 16, 30, 10); /* null-safe */
}

void zd_test_avcodec_suite(void) {
    printf("  suite: media codec + av sync\n");
    ZD_RUN(test_wav_parse);
    ZD_RUN(test_adpcm_vector_and_clamps);
    ZD_RUN(test_av_sync_clock);
}
