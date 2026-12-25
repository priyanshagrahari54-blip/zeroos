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

/* Equalizer APO / Peace-style 3-band integer EQ + zero-clipping loudness
 * maximizer (designed for weak G560 laptop speakers, zero float/heap). */
enum zeq_preset {
    ZEQ_FLAT = 0,
    ZEQ_BASS_BOOST,
    ZEQ_VOCAL_CLARITY,
    ZEQ_LOUDNESS_MAX,
    ZEQ_CINEMA
};

struct zeq_ctx {
    uint8_t preset;
    int8_t  preamp_db;   /* -6..+9 dB safe digital gain */
    int8_t  bass_db;     /* -6..+8 dB low shelf */
    int8_t  mid_db;      /* -6..+6 dB vocal band */
    int8_t  treble_db;   /* -6..+8 dB air/clarity shelf */
    uint8_t limiter_on;  /* 1 = brickwall soft-limiter prevents clipping */
    int32_t lp_l;
    int32_t lp_r;
    int32_t prev_l;
    int32_t prev_r;
    uint32_t clips_limited;
};

void zeq_init_preset(struct zeq_ctx *ctx, enum zeq_preset preset);
int  zeq_process_stereo(struct zeq_ctx *ctx, int16_t *pcm_lr, uint32_t frames);

/* Conexant CX20585 (14F1:5069) Microphone Input DSP (freestanding, zero FP):
 * DC-offset blocker -> noise gate -> voice clarity -> AGC -> soft limiter ->
 * live peak/RMS level meter (0..100%). */
struct zmic_ctx {
    uint8_t  muted;
    uint8_t  noise_gate_on;
    uint8_t  agc_on;
    uint8_t  gain_db;         /* 0..18 dB safe digital mic boost */
    uint16_t gate_thresh;     /* 0..4000 amplitude threshold */
    uint16_t target_peak;     /* AGC target amplitude */
    uint8_t  level_pct;       /* live output meter 0..100% */
    uint8_t  gate_active;     /* 1 = currently gating background hiss */
    int32_t  dc_prev_in;
    int32_t  dc_prev_out;
    uint32_t peak_abs;
    uint32_t clips_limited;
    uint64_t samples_processed;
};

void zmic_init(struct zmic_ctx *ctx, uint8_t gain_db);
int  zmic_process_mono(struct zmic_ctx *ctx, int16_t *pcm_mono, uint32_t samples);

/* Stage D1: Per-App Multi-Stream Stereo Mixer (Q8 gain, saturating clamp) &
 * Pure-Integer Q16 Linear Resampler (44.1 <-> 48 kHz, zero FP/SIMD). */
struct zaudio_stream_in {
    const int16_t *pcm_lr;
    uint16_t vol_q8;  /* 0..256 (256 = 1.0x unity) */
    uint8_t  muted;
    uint8_t  reserved;
};

int zaudio_mix_streams(const struct zaudio_stream_in *streams, uint32_t num_streams,
                       int16_t *out_lr, uint32_t frames);

/* Resamples interleaved stereo PCM from src_rate_hz to dst_rate_hz using a
 * 32-bit Q16 phase accumulator. Returns output frames written, or -1 on error. */
int zaudio_resample_stereo_q16(const int16_t *in_lr, uint32_t in_frames,
                               uint32_t src_rate_hz,
                               int16_t *out_lr, uint32_t out_cap_frames,
                               uint32_t dst_rate_hz);

#endif
