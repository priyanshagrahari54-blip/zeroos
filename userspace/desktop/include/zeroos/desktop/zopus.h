/* ZeroOS desktop — zopus: Opus audio decoder (CELT-only packets first).
 *
 * Input is one raw Opus packet (RFC 6716 §3: TOC byte + frames, no Ogg
 * container — zdemux handles that). CELT-only configs 16-19 decode to PCM;
 * SILK/hybrid configs are rejected with -ZD_ENODEV until the SILK layer
 * lands. Decoder core is the verbatim libopus CELT decoder (BSD-3-Clause).
 */
#ifndef ZEROOS_DESKTOP_ZOPUS_H
#define ZEROOS_DESKTOP_ZOPUS_H

#include <stdint.h>
#include <zeroos/desktop/common.h>

#ifndef ZOPUS_MAX_CH
#define ZOPUS_MAX_CH 2
#endif
/* 120 ms of audio at 48 kHz is the largest one-packet decode (6x20 ms). */
#define ZOPUS_MAX_SAMPLES 5760

struct zopus_ctx {
    /* config */
    uint32_t sample_rate;      /* 8000/12000/16000/24000/48000 */
    uint8_t channels;          /* 1..2 (output channels) */

    /* per-packet result metadata */
    uint8_t bandwidth;         /* 0=NB 1=WB 2=SWB 3=FB of last packet */
    uint16_t frame_samples;    /* samples/ch per CELT frame of last packet */

    /* libopus CELT decoder state (blob; sized for stereo, runtime checked) */
    _Alignas(16) uint8_t dec[18432];

    /* scratch (one CELT frame, float, interleaved) */
    float scratch[960 * ZOPUS_MAX_CH];

    /* output PCM (interleaved int16), owned by ctx like zaac */
    int16_t pcm[ZOPUS_MAX_SAMPLES * ZOPUS_MAX_CH];
    uint32_t pcm_samples;      /* samples per channel, valid after decode */
};

/* 0 / -ZD_EINVAL. channels 1..2; sample_rate selects the output rate. */
int zopus_init(struct zopus_ctx *c, uint32_t sample_rate, uint8_t channels);

/* Decode one raw Opus packet into c->pcm (interleaved int16).
 * Returns samples per channel (>=0) or:
 *   -ZD_EINVAL   malformed packet / bad args
 *   -ZD_ENODEV   SILK or hybrid packet (not yet supported)
 *   -ZD_ESTATE   context not initialised / decoder state overflow */
int zopus_decode(struct zopus_ctx *c, const uint8_t *packet, uint32_t len);

#endif /* ZEROOS_DESKTOP_ZOPUS_H */
