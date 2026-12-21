/* zaac — AAC-LC decoder battery tests: ADTS/frame parse level. */
#include "zeroos/desktop/zaac.h"
#include "test_harness.h"
#include <string.h>

/* minimal ADTS header, LC, 44100 Hz, 2 ch, frame_len filled by caller */
static uint32_t mk_adts(uint8_t *o, uint32_t body, int profile_code, int sr_idx, int ch) {
    uint32_t fl = 7 + body;
    o[0] = 0xFF;
    o[1] = 0xF1;
    o[2] = (uint8_t)((profile_code << 6) | (sr_idx << 2) | ((ch >> 2) & 1));
    o[3] = (uint8_t)(((ch & 3) << 6) | ((fl >> 11) & 3));
    o[4] = (uint8_t)((fl >> 3) & 0xFF);
    o[5] = (uint8_t)(((fl & 7) << 5) | 0x1F);
    o[6] = 0xFC;
    return fl;
}

/* one raw SCE: ID_SCE(0) + tag + global_gain + ics (max_sfb=0, long
 * window) + no pulse/tns/gain + ID_END. 32 bits, byte-aligned. */
static uint32_t mk_sce_empty(uint8_t *o) {
    /* bits: 000 (SCE) 0000 (tag) 00000000 (global_gain) 0 (reserved)
     * 00 (ONLY_LONG) 0 (shape) 000000 (max_sfb=0) 0 (no predictor)
     * 0 (no pulse) 0 (no tns) 0 (no gain control) 111 (ID_END) */
    o[0] = 0x00; /* SCE + tag + gain[7:2] */
    o[1] = 0x00; /* gain[1:0] + reserved/win/shape/max_sfb[5:2] */
    o[2] = 0x00; /* max_sfb[1:0] + pred + pulse + tns + gain + end[1] */
    o[3] = 0x07; /* end[2:3]=11 in low bits: bits 29..31 = 111 */
    return 4;
}

void zd_test_zaac_suite(void);
void zd_test_zaac_suite(void) {
    struct zaac_ctx c;
    uint8_t buf[512];
    uint32_t n;

    zd_test_current = "zaac";

    /* init + config */
    ZD_CHECK(zaac_init(&c, 44100, 2) == 0);
    ZD_CHECK(c.sample_rate == 44100 && c.channels == 2 && c.frame_len == 1024);
    ZD_CHECK(zaac_init(NULL, 44100, 2) == -ZD_EINVAL);
    ZD_CHECK(zaac_init(&c, 44100, 0) == -ZD_EINVAL);

    /* ADTS: non-LC profile rejected */
    n = mk_adts(buf, 8, 0 /* Main */, 4, 2);
    memset(buf + 7, 0, 8);
    buf[7] = 0xE0; /* END quickly */
    ZD_CHECK(zaac_decode(&c, buf, n) == -ZD_EINVAL);

    /* ADTS: LC accepted, config taken from the header (sr 44100 -> idx 4) */
    n = mk_adts(buf, 8, 1 /* LC */, 4, 1);
    memset(buf + 7, 0, 8);
    buf[7] = 0xE0;
    ZD_CHECK(zaac_init(&c, 48000, 2) == 0);
    {
        int r = zaac_decode(&c, buf, n);
        ZD_CHECK(r >= 0);
        ZD_CHECK(c.sample_rate == 44100);
    }

    /* raw SCE with max_sfb=0 parses and reports a frame */
    {
        uint8_t raw[8];
        uint32_t m = mk_sce_empty(raw);
        ZD_CHECK(zaac_init(&c, 44100, 1) == 0);
        ZD_CHECK(zaac_decode(&c, raw, m) == 1);
        ZD_CHECK(c.channels == 1);
    }

    /* garbage is rejected */
    ZD_CHECK(zaac_decode(&c, buf, 1) == -ZD_EINVAL);
}
