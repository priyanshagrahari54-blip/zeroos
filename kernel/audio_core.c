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
    for (uint32_t i = 0; i < frames; ++i) {
        int32_t l = pcm_lr[i * 2U];
        int32_t r = pcm_lr[i * 2U + 1U];

        /* 1. Mid/Side decomposition for true stereo soundstage expansion. */
        int32_t mid = (l + r) >> 1;
        int32_t side = (l - r) >> 1;
        side = (side * (int32_t)ctx->width_pct) / 100;

        /* 2. Voice clarity presence lift on center (Mid) channel. */
        if (ctx->voice_lift_pct)
            mid += (mid * (int32_t)ctx->voice_lift_pct) / 200;

        int32_t ol = mid + side;
        int32_t or_ = mid - side;

        /* 3. 1-pole low-pass bass shelf (~140 Hz @ 48 kHz, Q3 shift). */
        ctx->lp_l += (ol - ctx->lp_l) >> 4;
        ctx->lp_r += (or_ - ctx->lp_r) >> 4;
        if (ctx->bass_boost_pct) {
            ol += (ctx->lp_l * (int32_t)ctx->bass_boost_pct) / 100;
            or_ += (ctx->lp_r * (int32_t)ctx->bass_boost_pct) / 100;
        }

        /* 4. Air treble sparkle (1-sample diff high-pass cue). */
        int32_t air_l = ol - ctx->prev_l;
        int32_t air_r = or_ - ctx->prev_r;
        ctx->prev_l = ol;
        ctx->prev_r = or_;
        if (ctx->air_treble_pct) {
            ol += (air_l * (int32_t)ctx->air_treble_pct) / 200;
            or_ += (air_r * (int32_t)ctx->air_treble_pct) / 200;
        }

        /* 5. Haas ITD delayed crossfeed + virtual overhead room reflection. */
        uint8_t tap = (uint8_t)((ctx->delay_idx + 1U) & (ZSPATIAL_DELAY_LEN - 1U));
        uint8_t htap = (uint8_t)((ctx->delay_idx + 7U) & (ZSPATIAL_DELAY_LEN - 1U));
        int32_t dl = ctx->delay_l[tap];
        int32_t dr = ctx->delay_r[tap];
        int32_t hl = ctx->delay_l[htap];
        int32_t hr = ctx->delay_r[htap];
        ctx->delay_l[ctx->delay_idx] = (int16_t)zsp_soft_limit(ol, 0);
        ctx->delay_r[ctx->delay_idx] = (int16_t)zsp_soft_limit(or_, 0);
        ctx->delay_idx = tap;
        if (ctx->crossfeed_pct) {
            ol += (dr * (int32_t)ctx->crossfeed_pct) / 100;
            or_ += (dl * (int32_t)ctx->crossfeed_pct) / 100;
        }
        if (ctx->height_refl_pct) {
            ol += ((hl + hr) * (int32_t)ctx->height_refl_pct) / 400;
            or_ += ((hl + hr) * (int32_t)ctx->height_refl_pct) / 400;
        }

        pcm_lr[i * 2U]      = zsp_soft_limit(ol, &ctx->clips_prevented);
        pcm_lr[i * 2U + 1U] = zsp_soft_limit(or_, &ctx->clips_prevented);
    }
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
    for (uint32_t i = 0; i < frames; ++i) {
        int32_t l = (pcm_lr[i * 2U] * g_pre) >> 8;
        int32_t r = (pcm_lr[i * 2U + 1U] * g_pre) >> 8;
        ctx->lp_l += (l - ctx->lp_l) >> 4;
        ctx->lp_r += (r - ctx->lp_r) >> 4;
        int32_t hi_l = l - ctx->prev_l;
        int32_t hi_r = r - ctx->prev_r;
        ctx->prev_l = l;
        ctx->prev_r = r;
        int32_t mid_l = l - ctx->lp_l - (hi_l >> 1);
        int32_t mid_r = r - ctx->lp_r - (hi_r >> 1);
        int32_t ol = l + ((ctx->lp_l * g_bas + mid_l * g_mid + hi_l * g_trb) >> 8);
        int32_t or_ = r + ((ctx->lp_r * g_bas + mid_r * g_mid + hi_r * g_trb) >> 8);
        if (ctx->limiter_on) {
            pcm_lr[i * 2U]      = zsp_soft_limit(ol, &ctx->clips_limited);
            pcm_lr[i * 2U + 1U] = zsp_soft_limit(or_, &ctx->clips_limited);
        } else {
            if (ol > 32767) ol = 32767;
            if (ol < -32768) ol = -32768;
            if (or_ > 32767) or_ = 32767;
            if (or_ < -32768) or_ = -32768;
            pcm_lr[i * 2U] = (int16_t)ol;
            pcm_lr[i * 2U + 1U] = (int16_t)or_;
        }
    }
    return 0;
}
