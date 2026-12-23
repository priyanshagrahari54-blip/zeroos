/* zwebcodecs.h - WebCodecs-style decoder facade for ZeroOS media.
 *
 * One small API in front of the z* decoders (zavc H.264, zvpx VP8,
 * zopus Opus, zaac AAC-LC): configure -> decode chunk -> output view ->
 * flush/release. The pool enforces the platform's decoder budget:
 * ZWC_MAX_DECS decoder contexts live at a time, sized for 10-15 browser
 * tabs on a Lenovo G560 class machine (2-3 GB RAM): only visible/audible
 * tabs may hold a decoder; the 5th allocation fails with -ZWC_EPOOL and
 * the caller must release another first (decoder GC).
 *
 * Chunks:
 *  - AVC: one access unit in Annex-B (start codes) or one NAL; parameter
 *    sets may be in-band. Frame completes when zavc reports one.
 *  - VP8: one raw VP8 frame (key or inter).
 *  - OPUS: one Opus packet (CELT-only, like zopus).
 *  - AAC: one AAC-LC frame (zaac semantics).
 * Output: I420 view for video (borrowed pointers, valid until the next
 * decode/flush on the same decoder), interleaved s16 view for audio.
 */
#ifndef ZEROOS_DESKTOP_ZWEBCODECS_H
#define ZEROOS_DESKTOP_ZWEBCODECS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZWC_MAX_DECS 4 /* decoder pool budget (G560: 3-4 concurrent) */

#define ZWC_EINVAL 22
#define ZWC_ESTATE 60
#define ZWC_EPOOL  105
#define ZWC_ENODEV 19
#define ZWC_ENOENT 2

enum zwc_codec {
    ZWC_CODEC_AVC = 1,
    ZWC_CODEC_VP8 = 2,
    ZWC_CODEC_OPUS = 3,
    ZWC_CODEC_AAC = 4,
};

struct zwebcodecs_config {
    enum zwc_codec codec;
    void *ctx;         /* decoder blob (caller-owned) */
    uint32_t ctx_size; /* must be >= the codec's ctx size */
    void *aux;         /* AVC: struct zavc_frames * frame pool */
    uint32_t aux_size;
    uint32_t rate;     /* audio: output sample rate */
    uint8_t channels;  /* audio: output channels 1..2 */
};

struct zwebcodecs_output {
    int kind;             /* 0 = video, 1 = audio */
    /* video */
    uint16_t w, h;
    const uint8_t *y, *u, *v;
    int y_stride, uv_stride;
    uint8_t keyframe;
    /* audio */
    const int16_t *pcm;
    uint32_t samples;     /* per channel */
    uint8_t channels;
    uint32_t rate;
};

struct zwebcodecs_slot {
    uint8_t active;
    enum zwc_codec codec;
    void *ctx;
    void *aux;
    uint32_t rate;
    uint8_t channels;
    uint8_t frame_ready;   /* video: output waiting */
    int64_t last_pts;
};

struct zwebcodecs_pool {
    struct zwebcodecs_slot slots[ZWC_MAX_DECS];
    uint8_t n_active;
};

void zwebcodecs_pool_init(struct zwebcodecs_pool *p);

/* Allocate a decoder slot. Returns handle 0..ZWC_MAX_DECS-1, or
 * -ZWC_EPOOL when the pool is full, -ZWC_* on bad config. */
int zwebcodecs_create(struct zwebcodecs_pool *p, const struct zwebcodecs_config *cfg);

/* Decode one chunk. Returns 1 when an output is ready, 0 when consumed
 * (no output yet), -ZWC_* on error. */
int zwebcodecs_decode(struct zwebcodecs_pool *p, int handle,
                      const uint8_t *data, uint32_t len, int key, int64_t pts);

/* Borrow the pending output view. 0 / -ZWC_ENOENT (none) / -ZWC_*. */
int zwebcodecs_get_output(struct zwebcodecs_pool *p, int handle,
                          struct zwebcodecs_output *out);

/* Drop pending output and reset codec state (kept allocated). */
int zwebcodecs_flush(struct zwebcodecs_pool *p, int handle);

/* Release the slot (decoder GC). */
int zwebcodecs_release(struct zwebcodecs_pool *p, int handle);

#ifdef __cplusplus
}
#endif
#endif /* ZEROOS_DESKTOP_ZWEBCODECS_H */
