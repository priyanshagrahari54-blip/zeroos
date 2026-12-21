/* ZeroOS desktop — zaac: AAC-LC audio decoder (ADTS / raw AAC).
 *
 * Pure C11, no deps, pool-based state.  LC profile only: no SBR/PS/ER,
 * no prediction, no coupling.  Long + short windows, sine/KBD shapes,
 * MS/IS stereo, TNS, 8-bit-codebook pulse data.  Spectral Huffman
 * codebooks / scalefactor VLCs / scalefactor-band tables come from the
 * FFmpeg aactab.c data (LGPL-2.1+, attributed in zaac_tables.h).
 *
 * Decoder state lives in one caller-owned context (no malloc), matching
 * the zavc pattern so the media service can bound its decoder pool.
 */
#ifndef ZEROOS_DESKTOP_ZAAC_H
#define ZEROOS_DESKTOP_ZAAC_H

#include <stdint.h>
#include <zeroos/desktop/common.h>

#ifndef ZAAC_MAX_CH
#define ZAAC_MAX_CH 2
#endif
#define ZAAC_MAX_SFB 51
#define ZAAC_FRAME 1024 /* samples per channel per frame */

struct zaac_ctx {
    /* config */
    uint32_t sample_rate;
    uint8_t channels;      /* 1..2 */
    uint8_t profile;       /* must be 1 (AAC-LC) */
    uint8_t sr_idx;        /* 4-bit sample-rate index, 0x0f = explicit */
    uint16_t frame_len;    /* 1024 (long) — 960 not supported */

    /* bitstream state */
    uint8_t raw_frames;    /* 1 = raw AAC blocks (no ADTS) */
    uint8_t common_window; /* current frame */
    uint8_t ms_mask[ZAAC_MAX_SFB];
    uint8_t error;

    /* per-channel decode scratch */
    float overlap[ZAAC_MAX_CH][2 * ZAAC_FRAME]; /* OLA tail */
    float mdct[ZAAC_MAX_CH][2 * ZAAC_FRAME];
    float spec[ZAAC_MAX_CH][ZAAC_FRAME];
    int16_t sfb_top[ZAAC_MAX_CH][ZAAC_MAX_SFB];
    uint8_t sfb_cnt[ZAAC_MAX_CH];
    uint8_t win_seq[ZAAC_MAX_CH];
    uint8_t win_shape[ZAAC_MAX_CH];
    uint8_t num_windows[ZAAC_MAX_CH];


    /* output PCM (interleaved int16), owned by ctx for the frame API */
    int16_t pcm[ZAAC_FRAME * ZAAC_MAX_CH];
    uint32_t pcm_samples; /* per channel, valid after zaac_decode */
};

/* 0 / -ZD_EINVAL.  sr/channels are the ADTS defaults until a header is
 * parsed; raw mode is entered with zaac_config_raw. */
int zaac_init(struct zaac_ctx *c, uint32_t sample_rate, uint8_t channels);

/* Decode one ADTS frame (starting at the 0xFFF syncword) or one raw AAC
 * access unit.  Returns:
 *   1  -> frame decoded (pcm_samples * channels int16s in c->pcm)
 *   0  -> consumed, no output
 *  -ZD_* -> fail closed. */
int zaac_decode(struct zaac_ctx *c, const uint8_t *data, uint32_t len);

#endif /* ZEROOS_DESKTOP_ZAAC_H */
