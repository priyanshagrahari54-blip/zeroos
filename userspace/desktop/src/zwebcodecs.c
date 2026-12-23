/* zwebcodecs.c - WebCodecs-style decoder facade over zavc/zvpx/zopus/zaac. */
#include "zeroos/desktop/zwebcodecs.h"
#include "zeroos/desktop/zavc.h"
#include "zeroos/desktop/zvpx.h"
#include "zeroos/desktop/zopus.h"
#include "zeroos/desktop/zaac.h"
#include <string.h>

void zwebcodecs_pool_init(struct zwebcodecs_pool *p)
{
    if (!p) return;
    memset(p, 0, sizeof(*p));
}

int zwebcodecs_create(struct zwebcodecs_pool *p, const struct zwebcodecs_config *cfg)
{
    int i, rc;

    if (!p || !cfg || !cfg->ctx) return -ZWC_EINVAL;
    if (p->n_active >= ZWC_MAX_DECS) return -ZWC_EPOOL;

    switch (cfg->codec) {
    case ZWC_CODEC_AVC:
        if (cfg->ctx_size < sizeof(struct zavc_ctx) ||
            !cfg->aux || cfg->aux_size < sizeof(struct zavc_frames))
            return -ZWC_EINVAL;
        break;
    case ZWC_CODEC_VP8:
        if (cfg->ctx_size < sizeof(struct zvpx_ctx)) return -ZWC_EINVAL;
        break;
    case ZWC_CODEC_OPUS:
        if (cfg->ctx_size < sizeof(struct zopus_ctx)) return -ZWC_EINVAL;
        if (cfg->channels < 1 || cfg->channels > 2) return -ZWC_EINVAL;
        if (cfg->rate != 8000 && cfg->rate != 12000 && cfg->rate != 16000 &&
            cfg->rate != 24000 && cfg->rate != 48000) return -ZWC_EINVAL;
        break;
    case ZWC_CODEC_AAC:
        if (cfg->ctx_size < sizeof(struct zaac_ctx)) return -ZWC_EINVAL;
        if (cfg->channels < 1 || cfg->channels > 2) return -ZWC_EINVAL;
        if (!cfg->rate) return -ZWC_EINVAL;
        break;
    default:
        return -ZWC_ENODEV;
    }

    for (i = 0; i < ZWC_MAX_DECS; i++) {
        struct zwebcodecs_slot *s = &p->slots[i];
        if (s->active) continue;
        s->codec = cfg->codec;
        s->ctx = cfg->ctx;
        s->aux = cfg->aux;
        s->rate = cfg->rate;
        s->channels = cfg->channels;
        s->frame_ready = 0;
        s->last_pts = 0;
        switch (cfg->codec) {
        case ZWC_CODEC_AVC:
            rc = zavc_init((struct zavc_ctx *)cfg->ctx,
                           (struct zavc_frames *)cfg->aux);
            break;
        case ZWC_CODEC_VP8:
            rc = zvpx_init((struct zvpx_ctx *)cfg->ctx);
            break;
        case ZWC_CODEC_OPUS:
            rc = zopus_init((struct zopus_ctx *)cfg->ctx, cfg->rate,
                            cfg->channels);
            break;
        default:
            rc = zaac_init((struct zaac_ctx *)cfg->ctx, cfg->rate,
                           cfg->channels);
            break;
        }
        if (rc != 0) return rc;
        s->active = 1;
        p->n_active++;
        return i;
    }
    return -ZWC_EPOOL;
}

static struct zwebcodecs_slot *slot_of(struct zwebcodecs_pool *p, int h)
{
    if (!p || h < 0 || h >= ZWC_MAX_DECS || !p->slots[h].active) return 0;
    return &p->slots[h];
}

/* Find the next Annex-B start code at or after p. Returns offset or len. */
static uint32_t find_start(const uint8_t *p, uint32_t len, uint32_t *sc)
{
    uint32_t i;
    for (i = 0; i + 3 <= len; i++) {
        if (p[i] == 0 && p[i + 1] == 0) {
            if (p[i + 2] == 1) { *sc = 3; return i; }
            if (i + 4 <= len && p[i + 2] == 0 && p[i + 3] == 1) { *sc = 4; return i; }
        }
    }
    *sc = 0;
    return len;
}

static int decode_avc(struct zwebcodecs_slot *s, const uint8_t *data,
                      uint32_t len)
{
    struct zavc_ctx *c = (struct zavc_ctx *)s->ctx;
    struct zavc_frame fr;
    uint32_t off = 0, sc, ret = 0;
    int any = 0;

    /* No start code: the chunk is a single NAL. */
    {
        uint32_t probe_sc;
        uint32_t pos = find_start(data, len, &probe_sc);
        if (pos == len && len >= 3) {
            int rc = zavc_decode_nal(c, data, len);
            if (rc < 0) return rc;
            any = rc;
        } else {
            while (off < len) {
                uint32_t at = find_start(data + off, len - off, &sc);
                uint32_t next, nlen;
                if (at == len - off) break;
                next = off + at + sc;
                {
                    uint32_t sc2;
                    uint32_t at2 = find_start(data + next, len - next, &sc2);
                    nlen = (at2 == len - next) ? (len - next) : at2;
                }
                if (nlen) {
                    int rc = zavc_decode_nal(c, data + next, nlen);
                    if (rc < 0) return rc;
                    if (rc) any = 1;
                }
                off = next + nlen;
            }
        }
    }
    if (any && zavc_frame(c, &fr) == 0) {
        s->frame_ready = 1;
        ret = 1;
    }
    return (int)ret;
}

int zwebcodecs_decode(struct zwebcodecs_pool *p, int handle,
                      const uint8_t *data, uint32_t len, int key, int64_t pts)
{
    struct zwebcodecs_slot *s = slot_of(p, handle);
    int rc;

    if (!s || (!data && len)) return -ZWC_EINVAL;
    s->last_pts = pts;

    switch (s->codec) {
    case ZWC_CODEC_AVC:
        rc = decode_avc(s, data, len);
        break;
    case ZWC_CODEC_VP8: {
        struct zvpx_ctx *z = (struct zvpx_ctx *)s->ctx;
        struct zvpx_frame fr;
        rc = zvpx_decode(z, data, len);
        if (rc == 0 && zvpx_get_frame(z, &fr) == 0) {
            s->frame_ready = 1;
            rc = 1;
        }
        break;
    }
    case ZWC_CODEC_OPUS: {
        struct zopus_ctx *z = (struct zopus_ctx *)s->ctx;
        rc = zopus_decode(z, data, len);
        if (rc > 0) rc = 1;
        break;
    }
    default: {
        struct zaac_ctx *z = (struct zaac_ctx *)s->ctx;
        rc = zaac_decode(z, data, len);
        break;
    }
    }
    (void)key;
    return rc;
}

int zwebcodecs_get_output(struct zwebcodecs_pool *p, int handle,
                          struct zwebcodecs_output *out)
{
    struct zwebcodecs_slot *s = slot_of(p, handle);

    if (!s || !out) return -ZWC_EINVAL;
    memset(out, 0, sizeof(*out));

    switch (s->codec) {
    case ZWC_CODEC_AVC: {
        struct zavc_frame fr;
        if (!s->frame_ready) return -ZWC_ENOENT;
        if (zavc_frame((struct zavc_ctx *)s->ctx, &fr) != 0) return -ZWC_ENOENT;
        out->kind = 0;
        out->w = fr.w; out->h = fr.h;
        out->y = fr.y; out->u = fr.u; out->v = fr.v;
        out->y_stride = ZAVC_MAX_W; out->uv_stride = ZAVC_MAX_W / 2;
        out->keyframe = fr.keyframe;
        s->frame_ready = 0;
        return 0;
    }
    case ZWC_CODEC_VP8: {
        struct zvpx_frame fr;
        if (!s->frame_ready) return -ZWC_ENOENT;
        if (zvpx_get_frame((struct zvpx_ctx *)s->ctx, &fr) != 0)
            return -ZWC_ENOENT;
        out->kind = 0;
        out->w = fr.w; out->h = fr.h;
        out->y = fr.y; out->u = fr.u; out->v = fr.v;
        out->y_stride = fr.y_stride; out->uv_stride = fr.uv_stride;
        out->keyframe = fr.keyframe;
        s->frame_ready = 0;
        return 0;
    }
    case ZWC_CODEC_OPUS: {
        struct zopus_ctx *z = (struct zopus_ctx *)s->ctx;
        if (!z->pcm_samples) return -ZWC_ENOENT;
        out->kind = 1;
        out->pcm = z->pcm;
        out->samples = z->pcm_samples;
        out->channels = z->channels;
        out->rate = z->sample_rate;
        z->pcm_samples = 0;
        return 0;
    }
    default: {
        struct zaac_ctx *z = (struct zaac_ctx *)s->ctx;
        if (!z->pcm_samples) return -ZWC_ENOENT;
        out->kind = 1;
        out->pcm = z->pcm;
        out->samples = z->pcm_samples;
        out->channels = z->channels;
        out->rate = z->sample_rate;
        z->pcm_samples = 0;
        return 0;
    }
    }
}

int zwebcodecs_flush(struct zwebcodecs_pool *p, int handle)
{
    struct zwebcodecs_slot *s = slot_of(p, handle);
    int rc = 0;

    if (!s) return -ZWC_EINVAL;
    s->frame_ready = 0;
    switch (s->codec) {
    case ZWC_CODEC_AVC:
        rc = zavc_init((struct zavc_ctx *)s->ctx,
                       (struct zavc_frames *)s->aux);
        break;
    case ZWC_CODEC_VP8:
        rc = zvpx_init((struct zvpx_ctx *)s->ctx);
        break;
    case ZWC_CODEC_OPUS:
        ((struct zopus_ctx *)s->ctx)->pcm_samples = 0;
        rc = zopus_init((struct zopus_ctx *)s->ctx, s->rate, s->channels);
        break;
    default:
        ((struct zaac_ctx *)s->ctx)->pcm_samples = 0;
        rc = zaac_init((struct zaac_ctx *)s->ctx, s->rate, s->channels);
        break;
    }
    return rc;
}

int zwebcodecs_release(struct zwebcodecs_pool *p, int handle)
{
    struct zwebcodecs_slot *s = slot_of(p, handle);

    if (!s) return -ZWC_EINVAL;
    s->active = 0;
    s->ctx = 0;
    s->aux = 0;
    if (p->n_active) p->n_active--;
    return 0;
}
