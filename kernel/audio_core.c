#include "audio_core.h"
int audio_ring_init(struct audio_ring *r,int16_t *s,uint32_t n){if(!r||!s||!n||n>AUDIO_RING_MAX_FRAMES)return -1;r->samples=s;r->capacity=n;r->read_at=r->write_at=r->used=r->underruns=r->overruns=0;return 0;}
uint32_t audio_ring_write(struct audio_ring *r,const int16_t *s,uint32_t n){if(!r||!r->samples||(!s&&n))return 0;uint32_t done=0;while(done<n&&r->used<r->capacity){r->samples[r->write_at]=s[done++];r->write_at=(r->write_at+1U)%r->capacity;r->used++;}if(done<n)r->overruns++;return done;}
uint32_t audio_ring_read(struct audio_ring *r,int16_t *s,uint32_t n){if(!r||!r->samples||(!s&&n))return 0;uint32_t done=0;while(done<n&&r->used){s[done++]=r->samples[r->read_at];r->read_at=(r->read_at+1U)%r->capacity;r->used--;}if(done<n)r->underruns++;return done;}

static int16_t zsp_soft_limit(int32_t s, uint32_t *clips_out) {
    if (s > 32767) {
        if (clips_out) (*clips_out)++;
        return 32767;
    }
    if (s < -32768) {
        if (clips_out) (*clips_out)++;
        return -32768;
    }
    /* Gentle knee above +/-28000 prevents harsh digital clipping on bass hits. */
    if (s > 28000) {
        s = 28000 + ((s - 28000) >> 1);
        if (s > 32767) s = 32767;
    } else if (s < -28000) {
        s = -28000 + ((s + 28000) >> 1);
        if (s < -32768) s = -32768;
    }
    return (int16_t)s;
}

void zspatial_init(struct zspatial_ctx *ctx, enum zspatial_mode mode) {
    if (!ctx) return;
    for (uint32_t i = 0; i < sizeof(*ctx); ++i)
        ((uint8_t *)ctx)[i] = 0U;
    ctx->mode = (uint8_t)mode;
    switch (mode) {
    case ZSPATIAL_STEREO_WIDE:
        ctx->width_pct = 145U; ctx->bass_boost_pct = 20U;
        ctx->voice_lift_pct = 10U; ctx->crossfeed_pct = 0U;
        ctx->air_treble_pct = 15U; ctx->height_refl_pct = 8U;
        break;
    case ZSPATIAL_CINEMA_3D:
        ctx->width_pct = 175U; ctx->bass_boost_pct = 45U;
        ctx->voice_lift_pct = 22U; ctx->crossfeed_pct = 18U;
        ctx->air_treble_pct = 30U; ctx->height_refl_pct = 22U;
        break;
    case ZSPATIAL_HEADPHONE_HRTF:
        ctx->width_pct = 160U; ctx->bass_boost_pct = 32U;
        ctx->voice_lift_pct = 18U; ctx->crossfeed_pct = 28U;
        ctx->air_treble_pct = 24U; ctx->height_refl_pct = 16U;
        break;
    case ZSPATIAL_NIGHT_VOICE:
        ctx->width_pct = 110U; ctx->bass_boost_pct = 0U;
        ctx->voice_lift_pct = 35U; ctx->crossfeed_pct = 10U;
        ctx->air_treble_pct = 12U; ctx->height_refl_pct = 0U;
        break;
    case ZSPATIAL_OFF:
    default:
        ctx->width_pct = 100U; ctx->bass_boost_pct = 0U;
        ctx->voice_lift_pct = 0U; ctx->crossfeed_pct = 0U;
        ctx->air_treble_pct = 0U; ctx->height_refl_pct = 0U;
        break;
    }
}

int zspatial_process_stereo(struct zspatial_ctx *ctx, int16_t *pcm_lr,
                            uint32_t frames) {
    if (!ctx || (!pcm_lr && frames))
        return -1;
    if (ctx->mode == ZSPATIAL_OFF) {
        ctx->frames_processed += frames;
        return 0;
    }
    /* Precompute Q8 gains once per buffer (zero integer division in hot loop!). */
    int32_t width_q8  = (int32_t)(((uint32_t)ctx->width_pct * 256U) / 100U);
    int32_t voice_q8  = (int32_t)(((uint32_t)ctx->voice_lift_pct * 256U) / 200U);
    int32_t bass_q8   = (int32_t)(((uint32_t)ctx->bass_boost_pct * 256U) / 100U);
    int32_t air_q8    = (int32_t)(((uint32_t)ctx->air_treble_pct * 256U) / 200U);
    int32_t xfeed_q8  = (int32_t)(((uint32_t)ctx->crossfeed_pct * 256U) / 100U);
    int32_t height_q8 = (int32_t)(((uint32_t)ctx->height_refl_pct * 256U) / 400U);
    int32_t lp_l = ctx->lp_l, lp_r = ctx->lp_r;
    int32_t prev_l = ctx->prev_l, prev_r = ctx->prev_r;
    uint8_t d_idx = ctx->delay_idx;

    for (uint32_t i = 0; i < frames; ++i) {
        int32_t l = pcm_lr[i * 2U];
        int32_t r = pcm_lr[i * 2U + 1U];

        /* 1. Mid/Side decomposition for true stereo soundstage expansion. */
        int32_t mid = (l + r) >> 1;
        int32_t side = (((l - r) >> 1) * width_q8) >> 8;

        /* 2. Voice clarity presence lift on center (Mid) channel. */
        if (voice_q8)
            mid += (mid * voice_q8) >> 8;

        int32_t ol = mid + side;
        int32_t or_ = mid - side;

        /* 3. 1-pole low-pass bass shelf (~140 Hz @ 48 kHz, Q4 shift). */
        lp_l += (ol - lp_l) >> 4;
        lp_r += (or_ - lp_r) >> 4;
        if (bass_q8) {
            ol += (lp_l * bass_q8) >> 8;
            or_ += (lp_r * bass_q8) >> 8;
        }

        /* 4. Air treble sparkle (1-sample diff high-pass cue). */
        int32_t air_l = ol - prev_l;
        int32_t air_r = or_ - prev_r;
        prev_l = ol;
        prev_r = or_;
        if (air_q8) {
            ol += (air_l * air_q8) >> 8;
            or_ += (air_r * air_q8) >> 8;
        }

        /* 5. Haas ITD delayed crossfeed + virtual overhead room reflection. */
        uint8_t tap = (uint8_t)((d_idx + 1U) & (ZSPATIAL_DELAY_LEN - 1U));
        uint8_t htap = (uint8_t)((d_idx + 7U) & (ZSPATIAL_DELAY_LEN - 1U));
        int32_t dl = ctx->delay_l[tap];
        int32_t dr = ctx->delay_r[tap];
        int32_t hl = ctx->delay_l[htap];
        int32_t hr = ctx->delay_r[htap];
        ctx->delay_l[d_idx] = (int16_t)zsp_soft_limit(ol, 0);
        ctx->delay_r[d_idx] = (int16_t)zsp_soft_limit(or_, 0);
        d_idx = tap;
        if (xfeed_q8) {
            ol += (dr * xfeed_q8) >> 8;
            or_ += (dl * xfeed_q8) >> 8;
        }
        if (height_q8) {
            int32_t hsum = ((hl + hr) * height_q8) >> 8;
            ol += hsum;
            or_ += hsum;
        }

        pcm_lr[i * 2U]      = zsp_soft_limit(ol, &ctx->clips_prevented);
        pcm_lr[i * 2U + 1U] = zsp_soft_limit(or_, &ctx->clips_prevented);
    }
    ctx->lp_l = lp_l;
    ctx->lp_r = lp_r;
    ctx->prev_l = prev_l;
    ctx->prev_r = prev_r;
    ctx->delay_idx = d_idx;
    ctx->frames_processed += frames;
    return 0;
}

static int32_t zeq_db_to_q8(int8_t db) {
    /* Exact integer Q8 lookup for -6..+9 dB (256 = 0 dB unity). */
    static const uint16_t lut[16] = {
        128, 144, 161, 181, 203, 228, /* -6..-1 dB */
        256,                          /*  0 dB */
        287, 322, 362, 406, 455, 511, 573, 643, 721 /* +1..+9 dB */
    };
    int32_t idx = (int32_t)db + 6;
    if (idx < 0) idx = 0;
    if (idx > 15) idx = 15;
    return (int32_t)lut[idx];
}

void zeq_init_preset(struct zeq_ctx *ctx, enum zeq_preset preset) {
    if (!ctx) return;
    ctx->preset = (uint8_t)preset;
    ctx->limiter_on = 1U;
    ctx->lp_l = ctx->lp_r = ctx->prev_l = ctx->prev_r = 0;
    ctx->clips_limited = 0U;
    switch (preset) {
    case ZEQ_BASS_BOOST:
        ctx->preamp_db = 2; ctx->bass_db = 6; ctx->mid_db = 0; ctx->treble_db = 2;
        break;
    case ZEQ_VOCAL_CLARITY:
        ctx->preamp_db = 3; ctx->bass_db = -1; ctx->mid_db = 5; ctx->treble_db = 3;
        break;
    case ZEQ_LOUDNESS_MAX:
        ctx->preamp_db = 7; ctx->bass_db = 4; ctx->mid_db = 2; ctx->treble_db = 4;
        break;
    case ZEQ_CINEMA:
        ctx->preamp_db = 4; ctx->bass_db = 5; ctx->mid_db = 2; ctx->treble_db = 3;
        break;
    default:
        ctx->preamp_db = 0; ctx->bass_db = 0; ctx->mid_db = 0; ctx->treble_db = 0;
        break;
    }
}

int zeq_process_stereo(struct zeq_ctx *ctx, int16_t *pcm_lr, uint32_t frames) {
    if (!ctx || (!pcm_lr && frames))
        return -1;
    int32_t g_pre = zeq_db_to_q8(ctx->preamp_db);
    int32_t g_bas = zeq_db_to_q8(ctx->bass_db) - 256;
    int32_t g_mid = zeq_db_to_q8(ctx->mid_db) - 256;
    int32_t g_trb = zeq_db_to_q8(ctx->treble_db) - 256;
    int32_t lp_l = ctx->lp_l, lp_r = ctx->lp_r;
    int32_t prev_l = ctx->prev_l, prev_r = ctx->prev_r;
    uint8_t lim_on = ctx->limiter_on;
    uint32_t clips = ctx->clips_limited;
    for (uint32_t i = 0; i < frames; ++i) {
        int32_t l = (pcm_lr[i * 2U] * g_pre) >> 8;
        int32_t r = (pcm_lr[i * 2U + 1U] * g_pre) >> 8;
        lp_l += (l - lp_l) >> 4;
        lp_r += (r - lp_r) >> 4;
        int32_t hi_l = l - prev_l;
        int32_t hi_r = r - prev_r;
        prev_l = l;
        prev_r = r;
        int32_t mid_l = l - lp_l - (hi_l >> 1);
        int32_t mid_r = r - lp_r - (hi_r >> 1);
        int32_t ol = l + ((lp_l * g_bas + mid_l * g_mid + hi_l * g_trb) >> 8);
        int32_t or_ = r + ((lp_r * g_bas + mid_r * g_mid + hi_r * g_trb) >> 8);
        if (lim_on) {
            pcm_lr[i * 2U]      = zsp_soft_limit(ol, &clips);
            pcm_lr[i * 2U + 1U] = zsp_soft_limit(or_, &clips);
        } else {
            if (ol > 32767) ol = 32767;
            if (ol < -32768) ol = -32768;
            if (or_ > 32767) or_ = 32767;
            if (or_ < -32768) or_ = -32768;
            pcm_lr[i * 2U] = (int16_t)ol;
            pcm_lr[i * 2U + 1U] = (int16_t)or_;
        }
    }
    ctx->lp_l = lp_l;
    ctx->lp_r = lp_r;
    ctx->prev_l = prev_l;
    ctx->prev_r = prev_r;
    ctx->clips_limited = clips;
    return 0;
}

void zmic_init(struct zmic_ctx *ctx, uint8_t gain_db) {
    if (!ctx) return;
    ctx->muted = 0U;
    ctx->noise_gate_on = 1U;
    ctx->agc_on = 1U;
    ctx->gain_db = (gain_db > 18U) ? 18U : gain_db;
    ctx->gate_thresh = 240U;
    ctx->target_peak = 16000U;
    ctx->level_pct = 0U;
    ctx->gate_active = 0U;
    ctx->dc_prev_in = 0;
    ctx->dc_prev_out = 0;
    ctx->peak_abs = 0U;
    ctx->clips_limited = 0U;
    ctx->samples_processed = 0ULL;
}

int zmic_process_mono(struct zmic_ctx *ctx, int16_t *pcm_mono, uint32_t samples) {
    if (!ctx || (!pcm_mono && samples))
        return -1;
    if (ctx->muted) {
        for (uint32_t i = 0; i < samples; ++i)
            pcm_mono[i] = 0;
        ctx->level_pct = 0U;
        ctx->gate_active = 1U;
        ctx->peak_abs = 0U;
        ctx->samples_processed += samples;
        return 0;
    }

    int32_t g_q8 = zeq_db_to_q8((int8_t)(ctx->gain_db > 9U ? 9U : ctx->gain_db));
    if (ctx->gain_db > 9U)
        g_q8 = (g_q8 * zeq_db_to_q8((int8_t)(ctx->gain_db - 9U))) >> 8;

    uint32_t peak = 0U;
    uint32_t gated = 0U;
    for (uint32_t i = 0; i < samples; ++i) {
        int32_t x = pcm_mono[i];
        /* 1. 1-pole DC-offset blocker (~20 Hz HPF): y = x - x_prev + 0.996*y_prev */
        int32_t hp = x - ctx->dc_prev_in + ((ctx->dc_prev_out * 255) >> 8);
        ctx->dc_prev_in = x;
        ctx->dc_prev_out = hp;

        uint32_t a = (uint32_t)(hp >= 0 ? hp : -hp);
        /* 2. Noise gate kills low-level laptop fan/preamp hiss */
        if (ctx->noise_gate_on && a < ctx->gate_thresh) {
            pcm_mono[i] = 0;
            gated++;
            continue;
        }

        /* 3. Safe digital preamp gain (+ optional gentle AGC boost) */
        int32_t y = (hp * g_q8) >> 8;
        if (ctx->agc_on && a > ctx->gate_thresh && a < (uint32_t)(ctx->target_peak >> 2))
            y += y >> 2; /* +25% quiet-voice lift */

        int16_t out = zsp_soft_limit(y, &ctx->clips_limited);
        pcm_mono[i] = out;
        uint32_t oa = (uint32_t)(out >= 0 ? out : -out);
        if (oa > peak) peak = oa;
    }

    ctx->peak_abs = peak;
    ctx->level_pct = (uint8_t)((peak * 100U) / 32767U);
    if (ctx->level_pct > 100U) ctx->level_pct = 100U;
    ctx->gate_active = (samples > 0U && gated == samples) ? 1U : 0U;
    ctx->samples_processed += samples;
    return 0;
}

int zaudio_mix_streams(const struct zaudio_stream_in *streams, uint32_t num_streams,
                       int16_t *out_lr, uint32_t frames)
{
    uint32_t f, s;
    if (!streams || !out_lr || num_streams == 0U || frames == 0U) {
        return -1;
    }
    /* Fast-path for common 2-stream active stereo mix (eliminates inner loop + checks/sample). */
    if (num_streams == 2U &&
        !streams[0].muted && streams[0].pcm_lr && streams[0].vol_q8 != 0U &&
        !streams[1].muted && streams[1].pcm_lr && streams[1].vol_q8 != 0U) {
        const int16_t *p0 = streams[0].pcm_lr;
        const int16_t *p1 = streams[1].pcm_lr;
        const int32_t g0 = (int32_t)streams[0].vol_q8;
        const int32_t g1 = (int32_t)streams[1].vol_q8;
        const uint32_t n2 = frames * 2U;
        for (f = 0U; f < n2; ++f) {
            int32_t acc = (((int32_t)p0[f] * g0) >> 8) + (((int32_t)p1[f] * g1) >> 8);
            if (acc > 32767) acc = 32767;
            else if (acc < -32768) acc = -32768;
            out_lr[f] = (int16_t)acc;
        }
        return 0;
    }
    if (num_streams == 1U) {
        if (streams[0].muted || !streams[0].pcm_lr || streams[0].vol_q8 == 0U) {
            for (f = 0U; f < frames * 2U; ++f) out_lr[f] = 0;
            return 0;
        }
        const int16_t *p0 = streams[0].pcm_lr;
        const int32_t g0 = (int32_t)streams[0].vol_q8;
        const uint32_t n2 = frames * 2U;
        if (g0 == 256) {
            for (f = 0U; f < n2; ++f) out_lr[f] = p0[f];
            return 0;
        }
        for (f = 0U; f < n2; ++f) {
            int32_t acc = ((int32_t)p0[f] * g0) >> 8;
            if (acc > 32767) acc = 32767;
            else if (acc < -32768) acc = -32768;
            out_lr[f] = (int16_t)acc;
        }
        return 0;
    }
    for (f = 0U; f < frames; ++f) {
        int32_t acc_l = 0;
        int32_t acc_r = 0;
        for (s = 0U; s < num_streams; ++s) {
            if (streams[s].muted || !streams[s].pcm_lr || streams[s].vol_q8 == 0U) {
                continue;
            }
            int32_t g = (int32_t)streams[s].vol_q8;
            acc_l += ((int32_t)streams[s].pcm_lr[f * 2U] * g) >> 8;
            acc_r += ((int32_t)streams[s].pcm_lr[f * 2U + 1U] * g) >> 8;
        }
        if (acc_l > 32767) acc_l = 32767;
        if (acc_l < -32768) acc_l = -32768;
        if (acc_r > 32767) acc_r = 32767;
        if (acc_r < -32768) acc_r = -32768;
        out_lr[f * 2U] = (int16_t)acc_l;
        out_lr[f * 2U + 1U] = (int16_t)acc_r;
    }
    return 0;
}

int zaudio_resample_stereo_q16(const int16_t *in_lr, uint32_t in_frames,
                               uint32_t src_rate_hz,
                               int16_t *out_lr, uint32_t out_cap_frames,
                               uint32_t dst_rate_hz)
{
    uint64_t step_q16;
    uint64_t pos_q16 = 0ULL;
    uint32_t written = 0U;

    if (!in_lr || !out_lr || in_frames == 0U || out_cap_frames == 0U ||
        src_rate_hz == 0U || dst_rate_hz == 0U) {
        return -1;
    }
    /* Fast unity-rate bypass (zero interpolation math when rates match). */
    if (src_rate_hz == dst_rate_hz) {
        uint32_t copy_frames = (in_frames < out_cap_frames) ? in_frames : out_cap_frames;
        uint32_t n2 = copy_frames * 2U;
        for (uint32_t i = 0U; i < n2; ++i) out_lr[i] = in_lr[i];
        return (int)copy_frames;
    }
    step_q16 = ((uint64_t)src_rate_hz << 16) / (uint64_t)dst_rate_hz;
    if (step_q16 == 0ULL) {
        return -1;
    }

    const uint32_t last_idx = in_frames - 1U;
    while (written < out_cap_frames) {
        uint32_t idx = (uint32_t)(pos_q16 >> 16);
        if (idx >= last_idx) {
            if (idx == last_idx) {
                out_lr[written * 2U]      = in_lr[idx * 2U];
                out_lr[written * 2U + 1U] = in_lr[idx * 2U + 1U];
                written++;
            }
            break;
        }
        int32_t frac = (int32_t)(pos_q16 & 0xFFFFULL);
        const int16_t *p = in_lr + idx * 2U;
        int32_t l0 = p[0], r0 = p[1], l1 = p[2], r1 = p[3];
        out_lr[written * 2U]      = (int16_t)(l0 + (((l1 - l0) * frac) >> 16));
        out_lr[written * 2U + 1U] = (int16_t)(r0 + (((r1 - r0) * frac) >> 16));
        written++;
        pos_q16 += step_q16;
    }
    return (int)written;
}
