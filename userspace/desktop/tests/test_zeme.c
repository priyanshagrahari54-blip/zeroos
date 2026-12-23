#include "zeroos/desktop/zeme.h"
#include "test_harness.h"
#include "zeme_vectors.h"

/* zeme: AES-128-CTR CENC ClearKey decrypt. Vectors from
 * tools/zeme_gen_vectors.py (openssl = independent AES reference). */

static struct zeme_ctx zeme_c;

static void test_zeme_kat(void)
{
    /* FIPS-197 AES-128 known-answer through the CTR API:
     * zero buffer XORed with AES(key, pt-block) yields the block ciphertext
     * when the counter block equals the plaintext block. */
    uint8_t buf[16] = {0};
    ZD_CHECK_OK(zeme_set_key(&zeme_c, v_zeme_kat_key));
    ZD_CHECK_OK(zeme_ctr_xor(&zeme_c, v_zeme_kat_pt, 0, buf, 16));
    ZD_CHECK(memcmp(buf, v_zeme_kat_ct, 16) == 0);
}

static void test_zeme_ctr(void)
{
    uint8_t buf[37];
    memcpy(buf, v_zeme_ctr_pt, 37);
    ZD_CHECK_OK(zeme_set_key(&zeme_c, v_zeme_ctr_key));
    ZD_CHECK_OK(zeme_ctr_xor(&zeme_c, v_zeme_ctr_iv, 0, buf, 37));
    ZD_CHECK(memcmp(buf, v_zeme_ctr_ct, 37) == 0);

    /* block_offset continues the stream: offset 2 == bytes 32..36 of the
     * same keystream. */
    memcpy(buf, v_zeme_ctr_pt + 32, 5);
    ZD_CHECK_OK(zeme_ctr_xor(&zeme_c, v_zeme_ctr_iv, 2, buf, 5));
    ZD_CHECK(memcmp(buf, v_zeme_ctr_ct + 32, 5) == 0);
}

static void test_zeme_cenc(void)
{
    uint8_t sample[64];

    /* subsample case: clear bytes untouched, protected regions decrypt
     * with one continuous keystream across subsample boundaries. */
    memcpy(sample, v_zeme_cenc_sample, 64);
    ZD_CHECK_OK(zeme_set_key(&zeme_c, v_zeme_cenc_key));
    ZD_CHECK_OK(zeme_decrypt_sample(&zeme_c, v_zeme_cenc_iv, sample, 64,
                                    v_zeme_cenc_subs, 3));
    ZD_CHECK(memcmp(sample, v_zeme_cenc_plain, 64) == 0);

    /* full-sample case */
    memcpy(sample, v_zeme_full_ct, 48);
    ZD_CHECK_OK(zeme_set_key(&zeme_c, v_zeme_ctr_key));
    ZD_CHECK_OK(zeme_decrypt_sample(&zeme_c, v_zeme_ctr_iv, sample, 48,
                                    NULL, 0));
    ZD_CHECK(memcmp(sample, v_zeme_full_plain, 48) == 0);
}

static void test_zeme_errors(void)
{
    struct zeme_ctx c = {0};
    uint8_t key[16] = {0}, iv[16] = {0}, buf[32] = {0};
    struct zeme_subsample s;

    ZD_CHECK_ERR(zeme_set_key(NULL, key), ZEME_EINVAL);
    ZD_CHECK_ERR(zeme_set_key(&c, NULL), ZEME_EINVAL);
    ZD_CHECK_ERR(zeme_ctr_xor(&c, iv, 0, buf, 16), ZEME_ESTATE); /* no key */
    ZD_CHECK_OK(zeme_set_key(&c, key));
    ZD_CHECK_ERR(zeme_ctr_xor(&c, NULL, 0, buf, 16), ZEME_EINVAL);
    ZD_CHECK_ERR(zeme_ctr_xor(&c, iv, 0, NULL, 16), ZEME_EINVAL);
    ZD_CHECK_ERR(zeme_decrypt_sample(&c, iv, buf, 32, NULL, 1), ZEME_EINVAL);

    /* subsample ranges must cover the sample exactly */
    s.clear = 8; s.protected = 4;
    ZD_CHECK_ERR(zeme_decrypt_sample(&c, iv, buf, 32, &s, 1), ZEME_EINVAL);
    s.clear = 8; s.protected = 32;
    ZD_CHECK_ERR(zeme_decrypt_sample(&c, iv, buf, 32, &s, 1), ZEME_EINVAL);
    s.clear = 40; s.protected = 0;
    ZD_CHECK_ERR(zeme_decrypt_sample(&c, iv, buf, 32, &s, 1), ZEME_EINVAL);
}

static void suite(void) {
  ZD_RUN(test_zeme_kat);
  ZD_RUN(test_zeme_ctr);
  ZD_RUN(test_zeme_cenc);
  ZD_RUN(test_zeme_errors);
}

void zd_test_zeme_suite(void) {
  zd_test_current = "zeme";
  suite();
}
