#ifndef ZEROOS_AUDIO_CORE_H
#define ZEROOS_AUDIO_CORE_H
#include "types.h"
#define AUDIO_RING_MAX_FRAMES 4096
struct audio_ring { int16_t *samples; uint32_t capacity,read_at,write_at,used,underruns,overruns; };
int audio_ring_init(struct audio_ring *r,int16_t *storage,uint32_t frames);
uint32_t audio_ring_write(struct audio_ring *r,const int16_t *samples,uint32_t frames);
uint32_t audio_ring_read(struct audio_ring *r,int16_t *samples,uint32_t frames);

/* --- ZeroSpatial 3D Surround DSP Engine (Honest, Open, Zero-FP) ---
 * NOTE: This is ZeroOS's own original spatial audio DSP (NOT proprietary
 * Dolby Atmos; ZeroOS never claims or spoofs a Dolby license).
 * Provides Mid/Side stereo widening, 16-sample Haas ITD delay line for
 * 3D headphone/earbud immersion, 1-pole bass shelf, voice clarity lift,
 * and brick-wall soft limiting on 48 kHz int16_t stereo PCM.
 */
#define ZSPATIAL_DELAY_LEN 16U

enum zspatial_mode {
    ZSPATIAL_OFF            = 0,
    ZSPATIAL_STEREO_WIDE    = 1,
    ZSPATIAL_CINEMA_3D      = 2,
    ZSPATIAL_HEADPHONE_HRTF = 3,
    ZSPATIAL_NIGHT_VOICE    = 4
};

struct zspatial_ctx {
    uint8_t mode;
    uint8_t width_pct;        /* 100 = neutral, up to 180 = wide soundstage */
    uint8_t bass_boost_pct;   /* 0..60 */
    uint8_t voice_lift_pct;   /* 0..40 */
    uint8_t crossfeed_pct;    /* 0..35 (headphone HRTF bleed) */
    uint8_t air_treble_pct;   /* 0..40 (8 kHz sparkle / Atmos-style height cue) */
    uint8_t height_refl_pct;  /* 0..30 (subtle virtual room reflection) */
    uint8_t delay_idx;
    int32_t lp_l;             /* 1-pole low-pass bass integrator (L) */
    int32_t lp_r;             /* 1-pole low-pass bass integrator (R) */
    int32_t prev_l;           /* 1-sample high-pass air differentiator (L) */
    int32_t prev_r;           /* 1-sample high-pass air differentiator (R) */
    int16_t delay_l[ZSPATIAL_DELAY_LEN];
    int16_t delay_r[ZSPATIAL_DELAY_LEN];
    uint64_t frames_processed;
    uint32_t clips_prevented;
};

void zspatial_init(struct zspatial_ctx *ctx, enum zspatial_mode mode);
int zspatial_process_stereo(struct zspatial_ctx *ctx, int16_t *pcm_lr,
                            uint32_t frames);

#endif
