/* WAV demuxer tests (zdemux).  Inputs are built byte by byte so every field
 * is visible in the test; partial inputs check the streaming contract. */

#include <zeroos/desktop/zdemux.h>
#include "test_harness.h"

/* Builds a RIFF/WAVE image into buf.  fmt_tag/channels/rate/bits set the fmt
 * chunk; byte_rate and align are written as given so tests can break them.
 * An odd-sized LIST chunk precedes data to exercise padding. */
static uint32_t build_wav(uint8_t *buf, uint32_t cap, uint16_t tag, uint16_t channels,
                          uint32_t rate, uint32_t byte_rate, uint16_t align, uint16_t bits,
                          const uint8_t *pcm, uint32_t pcm_len, uint32_t data_size_claim) {
    uint32_t p = 0;
#define PUT4(s) do { buf[p++] = (uint8_t)(s)[0]; buf[p++] = (uint8_t)(s)[1]; \
                     buf[p++] = (uint8_t)(s)[2]; buf[p++] = (uint8_t)(s)[3]; } while (0)
#define PUTLE32(v) do { uint32_t _v = (v); buf[p++] = (uint8_t)_v; buf[p++] = (uint8_t)(_v >> 8); \
                        buf[p++] = (uint8_t)(_v >> 16); buf[p++] = (uint8_t)(_v >> 24); } while (0)
#define PUTLE16(v) do { uint16_t _v = (v); buf[p++] = (uint8_t)_v; buf[p++] = (uint8_t)(_v >> 8); } while (0)
    (void)cap;
    PUT4("RIFF");
    PUTLE32(0); /* patched below */
    PUT4("WAVE");
    PUT4("fmt ");
    PUTLE32(16);
    PUTLE16(tag);
    PUTLE16(channels);
    PUTLE32(rate);
    PUTLE32(byte_rate);
    PUTLE16(align);
    PUTLE16(bits);
    PUT4("LIST");
    PUTLE32(3); /* odd size: 3 payload bytes + 1 pad byte */
    buf[p++] = 'a';
    buf[p++] = 'b';
    buf[p++] = 'c';
    buf[p++] = 0;
    PUT4("data");
    PUTLE32(data_size_claim);
    {
        uint32_t i;
        for (i = 0; i < pcm_len; ++i) buf[p++] = pcm[i];
    }
    {
        uint32_t riff = p - 8;
        buf[4] = (uint8_t)riff;
        buf[5] = (uint8_t)(riff >> 8);
        buf[6] = (uint8_t)(riff >> 16);
        buf[7] = (uint8_t)(riff >> 24);
    }
#undef PUT4
#undef PUTLE32
#undef PUTLE16
    return p;
}

static const uint8_t PCM16_MONO[8] = {0x01, 0x00, 0xff, 0x7f, 0x00, 0x80, 0x34, 0x12};

static void test_sniff(void) {
    uint8_t buf[12] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'};
    ZD_CHECK_EQ(zdm_sniff(buf, 12), ZDM_WAV);
    ZD_CHECK_EQ(zdm_sniff(buf, 11), ZDM_UNKNOWN);
    buf[8] = 'A';
    ZD_CHECK_EQ(zdm_sniff(buf, 12), ZDM_UNKNOWN);
    ZD_CHECK_EQ(zdm_sniff((const uint8_t *)"OggS\0\0\0\0\0\0\0\0", 12), ZDM_UNKNOWN);
}

static void test_pcm16_mono(void) {
    uint8_t buf[128];
    uint32_t n = build_wav(buf, sizeof(buf), 1, 1, 8000, 16000, 2, 16, PCM16_MONO, 8, 8);
    struct zdm_wav w;
    uint8_t out[16];
    int r;
    ZD_CHECK_OK(zdm_wav_parse(&w, buf, n));
    ZD_CHECK_EQ(w.format_tag, 1);
    ZD_CHECK_EQ(w.channels, 1);
    ZD_CHECK_EQ(w.sample_rate, 8000u);
    ZD_CHECK_EQ(w.block_align, 2);
    ZD_CHECK_EQ(w.bits_per_sample, 16);
    ZD_CHECK_EQ(w.frames, 4u);
    ZD_CHECK_EQ(w.data_len, 8u);
    ZD_CHECK(w.data_complete == 1);
    ZD_CHECK(w.data == buf + n - 8);
    r = zdm_wav_read_frames(&w, 1, 2, out, sizeof(out));
    ZD_CHECK_EQ(r, 4);
    ZD_CHECK(zd_memcmp(out, PCM16_MONO + 2, 4) == 0);
    ZD_CHECK_ERR(zdm_wav_read_frames(&w, 3, 2, out, sizeof(out)), ZD_EINVAL); /* past the end */
    ZD_CHECK_ERR(zdm_wav_read_frames(&w, 0, 4, out, 7), ZD_EOVERFLOW);
    ZD_CHECK_EQ(zdm_wav_read_frames(&w, 4, 0, out, 0), 0);
}

static void test_float_stereo(void) {
    /* 1 frame, 2 channels, float32 */
    static const uint8_t pcm[8] = {0, 0, 0x80, 0x3f, 0, 0, 0, 0x40}; /* 1.0f, 2.0f */
    uint8_t buf[128];
    uint32_t n = build_wav(buf, sizeof(buf), 3, 2, 48000, 48000 * 8, 8, 32, pcm, 8, 8);
    struct zdm_wav w;
    ZD_CHECK_OK(zdm_wav_parse(&w, buf, n));
    ZD_CHECK_EQ(w.format_tag, 3);
    ZD_CHECK_EQ(w.frames, 1u);
    ZD_CHECK_EQ(w.block_align, 8);
}

static void test_partial_inputs(void) {
    uint8_t buf[128];
    uint32_t n = build_wav(buf, sizeof(buf), 1, 1, 8000, 16000, 2, 16, PCM16_MONO, 8, 8);
    struct zdm_wav w;
    uint32_t cut;
    /* the header is 44 + 4 (LIST pad) bytes before data; every prefix up to the
     * first data byte must ask for more input, never succeed or misreport */
    for (cut = 0; cut < 12; ++cut) ZD_CHECK_ERR(zdm_wav_parse(&w, buf, cut), ZD_EAGAIN);
    for (cut = 12; cut < n - 8; ++cut) {
        int rc = zdm_wav_parse(&w, buf, cut);
        ZD_CHECK(rc == -ZD_EAGAIN);
    }
    /* first two data bytes present: one whole frame, data incomplete */
    ZD_CHECK_OK(zdm_wav_parse(&w, buf, n - 6));
    ZD_CHECK_EQ(w.frames, 1u);
    ZD_CHECK(w.data_complete == 0);
    ZD_CHECK_EQ(w.data_len, 2u);
    /* all data present: complete */
    ZD_CHECK_OK(zdm_wav_parse(&w, buf, n));
    ZD_CHECK(w.data_complete == 1 && w.frames == 4);
}

static void test_partial_frame_only(void) {
    /* a single byte of a 2-byte frame: no whole frame yet, ask for more */
    uint8_t buf[128];
    uint32_t n = build_wav(buf, sizeof(buf), 1, 1, 8000, 16000, 2, 16, PCM16_MONO, 8, 8);
    struct zdm_wav w;
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n - 7), ZD_EAGAIN);
}

static void test_rejects(void) {
    uint8_t buf[128];
    uint32_t n;
    struct zdm_wav w;
    /* unsupported format tag (WAVE_FORMAT_EXTENSIBLE) */
    n = build_wav(buf, sizeof(buf), 0xFFFE, 1, 8000, 16000, 2, 16, PCM16_MONO, 8, 8);
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n), ZD_EINVAL);
    /* zero channels, too many channels */
    n = build_wav(buf, sizeof(buf), 1, 0, 8000, 0, 0, 16, PCM16_MONO, 8, 8);
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n), ZD_EINVAL);
    n = build_wav(buf, sizeof(buf), 1, 9, 8000, 8000 * 18, 18, 16, PCM16_MONO, 8, 8);
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n), ZD_EINVAL);
    /* rate above the limit */
    n = build_wav(buf, sizeof(buf), 1, 1, 400000, 800000, 2, 16, PCM16_MONO, 8, 8);
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n), ZD_EINVAL);
    /* byte rate inconsistent with rate and block align */
    n = build_wav(buf, sizeof(buf), 1, 1, 8000, 15999, 2, 16, PCM16_MONO, 8, 8);
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n), ZD_EINVAL);
    /* block align that does not match channels * bytes */
    n = build_wav(buf, sizeof(buf), 1, 2, 8000, 8000 * 2, 2, 16, PCM16_MONO, 8, 8);
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n), ZD_EINVAL);
    /* bit depth not allowed for PCM, and float 16-bit */
    n = build_wav(buf, sizeof(buf), 1, 1, 8000, 8000 * 3, 3, 12, PCM16_MONO, 8, 8);
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n), ZD_EINVAL);
    n = build_wav(buf, sizeof(buf), 3, 1, 8000, 16000, 2, 16, PCM16_MONO, 8, 8);
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n), ZD_EINVAL);
    /* bad RIFF tag */
    n = build_wav(buf, sizeof(buf), 1, 1, 8000, 16000, 2, 16, PCM16_MONO, 8, 8);
    buf[0] = 'X';
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n), ZD_EINVAL);
    buf[0] = 'R';
    /* data chunk before fmt: nothing to interpret the samples with */
    {
        uint8_t raw[] = {'R', 'I', 'F', 'F', 16, 0, 0, 0, 'W', 'A', 'V', 'E', 'd', 'a', 't', 'a',
                         4, 0, 0, 0, 1, 2, 3, 4};
        ZD_CHECK_ERR(zdm_wav_parse(&w, raw, sizeof(raw)), ZD_EINVAL);
    }
    /* a chunk whose declared size runs past the buffer, before data: needs more input */
    {
        uint8_t raw[] = {'R', 'I', 'F', 'F', 4, 0, 0, 0, 'W', 'A', 'V', 'E', 'L', 'I', 'S', 'T',
                         0xff, 0, 0, 0};
        ZD_CHECK_ERR(zdm_wav_parse(&w, raw, sizeof(raw)), ZD_EAGAIN);
    }
    /* RIFF size below the minimum */
    n = build_wav(buf, sizeof(buf), 1, 1, 8000, 16000, 2, 16, PCM16_MONO, 8, 8);
    buf[4] = 2; buf[5] = 0; buf[6] = 0; buf[7] = 0;
    ZD_CHECK_ERR(zdm_wav_parse(&w, buf, n), ZD_EINVAL);
}

static void test_zero_length_data(void) {
    uint8_t buf[128];
    uint32_t n = build_wav(buf, sizeof(buf), 1, 1, 8000, 16000, 2, 16, PCM16_MONO, 0, 0);
    struct zdm_wav w;
    ZD_CHECK_OK(zdm_wav_parse(&w, buf, n));
    ZD_CHECK_EQ(w.frames, 0u);
    ZD_CHECK(w.data_complete == 1);
}

void zd_test_zdemux_suite(void) {
    ZD_RUN(test_sniff);
    ZD_RUN(test_pcm16_mono);
    ZD_RUN(test_float_stereo);
    ZD_RUN(test_partial_inputs);
    ZD_RUN(test_partial_frame_only);
    ZD_RUN(test_rejects);
    ZD_RUN(test_zero_length_data);
}
