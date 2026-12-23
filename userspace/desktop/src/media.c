/* Media policy core.  See media.h. */
#include <zeroos/desktop/media.h>

static uint32_t m_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}
static int m_streq(const char *a, const char *b) {
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}
static void m_copy(char *dst, uint32_t cap, const char *src) {
    uint32_t i = 0;
    if (!dst || !cap)
        return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    while (src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

void zd_media_init(struct zd_media *m) {
    uint32_t i;
    if (!m)
        return;
    for (i = 0; i < ZD_MEDIA_SOURCES; ++i) {
        m->sources[i].origin[0] = 0;
        m->sources[i].rights = 0;
        m->sources[i].in_use = 0;
        m->sources[i].plays = 0;
        m->sources[i].refusals = 0;
    }
    for (i = 0; i < ZD_MEDIA_ITEMS; ++i) {
        m->items[i].origin[0] = 0;
        m->items[i].title[0] = 0;
        m->items[i].source_idx = 0;
        m->items[i].drm = 0;
        m->items[i].in_use = 0;
    }
    m->source_count = 0;
    m->item_count = 0;
    m->stats.plays = m->stats.refusals_drm = 0;
    m->stats.refusals_rights = m->stats.refusals_origin = 0;
    m->stats.rejected = m->stats.registered = 0;
    m->stats.items_added = 0;
}

static struct zd_media_source *m_find_source(struct zd_media *m,
                                             const char *origin) {
    uint32_t i;
    if (!m || !origin)
        return 0;
    for (i = 0; i < ZD_MEDIA_SOURCES; ++i)
        if (m->sources[i].in_use &&
            m_streq(m->sources[i].origin, origin))
            return &m->sources[i];
    return 0;
}

int zd_media_register_source(struct zd_media *m, const char *origin,
                             uint32_t rights) {
    struct zd_media_source *s;
    uint32_t i;
    if (!m || !origin || !origin[0] || m_len(origin) >= ZD_MEDIA_ORIGIN ||
        (rights & ~ZD_MEDIA_RIGHT_ALL)) {
        if (m)
            m->stats.rejected++;
        return -22;
    }
    s = m_find_source(m, origin);
    if (s) {
        s->rights = rights; /* replace */
        return 0;
    }
    if (m->source_count >= ZD_MEDIA_SOURCES)
        return -28;
    for (i = 0; i < ZD_MEDIA_SOURCES; ++i) {
        if (!m->sources[i].in_use) {
            m_copy(m->sources[i].origin, ZD_MEDIA_ORIGIN, origin);
            m->sources[i].rights = rights;
            m->sources[i].in_use = 1;
            m->sources[i].plays = 0;
            m->sources[i].refusals = 0;
            m->source_count++;
            m->stats.registered++;
            return 0;
        }
    }
    return -28;
}

int zd_media_unregister_source(struct zd_media *m, const char *origin) {
    struct zd_media_source *s;
    if (!m)
        return -22;
    s = m_find_source(m, origin);
    if (!s)
        return -2;
    s->in_use = 0;
    s->origin[0] = 0;
    s->rights = 0;
    m->source_count--;
    return 0;
}

int zd_media_add_item(struct zd_media *m, const char *origin,
                      const char *title, uint32_t drm) {
    uint32_t i;
    if (!m || !origin || !origin[0] || m_len(origin) >= ZD_MEDIA_ORIGIN ||
        !title || !title[0] || m_len(title) >= ZD_MEDIA_TITLE) {
        if (m)
            m->stats.rejected++;
        return -22;
    }
    if (m->item_count >= ZD_MEDIA_ITEMS)
        return -28;
    for (i = 0; i < ZD_MEDIA_ITEMS; ++i) {
        struct zd_media_item *it = &m->items[i];
        if (it->in_use)
            continue;
        m_copy(it->origin, ZD_MEDIA_ORIGIN, origin);
        m_copy(it->title, ZD_MEDIA_TITLE, title);
        it->drm = drm ? 1u : 0u;
        it->source_idx = 0;
        it->in_use = 1;
        m->item_count++;
        m->stats.items_added++;
        return 0; /* id = slot + 1 */
    }
    return -28;
}

static struct zd_media_item *m_item(struct zd_media *m, uint32_t item_id) {
    if (!m || item_id == 0 || item_id > ZD_MEDIA_ITEMS)
        return 0;
    if (!m->items[item_id - 1].in_use)
        return 0;
    return &m->items[item_id - 1];
}

/* shared gate: origin registered? right granted? then (for play)
 * DRM check.  Returns 0 granted or -1 with stats recorded. */
static int m_gate(struct zd_media *m, struct zd_media_item *it,
                  uint32_t right, int is_play) {
    struct zd_media_source *s = m_find_source(m, it->origin);
    if (!s) {
        m->stats.refusals_origin++;
        s = 0;
        return -1;
    }
    if (!(s->rights & right)) {
        m->stats.refusals_rights++;
        s->refusals++;
        return -1;
    }
    if (is_play && it->drm) {
        /* never bypassed: refusal is the only path */
        m->stats.refusals_drm++;
        s->refusals++;
        return -1;
    }
    return 0;
}

int zd_media_play(struct zd_media *m, uint32_t item_id) {
    struct zd_media_item *it = m_item(m, item_id);
    if (!m)
        return -22;
    if (!it)
        return -2;
    if (m_gate(m, it, ZD_MEDIA_RIGHT_PLAY, 1) < 0)
        return -1;
    m->stats.plays++;
    {
        struct zd_media_source *s = m_find_source(m, it->origin);
        if (s)
            s->plays++;
    }
    return 0;
}

int zd_media_request(struct zd_media *m, uint32_t item_id,
                     uint32_t right) {
    struct zd_media_item *it = m_item(m, item_id);
    if (!m)
        return -22;
    if (!it)
        return -2;
    if (right == 0 || (right & (right - 1)) ||
        (right & ~ZD_MEDIA_RIGHT_ALL)) {
        m->stats.rejected++;
        return -22; /* exactly one known right bit */
    }
    if (m_gate(m, it, right, 0) < 0)
        return -1;
    return 0;
}

struct zvideo_select_input zd_media_g560_default_input(uint32_t net_kbps,
                                                       uint32_t decode_ema_us,
                                                       uint8_t drop_rate_pct) {
    struct zvideo_select_input in;
    in.hw_cap = ZVIDEO_CAP_G560_IRONLAKE;
    in.panel_w = 1366U;
    in.panel_h = 768U;
    in.panel_hz = 59U;
    in.allow_60fps = 1U;
    in.user_force_4k = 0U;
    in.allow_1080p60_hw_attempt = 0U;
    in.drop_rate_pct = drop_rate_pct;
    in.net_kbps = net_kbps;
    in.decode_ema_us = decode_ema_us;
    return in;
}

struct zvideo_select_input zd_media_g560_1080p60_attempt_input(uint32_t net_kbps,
                                                               uint32_t decode_ema_us,
                                                               uint8_t drop_rate_pct) {
    struct zvideo_select_input in = zd_media_g560_default_input(net_kbps,
                                                                decode_ema_us,
                                                                drop_rate_pct);
    in.allow_1080p60_hw_attempt = 1U;
    return in;
}

int zd_media_plan_playback(struct zd_media *m, uint32_t item_id,
                           const struct zvideo_select_input *hw_in,
                           uint16_t src_w, uint16_t src_h,
                           struct zd_media_playback_plan *out) {
    struct zd_media_item *it;
    const struct zvideo_profile *prof;
    uint16_t plan_w, plan_h;

    if (!m || !hw_in || !out)
        return -22;
    it = m_item(m, item_id);
    if (!it)
        return -2;
    /* Never bypass origin/rights/DRM checks before issuing a playback plan. */
    if (m_gate(m, it, ZD_MEDIA_RIGHT_PLAY, 1) < 0)
        return -1;

    out->selected_tier = zvideo_select_yt_profile(hw_in);
    prof = zvideo_profile_get(out->selected_tier);
    out->width = prof->width;
    out->height = prof->height;
    out->target_fps = prof->fps;
    out->prefers_h264 = prof->prefers_h264;
    out->reserved = 0U;
    out->label = prof->label;
    plan_w = src_w ? src_w : prof->width;
    plan_h = src_h ? src_h : prof->height;
    if (zvideo_plan_scale(plan_w, plan_h, hw_in->panel_w, hw_in->panel_h,
                          &out->scale) != 0)
        return -22;
    return 0;
}

int zd_media_plan_hd_stream(struct zd_media *m, uint32_t item_id,
                            uint16_t src_w, uint16_t src_h,
                            uint8_t src_fps, uint8_t codec,
                            uint8_t hw_class,
                            struct zdec_hd_stream_plan *out) {
    struct zd_media_item *it;
    struct zdec_hd_stream_req req;

    if (!m || !out)
        return -22;
    it = m_item(m, item_id);
    if (!it)
        return -2;
    /* Hard DRM/rights gate FIRST — never bypass protected playback. */
    if (m_gate(m, it, ZD_MEDIA_RIGHT_PLAY, 1) < 0) {
        out->mode = ZDEC_HD_MODE_REFUSED_DRM;
        out->target_fps = 0U;
        return -1;
    }

    req.src_w = src_w;
    req.src_h = src_h;
    req.src_fps = src_fps;
    req.codec = codec;
    req.has_drm = 0U; /* already verified lawful non-DRM by m_gate */
    req.hw_class = hw_class;
    req.panel_w = (hw_class == ZDEC_HD_HW_MODERN_4K60) ? 3840U : 1366U;
    req.panel_h = (hw_class == ZDEC_HD_HW_MODERN_4K60) ? 2160U : 768U;
    req.avail_ram_mb = (hw_class == ZDEC_HD_HW_MODERN_4K60) ? 8192U : 1915U;
    req.reserved = 0U;
    return zdec_hd_plan_stream(&req, out);
}
