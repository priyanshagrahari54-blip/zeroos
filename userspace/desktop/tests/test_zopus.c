#include "zeroos/desktop/zopus.h"
#include "test_harness.h"
#include "zopus_vectors.h"

/* zopus: Opus CELT decoder. Vectors are real libopus CELT-only packets
 * (tools/zopus_gen_vectors.py); expected PCM is byte-exact. */

static struct zopus_ctx zopus_blob; /* aligned: holds float scratch */

static struct zopus_ctx *zopus_test_ctx(void)
{
    return &zopus_blob;
}

static void test_zopus_golden(void)
{
    struct zopus_ctx *c = zopus_test_ctx();
    long acc;
    int i, n;

    /* mono 20ms @48k */
    ZD_CHECK_OK(zopus_init(c, 48000, 1));
    acc = 0;
    for (i = 0; i < ZV_tone48_mono_20ms_NPKTS; i++) {
        n = zopus_decode(c, v_tone48_mono_20ms_packets + v_tone48_mono_20ms_offsets[i],
                         v_tone48_mono_20ms_sizes[i]);
        ZD_CHECK(n > 0);
        if (n <= 0) break;
        ZD_CHECK_EQ((long)c->pcm_samples, n);
        ZD_CHECK(memcmp(c->pcm, v_tone48_mono_20ms_pcm + acc, (size_t)n * 2) == 0);
        acc += n;
    }
    ZD_CHECK_EQ(acc, ZV_tone48_mono_20ms_SAMP);

    /* stereo 10ms @48k */
    ZD_CHECK_OK(zopus_init(c, 48000, 2));
    acc = 0;
    for (i = 0; i < ZV_tone48_stereo_10ms_NPKTS; i++) {
        n = zopus_decode(c, v_tone48_stereo_10ms_packets + v_tone48_stereo_10ms_offsets[i],
                         v_tone48_stereo_10ms_sizes[i]);
        ZD_CHECK(n > 0);
        if (n <= 0) break;
        ZD_CHECK(memcmp(c->pcm, v_tone48_stereo_10ms_pcm + acc * 2, (size_t)n * 4) == 0);
        acc += n;
    }
    ZD_CHECK_EQ(acc, ZV_tone48_stereo_10ms_SAMP);

    /* mono 5ms @16k API */
    ZD_CHECK_OK(zopus_init(c, 16000, 1));
    acc = 0;
    for (i = 0; i < ZV_tone16_mono_5ms_NPKTS; i++) {
        n = zopus_decode(c, v_tone16_mono_5ms_packets + v_tone16_mono_5ms_offsets[i],
                         v_tone16_mono_5ms_sizes[i]);
        ZD_CHECK(n > 0);
        if (n <= 0) break;
        ZD_CHECK(memcmp(c->pcm, v_tone16_mono_5ms_pcm + acc, (size_t)n * 2) == 0);
        acc += n;
    }
    ZD_CHECK_EQ(acc, ZV_tone16_mono_5ms_SAMP);

    /* stereo 2.5ms @48k */
    ZD_CHECK_OK(zopus_init(c, 48000, 2));
    acc = 0;
    for (i = 0; i < ZV_tone48_stereo_2ms5_NPKTS; i++) {
        n = zopus_decode(c, v_tone48_stereo_2ms5_packets + v_tone48_stereo_2ms5_offsets[i],
                         v_tone48_stereo_2ms5_sizes[i]);
        ZD_CHECK(n > 0);
        if (n <= 0) break;
        ZD_CHECK(memcmp(c->pcm, v_tone48_stereo_2ms5_pcm + acc * 2, (size_t)n * 4) == 0);
        acc += n;
    }
    ZD_CHECK_EQ(acc, ZV_tone48_stereo_2ms5_SAMP);
}

static void test_zopus_api(void)
{
    static const int rates[5] = {48000, 24000, 16000, 12000, 8000};
    struct zopus_ctx *c = zopus_test_ctx();
    unsigned char bad[8] = {0};
    int r, ch;

    for (r = 0; r < 5; r++)
        for (ch = 1; ch <= 2; ch++)
            ZD_CHECK_OK(zopus_init(c, rates[r], ch));
    ZD_CHECK_ERR(zopus_init(c, 44100, 1), ZD_EINVAL);
    ZD_CHECK_ERR(zopus_init(c, 48000, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zopus_init(c, 48000, 3), ZD_EINVAL);
    ZD_CHECK_ERR(zopus_init(NULL, 48000, 1), ZD_EINVAL);

    ZD_CHECK_OK(zopus_init(c, 48000, 2));
    ZD_CHECK_ERR(zopus_decode(NULL, bad, 8), ZD_EINVAL);
    ZD_CHECK_ERR(zopus_decode(c, NULL, 8), ZD_EINVAL);
    ZD_CHECK_ERR(zopus_decode(c, bad, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zopus_decode(c, bad, 8000), ZD_EINVAL);
    bad[0] = 0x08; /* config 1: SILK NB */
    ZD_CHECK_ERR(zopus_decode(c, bad, 8), ZD_ENODEV);
    bad[0] = 0x78; /* config 15: hybrid */
    ZD_CHECK_ERR(zopus_decode(c, bad, 8), ZD_ENODEV);
    bad[0] = 0x00; /* config 0: SILK NB 10ms */
    ZD_CHECK_ERR(zopus_decode(c, bad, 8), ZD_ENODEV);
    bad[0] = 0xFA; bad[1] = 0x01; /* VBR code 2, impossible size */
    ZD_CHECK(zopus_decode(c, bad, 2) < 0);
}

static void test_zopus_convert(void)
{
    struct zopus_ctx *c = zopus_test_ctx();
    int i, n;

    /* mono packet with stereo output: L == R duplicated */
    ZD_CHECK_OK(zopus_init(c, 48000, 2));
    n = zopus_decode(c, v_tone48_mono_20ms_packets, v_tone48_mono_20ms_sizes[0]);
    ZD_CHECK(n > 0);
    for (i = 0; i < n; i++)
        ZD_CHECK_EQ(c->pcm[2 * i], c->pcm[2 * i + 1]);

    /* stereo packet with mono output: average */
    ZD_CHECK_OK(zopus_init(c, 48000, 1));
    n = zopus_decode(c, v_tone48_stereo_10ms_packets, v_tone48_stereo_10ms_sizes[0]);
    ZD_CHECK(n > 0);
    for (i = 0; i < n; i++) {
        const short *st = v_tone48_stereo_10ms_pcm + 2 * i;
        int d = (int)c->pcm[i] - (st[0] + st[1]) / 2;
        if (d < 0) d = -d;
        ZD_CHECK(d <= 1); /* float avg rounds; ints truncate -> +/-1 */
    }
}

static void suite(void) {
  ZD_RUN(test_zopus_golden);
  ZD_RUN(test_zopus_api);
  ZD_RUN(test_zopus_convert);
}

void zd_test_zopus_suite(void) {
  zd_test_current = "zopus";
  suite();
}
