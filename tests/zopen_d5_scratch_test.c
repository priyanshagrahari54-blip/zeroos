#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "zopen_d5_scratch.h"

int main(void)
{
    /* 1. Official NIST FIPS 180-4 SHA-256("abc") test vector */
    const uint8_t abc[3] = { 'a', 'b', 'c' };
    const uint8_t expect[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    uint8_t digest[32];
    zsha256_hash(abc, 3U, digest);
    assert(zsha256_equal_ct(digest, expect) == 1);

    /* 2. Open 4:1 IMA-ADPCM round-trip on ramp signal */
    struct zima_state enc, dec;
    zima_init(&enc); zima_init(&dec);
    int32_t max_err = 0;
    for (int i = 0; i < 64; ++i) {
        int16_t s = (int16_t)(i * 250);
        uint8_t n = zima_encode_sample(&enc, s);
        int16_t r = zima_decode_sample(&dec, n);
        int32_t e = (int32_t)s - (int32_t)r;
        if (e < 0) e = -e;
        if (e > max_err) max_err = e;
    }
    assert(max_err < 1200);

    /* 3. Open 3D binaural ITD delay-line + head-shadow LPF */
    struct zhrtf_ctx hrtf;
    zhrtf_init(&hrtf);
    int16_t pcm[64];
    for (int i = 0; i < 32; ++i) { pcm[i * 2] = 8000; pcm[i * 2 + 1] = 8000; }
    zhrtf_process_stereo(&hrtf, pcm, 32U, 70, 64U);
    assert(pcm[1] > pcm[0]); /* Left delayed/filtered at +70 deg right */

    /* 4. Open 802.11n Minstrel RC + Beacon IE scanner */
    struct z80211_rc rc;
    z80211_rc_init(&rc);
    for (int i = 0; i < 20; ++i) z80211_rc_report(&rc, 7U, 1);
    for (int i = 0; i < 20; ++i) z80211_rc_report(&rc, 6U, 0);
    assert(rc.best_mcs == 7U);

    const uint8_t ies[] = {
        0, 6, 'Z','E','R','O','O','S',
        3, 1, 6,
        48, 2, 1, 0,
        45, 2, 0, 0
    };
    struct z80211_beacon_info bi;
    assert(z80211_parse_beacon_ies(ies, sizeof(ies), &bi) == 0);
    assert(strcmp(bi.ssid, "ZEROOS") == 0 && bi.channel == 6U &&
           bi.has_rsn_wpa2 == 1U && bi.has_ht_80211n == 1U);

    /* 5. Mini stack-based portable app VM: (6 + 7) * 3 = 39 */
    const struct zsvm_insn prog[] = {
        { ZSVM_PUSH, {0}, 6 },
        { ZSVM_PUSH, {0}, 7 },
        { ZSVM_ADD,  {0}, 0 },
        { ZSVM_PUSH, {0}, 3 },
        { ZSVM_MUL,  {0}, 0 },
        { ZSVM_RET,  {0}, 0 },
    };
    int32_t res = 0;
    assert(zsvm_exec(prog, 6U, 20U, &res) == 0 && res == 39);
    assert(zsvm_exec(prog, 6U, 3U, &res) == -1); /* fuel guard */

    printf("zopen-d5-scratch-test: PASS (sha256-nist+ima-adpcm+hrtf+80211n-rc+zsvm)\n");
    return 0;
}
