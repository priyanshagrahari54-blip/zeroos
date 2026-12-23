/* Media core (Stage 5 part H): lawful sources only, no DRM bypass.
 *
 * Policy engine, not a decoder: every play goes through origin
 * registration + rights + an explicit DRM gate.  Default is DENY for
 * unregistered origins and for DRM-protected content — the contract
 * provides no code path that strips or bypasses a protection
 * scheme; such items are refused with a counted, visible reason.
 */
#ifndef ZEROOS_DESKTOP_MEDIA_H
#define ZEROOS_DESKTOP_MEDIA_H

#include <stdint.h>
#include "zvideo_fps_core.h"
#include "zdecode_hd_core.h"

#define ZD_MEDIA_SOURCES 8
#define ZD_MEDIA_ITEMS 16
#define ZD_MEDIA_ORIGIN 64
#define ZD_MEDIA_TITLE 48

/* rights bits */
#define ZD_MEDIA_RIGHT_PLAY  (1u << 0)
#define ZD_MEDIA_RIGHT_CACHE (1u << 1)
#define ZD_MEDIA_RIGHT_EXPORT (1u << 2)
#define ZD_MEDIA_RIGHT_SYNC  (1u << 3)
#define ZD_MEDIA_RIGHT_ALL   0xFu

struct zd_media_source {
    char origin[ZD_MEDIA_ORIGIN];   /* "https://host" or "file:/path" */
    uint32_t rights;                /* ZD_MEDIA_RIGHT_* mask */
    uint32_t in_use;
    uint32_t plays;
    uint32_t refusals;
};

struct zd_media_item {
    char origin[ZD_MEDIA_ORIGIN];
    char title[ZD_MEDIA_TITLE];
    uint32_t source_idx;            /* resolved origin slot */
    uint8_t drm;                    /* 1 = protected content */
    uint8_t in_use;
};

struct zd_media {
    struct zd_media_source sources[ZD_MEDIA_SOURCES];
    struct zd_media_item items[ZD_MEDIA_ITEMS];
    uint32_t source_count;
    uint32_t item_count;
    struct {
        uint32_t plays, refusals_drm, refusals_rights,
                 refusals_origin, rejected, registered, items_added;
    } stats;
};

void zd_media_init(struct zd_media *m);
/* Register/replace an origin's rights.  empty/overlong origin -> -22
 * +rejected; full -> -28; rights outside mask -> -22. */
int zd_media_register_source(struct zd_media *m, const char *origin,
                             uint32_t rights);
int zd_media_unregister_source(struct zd_media *m, const char *origin);
/* Add an item under an origin (any rights — listing != playing). */
int zd_media_add_item(struct zd_media *m, const char *origin,
                      const char *title, uint32_t drm);
/* Attempt to play: unregistered origin -> -1 (refusals_origin),
 * missing PLAY right -> -1 (refusals_rights), drm -> -1
 * (refusals_drm — never bypassed).  Success -> 0, plays++. */
int zd_media_play(struct zd_media *m, uint32_t item_id);
/* Cache/export/sync gates with the same origin+rights discipline. */
int zd_media_request(struct zd_media *m, uint32_t item_id,
                     uint32_t right);   /* one ZD_MEDIA_RIGHT_* bit */

/* Hardware-aware playback policy plan (always runs origin+rights+DRM gate). */
struct zd_media_playback_plan {
    enum zvideo_tier selected_tier;
    uint16_t width;
    uint16_t height;
    uint8_t target_fps;
    uint8_t prefers_h264;
    uint16_t reserved;
    struct zvideo_scale_plan scale;
    const char *label;
};

/* Default verified Lenovo G560 (20042) adaptive input: 1366x768@59Hz, P6100. */
struct zvideo_select_input zd_media_g560_default_input(uint32_t net_kbps,
                                                       uint32_t decode_ema_us,
                                                       uint8_t drop_rate_pct);

/* Opt-in best-effort G560 H.264 1080p60 attempt (NOT guaranteed on P6100;
 * automatically falls back on drops >= 8% or decode > 16.6 ms). DRM refused. */
struct zvideo_select_input zd_media_g560_1080p60_attempt_input(uint32_t net_kbps,
                                                               uint32_t decode_ema_us,
                                                               uint8_t drop_rate_pct);

/* Plan adaptive stream tier + crisp scaling ONLY after passing DRM/rights gate.
 * Returns 0 on success, -22 invalid args, -2 missing item, -1 refused by policy. */
int zd_media_plan_playback(struct zd_media *m, uint32_t item_id,
                           const struct zvideo_select_input *hw_in,
                           uint16_t src_w, uint16_t src_h,
                           struct zd_media_playback_plan *out);

/* Plan ZeroDecode-HD 1080p60 / 4K execution mode ONLY after passing the
 * origin + rights + DRM gate. Protected items (e.g. Netflix DRM) ALWAYS
 * return -1 with refusals_drm++ — never bypassed. */
int zd_media_plan_hd_stream(struct zd_media *m, uint32_t item_id,
                            uint16_t src_w, uint16_t src_h,
                            uint8_t src_fps, uint8_t codec,
                            uint8_t hw_class,
                            struct zdec_hd_stream_plan *out);

#endif /* ZEROOS_DESKTOP_MEDIA_H */
