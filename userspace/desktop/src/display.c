#include <zeroos/desktop/display.h>
#include <zeroos/desktop/metrics.h>

#define ZD_DISPLAY_DEFAULT_FAILURE_LIMIT 3U

/* ---------------- helpers ---------------- */

static int geometry_valid(const struct zeroos_display_info *info) {
    uint64_t min_pitch;
    if (!info->width || !info->height)
        return 0;
    if (info->bpp != 8 && info->bpp != 16 && info->bpp != 24 && info->bpp != 30 &&
        info->bpp != 32)
        return 0;
    min_pitch = ((uint64_t)info->width * info->bpp) / 8U;
    if ((uint64_t)info->pitch < min_pitch)
        return 0;
    if ((uint64_t)info->pitch * info->height > info->byte_size)
        return 0;
    return 1;
}

/* Translate the G560 refresh cap into the pacing interval. With a known tick
 * rate the 60Hz ceiling becomes a concrete min-present interval; without one
 * (tick_rate_hz == 0) any caller-set pacing is left untouched. */
static void g560_apply_pacing(struct zd_display_service *s) {
    if (s->tick_rate_hz && s->target_hz)
        s->min_present_interval_ticks = s->tick_rate_hz / s->target_hz;
}

static uint32_t cmd_hash(uint32_t type, uint32_t ctx, int32_t x, int32_t y,
                        uint32_t w, uint32_t h, uint32_t color) {
    uint32_t hv = 2166136261u;
    hv ^= (type * 131u + ctx * 17u + 7u);
    hv *= 16777619u;
    hv ^= (uint32_t)(x & 0xffff) ^ ((uint32_t)(y & 0xffff) << 8);
    hv *= 16777619u;
    hv ^= (w * 31u + h * 7u + color * 3u);
    hv *= 16777619u;
    return hv;
}

static uint8_t ring_coalesced(struct zd_display_service *s, uint32_t key) {
    uint32_t n = s->ring_count;
    uint32_t i;
    for (i = 0; i < n; ++i)
        if (s->cmd_keys[i] == key)
            return 1;
    /* push */
    s->cmd_keys[s->ring_head] = key;
    s->ring_head = (s->ring_head + 1) % ZD_DISPLAY_RING_CAP;
    if (s->ring_count < ZD_DISPLAY_RING_CAP)
        s->ring_count++;
    return 0;
}

/* Forward declaration: real connector detection (defined in the broad-driver
 * section below). Used by both scan_connectors and hotplug_scan. */
static uint32_t detect_connectors(struct zd_display_service *service);

/* Record the inter-present interval (in ticks) into the rolling window and
 * refresh the p50/p95 percentiles. Percentiles are kept in ticks; when a tick
 * rate is known they are also converted to microseconds so the numbers are
 * human-readable. The sampler runs regardless of ops.now — the interval comes
 * from the now_tick argument already supplied by the caller. */
static void latency_record(struct zd_display_service *s, uint64_t interval_ticks) {
    uint32_t buf[ZD_DISPLAY_LAT_SAMPLES];
    uint32_t i, j, tmp;
    s->latency_samples[s->latency_idx] = (uint32_t)(interval_ticks & 0xffffffffu);
    s->latency_idx = (s->latency_idx + 1) % ZD_DISPLAY_LAT_SAMPLES;
    s->latency_sum += interval_ticks;
    s->latency_count++;
    if (s->latency_count < ZD_DISPLAY_LAT_SAMPLES)
        return;  /* window not full yet; percentiles stabilise after warm-up */
    for (i = 0; i < ZD_DISPLAY_LAT_SAMPLES; ++i)
        buf[i] = s->latency_samples[i];
    for (i = 0; i < ZD_DISPLAY_LAT_SAMPLES; ++i)
        for (j = i + 1; j < ZD_DISPLAY_LAT_SAMPLES; ++j)
            if (buf[j] < buf[i]) { tmp = buf[i]; buf[i] = buf[j]; buf[j] = tmp; }
    s->latency_p50 = buf[ZD_DISPLAY_LAT_SAMPLES / 2];
    s->latency_p95 = buf[(ZD_DISPLAY_LAT_SAMPLES * 95) / 100];
    if (s->tick_rate_hz) {
        uint64_t us_per_tick = 1000000ULL / s->tick_rate_hz;
        s->latency_p50_us = s->latency_p50 * us_per_tick;
        s->latency_p95_us = s->latency_p95 * us_per_tick;
    }
}

/* ---------------- lifecycle ---------------- */

int zd_display_service_init(struct zd_display_service *service,
                           const struct zd_display_ops *ops,
                           uint32_t failure_limit) {
    uint32_t i;
    if (!service || !ops || !ops->query_info || !ops->present || !ops->ticks)
        return -ZD_EINVAL;
    service->ops = *ops;
    for (i = 0; i < sizeof(service->info); ++i)
        ((uint8_t *)&service->info)[i] = 0;
    service->state = ZD_DISPLAY_ATTACHING;
    service->width = 0;
    service->height = 0;
    for (i = 0; i < 2; ++i) {
        service->conn[i].type = (uint8_t)i;
        service->conn[i].connected = 0;
        service->conn[i].supports_deep_color = (i == 0) ? 1u : 0u;
        service->conn[i].deep_color = 0;
        service->conn[i].bpp = 32;
    }
    service->present_conn = ZD_DISPLAY_CONN_BUILTIN;
    service->mode_w = 0; service->mode_h = 0; service->mode_bpp = 0;
    service->metrics = 0;
    service->min_present_interval_ticks = 0;
    service->last_present_tick = 0;
    service->has_presented = 0;
    service->consecutive_failures = 0;
    service->failure_limit =
        failure_limit ? failure_limit : ZD_DISPLAY_DEFAULT_FAILURE_LIMIT;
    service->pending_damage.x = 0; service->pending_damage.y = 0;
    service->pending_damage.w = 0; service->pending_damage.h = 0;
    service->pending_valid = 0;

    /* command ring + resource pools */
    service->ring_count = 0; service->ring_head = 0;
    for (i = 0; i < ZD_DISPLAY_MAX_BO; ++i) {
        service->bo[i].id = i + 1;
        service->bo[i].bytes = 0;
        service->bo[i].in_use = 0;
        service->bo[i].next_free = i + 1;
    }
    service->bo[ZD_DISPLAY_MAX_BO - 1].next_free = ZD_DISPLAY_MAX_BO; /* sentinel */
    service->bo_free_head = 0;
    service->bo_count = 0;
    for (i = 0; i < ZD_DISPLAY_MAX_CTX; ++i) {
        service->ctx[i].id = i + 1;
        service->ctx[i].active = 0;
    }
    service->ctx_count = 0;

    /* latency sampler */
    for (i = 0; i < ZD_DISPLAY_LAT_SAMPLES; ++i)
        service->latency_samples[i] = 0;
    service->latency_idx = 0;
    service->latency_sum = 0;
    service->latency_count = 0;
    service->latency_p50 = 0;
    service->latency_p95 = 0;
    service->latency_p50_us = 0;
    service->latency_p95_us = 0;
    service->urgent_latency_saved = 0;
    service->last_vsync_slot = UINT64_MAX;  /* first present starts a fresh vsync */
    service->ra_pending = 0;

    /* broad driver state: connectors (EDID-derived), plane stack, colour, vsync */
    {
        uint32_t ci, mi, pi;
        for (ci = 0; ci < ZD_DISPLAY_MAX_CONNECTORS; ++ci) {
            service->connectors[ci].type = (uint8_t)ci;
            service->connectors[ci].connected = 0;
            service->connectors[ci].edid.valid = 0;
            service->connectors[ci].mode_count = 0;
            service->connectors[ci].max_w = 0;
            service->connectors[ci].max_h = 0;
            service->connectors[ci].dpms = ZD_DPMS_ON;
            for (mi = 0; mi < ZD_DISPLAY_MAX_MODES; ++mi) {
                service->connectors[ci].modes[mi].width = 0;
                service->connectors[ci].modes[mi].height = 0;
                service->connectors[ci].modes[mi].hz = 0;
                service->connectors[ci].modes[mi].bpp = 0;
                service->connectors[ci].modes[mi].preferred = 0;
            }
        }
        service->connector_count = 0;
        /* The built-in 1366x768 G560 panel is always present; seed it so that
         * connector detection is idempotent (hotplug_scan reports no spurious
         * change on the first scan). HDMI is external and starts disconnected. */
        service->connectors[ZD_DISPLAY_CONN_BUILTIN].type = ZD_DISPLAY_CONN_BUILTIN;
        service->connectors[ZD_DISPLAY_CONN_BUILTIN].connected = 1;
        service->connectors[ZD_DISPLAY_CONN_BUILTIN].dpms = ZD_DPMS_ON;
        service->connectors[ZD_DISPLAY_CONN_BUILTIN].max_w = ZD_DISPLAY_G560_W;
        service->connectors[ZD_DISPLAY_CONN_BUILTIN].max_h = ZD_DISPLAY_G560_H;
        service->connectors[ZD_DISPLAY_CONN_HDMI].type = ZD_DISPLAY_CONN_HDMI;
        service->connectors[ZD_DISPLAY_CONN_HDMI].connected = 0;
        service->connectors[ZD_DISPLAY_CONN_HDMI].dpms = ZD_DPMS_ON;
        service->connectors[ZD_DISPLAY_CONN_HDMI].max_w = ZD_DISPLAY_G560_MAX_W;
        service->connectors[ZD_DISPLAY_CONN_HDMI].max_h = ZD_DISPLAY_G560_MAX_H;
        for (pi = 0; pi < ZD_DISPLAY_MAX_PLANES; ++pi) {
            service->planes[pi].type = (uint8_t)pi;
            service->planes[pi].enabled = 0;
            service->planes[pi].pixels = 0;
        }
        service->plane_count = 0;
        for (ci = 0; ci < ZD_DISPLAY_GAMMA_ENTRIES; ++ci)
            service->gamma_lut[ci] = 0;
        service->gamma_set = 0;
        service->gamma_hardware = 0;
        service->flip_count = 0;
    }

    service->cursor_x = 0; service->cursor_y = 0;
    service->cursor_on = 0; service->cursor_dirty = 0;

    /* G560-LOCKED defaults: native 1366x768@60, software backend, full power. */
    service->target_w = ZD_DISPLAY_G560_W;
    service->target_h = ZD_DISPLAY_G560_H;
    service->target_hz = ZD_DISPLAY_PRESENT_HZ;
    service->max_w = ZD_DISPLAY_G560_MAX_W;
    service->max_hz = ZD_DISPLAY_MAX_HZ;
    service->backend = (uint8_t)ZD_DISPLAY_BACKEND_SOFTWARE;
    service->power_mode = 1;
    service->eco = 0;
    service->clock_hz = 0;
    service->clock_tier = 0;
    service->render_ahead_max = 1;
    service->render_ahead_depth = 0;
    service->deep_color = 0;
    service->hdr_capable = 0;
    service->hw_decode = 0;
    service->opt_flags = 0;
    service->mailbox = 0;
    service->low_latency = 0;
    service->tick_rate_hz = 0;
    service->pressure = 0;
    service->priority = ZD_DISPLAY_PRIO_INTERACTIVE;

    for (i = 0; i < sizeof(service->stats); ++i)
        ((uint8_t *)&service->stats)[i] = 0;
    return 0;
}

int zd_display_service_probe(struct zd_display_service *service) {
    struct zeroos_display_info info;
    int result;
    uint32_t i;
    if (!service)
        return -ZD_EINVAL;
    for (i = 0; i < sizeof(info); ++i)
        ((uint8_t *)&info)[i] = 0;
    result = service->ops.query_info(service->ops.context, &info);
    if (result != 0) {
        service->state = ZD_DISPLAY_DEGRADED;
        service->width = 0; service->height = 0;
        service->pending_valid = 0;
        return result;
    }
    if (!geometry_valid(&info)) {
        service->state = ZD_DISPLAY_DEGRADED;
        service->width = 0; service->height = 0;
        service->pending_valid = 0;
        return -ZD_EINVAL;
    }
    service->info = info;
    service->width = info.width;
    service->height = info.height;
    if (service->mode_w == 0) { service->mode_w = info.width; }
    if (service->mode_h == 0) { service->mode_h = info.height; }
    if (service->mode_bpp == 0) { service->mode_bpp = info.bpp; }
    service->pending_valid = 0;
    service->consecutive_failures = 0;
    /* Connectors: built-in always present; HDMI present only when reported. The
     * G560's HDMI is used rarely, so we model it as disconnected by default. */
    service->conn[ZD_DISPLAY_CONN_BUILTIN].connected = 1;
    service->conn[ZD_DISPLAY_CONN_HDMI].connected = 0;
    if (!(info.flags & ZEROOS_DISPLAY_FLAG_PRESENT)) {
        service->state = ZD_DISPLAY_DEGRADED;
        return -ZD_ENOENT;
    }
    service->state = ZD_DISPLAY_LIVE;
    return 0;
}

int zd_display_service_hotplug_scan(struct zd_display_service *service) {
    uint8_t before[ZD_DISPLAY_MAX_CONNECTORS];
    uint32_t i;
    int changes = 0;
    if (!service)
        return -ZD_EINVAL;
    for (i = 0; i < ZD_DISPLAY_MAX_CONNECTORS; ++i)
        before[i] = service->connectors[i].connected;
    (void)detect_connectors(service);
    /* keep the legacy conn[] model in sync for existing callers/tests */
    service->conn[ZD_DISPLAY_CONN_BUILTIN].connected =
        service->connectors[ZD_DISPLAY_CONN_BUILTIN].connected;
    service->conn[ZD_DISPLAY_CONN_HDMI].connected =
        service->connectors[ZD_DISPLAY_CONN_HDMI].connected;
    for (i = 0; i < ZD_DISPLAY_MAX_CONNECTORS; ++i)
        if (before[i] != service->connectors[i].connected)
            changes++;
    return changes;
}

int zd_display_service_set_mode(struct zd_display_service *service, uint32_t w,
                               uint32_t h, uint32_t bpp) {
    if (!service || !w || !h)
        return -ZD_EINVAL;
    if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 30 && bpp != 32)
        return -ZD_EINVAL;
    if (w > service->max_w || h > ZD_DISPLAY_G560_MAX_H)
        return -ZD_EINVAL;  /* G560 cannot present beyond 1080p */
    service->mode_w = w;
    service->mode_h = h;
    service->mode_bpp = bpp;
    return 0;
}

int zd_display_service_reset(struct zd_display_service *service) {
    int r;
    if (!service)
        return -ZD_EINVAL;
    service->consecutive_failures = 0;
    service->last_vsync_slot = UINT64_MAX;  /* restart the vsync grid */
    service->last_present_tick = 0;
    service->ra_pending = 0;
    if (service->state == ZD_DISPLAY_SUSPENDED)
        service->state = ZD_DISPLAY_ATTACHING;
    r = zd_display_service_probe(service);
    if (r != 0 && r != -ZD_ENOENT)
        return r;
    if (service->mode_w)
        zd_display_service_set_mode(service, service->mode_w, service->mode_h,
                                   service->mode_bpp);
    return 0;
}

/* ---------------- resources ---------------- */

int zd_display_service_ctx_create(struct zd_display_service *service, uint32_t *id) {
    uint32_t i;
    if (!service || !id)
        return -ZD_EINVAL;
    if (service->ctx_count >= ZD_DISPLAY_MAX_CTX)
        return -ZD_ENOSPC;
    for (i = 0; i < ZD_DISPLAY_MAX_CTX; ++i) {
        if (!service->ctx[i].active) {
            service->ctx[i].active = 1;
            service->ctx_count++;
            *id = service->ctx[i].id;
            return 0;
        }
    }
    return -ZD_ENOSPC;
}

int zd_display_service_bo_alloc(struct zd_display_service *service, uint32_t ctx,
                                uint32_t bytes, uint32_t *bo) {
    uint32_t idx;
    (void)ctx;
    if (!service || !bo || bytes == 0)
        return -ZD_EINVAL;
    if (service->bo_free_head >= ZD_DISPLAY_MAX_BO)
        return -ZD_ENOSPC;  /* pool exhausted */
    idx = service->bo_free_head;
    service->bo_free_head = service->bo[idx].next_free;
    service->bo[idx].in_use = 1;
    service->bo[idx].bytes = bytes;
    service->bo_count++;
    service->stats.bo_bytes_used += bytes;
    *bo = service->bo[idx].id;
    return 0;
}

int zd_display_service_bo_free(struct zd_display_service *service, uint32_t bo) {
    uint32_t idx;
    if (!service)
        return -ZD_EINVAL;
    if (bo == 0 || bo > ZD_DISPLAY_MAX_BO)
        return -ZD_EINVAL;
    idx = bo - 1;
    if (!service->bo[idx].in_use)
        return -ZD_EINVAL;
    service->stats.bo_bytes_used -= service->bo[idx].bytes;
    service->bo[idx].in_use = 0;
    service->bo[idx].bytes = 0;
    service->bo[idx].next_free = service->bo_free_head;
    service->bo_free_head = idx;
    if (service->bo_count) service->bo_count--;
    return 0;
}

/* ---------------- command pipeline ---------------- */

int zd_display_service_cmd_fill(struct zd_display_service *service, uint32_t ctx,
                               int32_t x, int32_t y, uint32_t w, uint32_t h,
                               uint32_t color, uint32_t fence) {
    uint32_t key;
    (void)fence;
    if (!service || ctx == 0)
        return -ZD_EINVAL;
    key = cmd_hash(1, ctx, x, y, w, h, color);
    if ((service->opt_flags & ZD_DISPLAY_OPT_COALESCE) && ring_coalesced(service, key)) {
        service->stats.commands_coalesced++;
        return 0;  /* identical in-flight cmd dropped */
    }
    service->stats.commands_executed++;
    return 0;
}

int zd_display_service_cmd_blit(struct zd_display_service *service, uint32_t ctx,
                               int32_t dx, int32_t dy, uint32_t w, uint32_t h,
                               uint32_t fence) {
    uint32_t key;
    (void)fence;
    if (!service || ctx == 0)
        return -ZD_EINVAL;
    key = cmd_hash(2, ctx, dx, dy, w, h, 0);
    if ((service->opt_flags & ZD_DISPLAY_OPT_COALESCE) && ring_coalesced(service, key)) {
        service->stats.commands_coalesced++;
        return 0;
    }
    service->stats.commands_executed++;
    return 0;
}

int zd_display_service_cmd_flip(struct zd_display_service *service, uint32_t ctx,
                               uint32_t fence) {
    uint32_t key;
    (void)fence; (void)ctx;
    key = cmd_hash(3, 0, 0, 0, 0, 0, 0);
    if ((service->opt_flags & ZD_DISPLAY_OPT_COALESCE) && ring_coalesced(service, key)) {
        service->stats.commands_coalesced++;
        return 0;
    }
    service->stats.commands_executed++;
    return 0;
}

int zd_display_service_mark_dirty(struct zd_display_service *service,
                                 struct zd_rect rect) {
    int64_t x0, y0, x1, y1;
    if (!service || !service->width || !service->height)
        return -ZD_EINVAL;
    x0 = rect.x; y0 = rect.y; x1 = rect.x + rect.w; y1 = rect.y + rect.h;
    if (rect.w <= 0 || rect.h <= 0)
        return 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)service->width) x1 = service->width;
    if (y1 > (int64_t)service->height) y1 = service->height;
    if (x0 >= x1 || y0 >= y1)
        return 0;
    service->stats.damage_rects_raw++;
    if (!service->pending_valid) {
        service->pending_damage.x = (int32_t)x0;
        service->pending_damage.y = (int32_t)y0;
        service->pending_damage.w = (int32_t)(x1 - x0);
        service->pending_damage.h = (int32_t)(y1 - y0);
        service->pending_valid = 1;
    } else if (service->opt_flags & ZD_DISPLAY_OPT_DAMAGE_MERGE) {
        int64_t px0 = service->pending_damage.x, py0 = service->pending_damage.y;
        int64_t px1 = px0 + service->pending_damage.w, py1 = py0 + service->pending_damage.h;
        if (x0 < px0) px0 = x0;
        if (y0 < py0) py0 = y0;
        if (x1 > px1) px1 = x1;
        if (y1 > py1) py1 = y1;
        service->pending_damage.x = (int32_t)px0;
        service->pending_damage.y = (int32_t)py0;
        service->pending_damage.w = (int32_t)(px1 - px0);
        service->pending_damage.h = (int32_t)(py1 - py0);
        service->stats.damage_merged++;
    } else {
        service->pending_damage.x = (int32_t)x0;
        service->pending_damage.y = (int32_t)y0;
        service->pending_damage.w = (int32_t)(x1 - x0);
        service->pending_damage.h = (int32_t)(y1 - y0);
    }
    return 0;
}

/* ---------------- presentation ---------------- */

static int __attribute__((hot)) present_submit(struct zd_display_service *service, uint32_t x, uint32_t y,
                         uint32_t w, uint32_t h, uint32_t stride_bytes,
                         const void *rect_ptr, uint64_t now_tick,
                         uint8_t is_urgent, uint8_t is_buffered) {
    uint32_t bpp = service->mode_bpp ? service->mode_bpp : service->info.bpp;
    uint64_t raw;
    int result;
    if ((service->opt_flags&ZD_DISPLAY_OPT_VBLANK_ALIGN) &&
        service->ops.wait_vblank) {
        uint64_t after=service->ops.vblank_count ?
            service->ops.vblank_count(service->ops.context) :
            service->last_vblank_count;
        uint64_t timeout=service->min_present_interval_ticks;
        int64_t waited;
        if (timeout && timeout<=UINT64_MAX/2U)
            timeout*=2U;
        else if (!timeout)
            timeout=ZD_DISPLAY_VBLANK_WAIT_TICKS;
        waited=service->ops.wait_vblank(service->ops.context,after,timeout);
        if (waited>0 && (uint64_t)waited>after) {
            service->last_vblank_count=(uint64_t)waited;
            service->stats.vblank_aligned_presents++;
        } else {
            /* A missing IRQ must not freeze the desktop; fall back to the
             * ordinary software copy after this bounded wait. */
            service->stats.vblank_wait_fallbacks++;
        }
    }
    /* This remains a CPU copy into live scanout. Starting after vblank may
     * reduce visible tearing, but is not an atomic flip and can still tear. */
    result=service->ops.present(service->ops.context,x,y,w,h,
                                stride_bytes,rect_ptr);
    if (result != 0) {
        service->stats.present_failures++;
        service->stats.presents_refused_degraded += (service->state == ZD_DISPLAY_DEGRADED) ? 1u : 0u;
        zd_metrics_add(service->metrics, ZD_METRIC_PRESENT_FAILURES, 1);
        service->consecutive_failures++;
        if (service->consecutive_failures >= service->failure_limit) {
            service->state = ZD_DISPLAY_SUSPENDED;
            service->consecutive_failures = 0;
        }
        return result;
    }
    /* byte accounting */
    if (bpp == 0) bpp = 32;
    raw = (uint64_t)w * h * (bpp / 8U);
    /* All currently supported presentation hooks copy pixels in software.
     * Legacy PAGE_FLIP/COMPRESS policy bits cannot reduce bytes without real
     * scanout swapping or a transport encoder, so account actual raw traffic. */
    service->stats.bytes_moved += raw;

    service->stats.frames_presented++;
    service->stats.frames_displayed++;
    service->stats.frames_delivered++;
    service->flip_count++;                 /* vsync-grid displayed frame */
    service->stats.flips++;
    zd_metrics_add(service->metrics, ZD_METRIC_FRAMES_PRESENTED, 1);
    if (is_buffered)
        service->stats.frames_buffered++;
    if (is_urgent) {
        service->stats.frames_urgent++;
        if (service->has_presented)
            service->urgent_latency_saved +=
                (now_tick > service->last_present_tick)
                    ? (now_tick - service->last_present_tick) : 0u;
    }
    if (service->has_presented)
        latency_record(service, now_tick - service->last_present_tick);
    service->last_present_tick = now_tick;
    service->has_presented = 1;
    service->consecutive_failures = 0;
    service->pending_valid = 0;
    service->pending_damage.w = 0;
    service->pending_damage.h = 0;
    return 0;
}

static int __attribute__((hot)) do_present(struct zd_display_service *service, const void *frame_base,
                     uint32_t stride_bytes, uint64_t now_tick, uint8_t bypass_pacing,
                     uint8_t is_mailbox) {
    uint32_t x, y, w, h, bytes_pp;
    const uint8_t *rect_ptr;
    uint8_t  submit = 0;
    uint8_t  buffered = 0;
    uint8_t  urgent = (uint8_t)(bypass_pacing && !is_mailbox);
    uint64_t min;
    if (!service || !frame_base)
        return -ZD_EINVAL;
    min = service->min_present_interval_ticks;
    if (service->state == ZD_DISPLAY_DEGRADED) {
        service->stats.presents_refused_degraded++;
        zd_metrics_add(service->metrics, ZD_METRIC_FRAMES_REFUSED, 1);
        return -ZD_ENOENT;
    }
    if (service->state == ZD_DISPLAY_SUSPENDED) {
        service->stats.presents_refused_suspended++;
        zd_metrics_add(service->metrics, ZD_METRIC_FRAMES_REFUSED, 1);
        return -ZD_ESTATE;
    }
    if (service->state != ZD_DISPLAY_LIVE)
        return -ZD_ESTATE;
    if (!service->pending_valid) {
        service->stats.presents_refused_empty++;
        service->stats.frames_idle_skipped++;
        zd_metrics_add(service->metrics, ZD_METRIC_FRAMES_REFUSED, 1);
        return -ZD_EAGAIN;  /* nothing to show: idle no-op */
    }

    /* Pacing decision against the vsync grid (only when a tick rate is known).
     * The grid is defined by min_present_interval_ticks = tick_rate/target.
     * Each vsync boundary retires the previous in-flight frames; within a
     * boundary, render-ahead queues up to render_ahead_max extra frames, and a
     * burst beyond that is a genuine missed-vsync (backpressure) rather than a
     * silent coalesce. Urgent and mailbox always bypass the budget. */
    if (bypass_pacing) {
        submit = 1;
    } else if (min == 0) {
        submit = 1;
    } else {
        uint64_t slot = now_tick / min;
        uint8_t ra_on = (service->opt_flags & ZD_DISPLAY_OPT_RENDER_AHEAD) ? 1u : 0u;
        if (slot != service->last_vsync_slot) {
            service->ra_pending = 0;            /* retire previous vsync's frames */
            service->last_vsync_slot = slot;
            submit = 1;
        } else if (ra_on && service->ra_pending < service->render_ahead_max) {
            buffered = 1;
            service->ra_pending++;
            submit = 1;
        } else if (ra_on) {
            service->stats.frames_missed++;
            service->stats.presents_refused_paced++;
            return -ZD_EAGAIN;   /* burst exceeded render-ahead depth */
        } else {
            service->stats.presents_refused_paced++;
            service->stats.frames_coalesced++;
            zd_metrics_add(service->metrics, ZD_METRIC_FRAMES_REFUSED, 1);
            return -ZD_EAGAIN;   /* sub-budget: harmless coalesce */
        }
    }

    if (submit) {
        if (!buffered)
            service->ra_pending++;   /* this vsync frame is in-flight until retire */
        x = (uint32_t)service->pending_damage.x;
        y = (uint32_t)service->pending_damage.y;
        w = (uint32_t)service->pending_damage.w;
        h = (uint32_t)service->pending_damage.h;
        bytes_pp = (service->mode_bpp ? service->mode_bpp : service->info.bpp) / 8U;
        if (bytes_pp == 0) bytes_pp = 4;
        rect_ptr = (const uint8_t *)frame_base + (uint64_t)y * stride_bytes +
                   (uint64_t)x * bytes_pp;
        if (is_mailbox) {
            if (service->has_presented && now_tick == service->last_present_tick)
                service->stats.frames_stale_dropped++;
            service->stats.frames_mailbox_presented++;
        }
        return present_submit(service, x, y, w, h, stride_bytes, rect_ptr, now_tick,
                             urgent, buffered);
    }
    return -ZD_EAGAIN;
}

int zd_display_service_present(struct zd_display_service *service,
                              const void *frame_base, uint32_t stride_bytes,
                              uint64_t now_tick) {
    /* Low-latency profile: mailbox coalescing keeps only the newest dirty
     * state for this vsync slot. It stays paced to the real 60Hz ceiling and
     * avoids redundant framebuffer syscalls when producers run faster. */
    if (service && service->low_latency)
        return do_present(service, frame_base, stride_bytes, now_tick, 0, 1);
    return do_present(service, frame_base, stride_bytes, now_tick, 0, 0);
}

int zd_display_service_present_urgent(struct zd_display_service *service,
                                     const void *frame_base, uint32_t stride_bytes,
                                     uint64_t now_tick) {
    return do_present(service, frame_base, stride_bytes, now_tick, 1, 0);
}

int zd_display_service_present_mailbox(struct zd_display_service *service,
                                      const void *frame_base,
                                      uint32_t stride_bytes, uint64_t now_tick) {
    return do_present(service, frame_base, stride_bytes, now_tick, 1, 1);
}

/* ---------------- policy / capability ---------------- */

int zd_display_service_set_opts(struct zd_display_service *service, uint32_t flags) {
    if (!service)
        return -ZD_EINVAL;
    service->opt_flags = flags;
    service->mailbox = (flags & ZD_DISPLAY_OPT_MAILBOX) ? 1u : 0u;
    service->low_latency = (flags & ZD_DISPLAY_OPT_LOW_LATENCY) ? 1u : 0u;
    return 0;
}

int zd_display_service_set_render_ahead(struct zd_display_service *service,
                                       uint32_t max_ahead) {
    if (!service)
        return -ZD_EINVAL;
    if (max_ahead > ZD_DISPLAY_RA_CAP)
        max_ahead = ZD_DISPLAY_RA_CAP;
    service->render_ahead_max = max_ahead ? max_ahead : 1u;
    service->opt_flags |= ZD_DISPLAY_OPT_RENDER_AHEAD;
    return 0;
}

int zd_display_service_set_priority(struct zd_display_service *service, uint8_t prio) {
    if (!service || prio > ZD_DISPLAY_PRIO_BACKGROUND)
        return -ZD_EINVAL;
    service->priority = prio;
    return 0;
}

int zd_display_service_set_cursor(struct zd_display_service *service, int32_t x,
                                 int32_t y, uint8_t on) {
    if (!service)
        return -ZD_EINVAL;
    /* Clamp the cursor to the live scanout so an out-of-range pointer can never
     * produce an invalid overlay coordinate. */
    if (service->state == ZD_DISPLAY_LIVE && service->width) {
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x > (int32_t)service->width - 1) x = (int32_t)service->width - 1;
        if (y > (int32_t)service->height - 1) y = (int32_t)service->height - 1;
    }
    service->cursor_x = x; service->cursor_y = y;
    service->cursor_on = on ? 1u : 0u;
    service->cursor_dirty = 1;
    return 0;
}

int zd_display_service_set_target(struct zd_display_service *service, uint32_t w,
                                 uint32_t h, uint32_t hz) {
    if (!service)
        return -ZD_EINVAL;
    if (w == 0 || h == 0 || hz == 0)
        return -ZD_EINVAL;
    /* G560 honesty: no 4K — the panel is 1366x768; HDMI external caps at 1080p. */
    if (w > service->max_w || h > ZD_DISPLAY_G560_MAX_H)
        return -ZD_EINVAL;
    if (hz > service->max_hz)
        hz = service->max_hz;   /* cap at G560 60Hz, no high-refresh */
    service->target_w = w;
    service->target_h = h;
    service->target_hz = hz;
    g560_apply_pacing(service);
    return 0;
}

int zd_display_service_set_power_mode(struct zd_display_service *service, uint8_t on) {
    if (!service)
        return -ZD_EINVAL;
    service->power_mode = on ? 1 : 0;
    if (on) {
        /* Lock to full power: clear eco and restore the G560-native 1366x768@60. */
        service->eco = 0;
        service->target_w = ZD_DISPLAY_G560_W;
        service->target_h = ZD_DISPLAY_G560_H;
        service->target_hz = ZD_DISPLAY_PRESENT_HZ;
        g560_apply_pacing(service);
    }
    return 0;
}

int zd_display_service_set_eco(struct zd_display_service *service, uint8_t on) {
    if (!service)
        return -ZD_EINVAL;
    if (on && service->power_mode)
        return -ZD_EPERM;   /* eco incompatible with always-full-power lock */
    service->eco = on ? 1 : 0;
    if (on) {
        service->target_w = ZD_DISPLAY_ECO_W;
        service->target_h = ZD_DISPLAY_ECO_H;
        service->target_hz = ZD_DISPLAY_ECO_HZ;
    } else {
        service->target_w = ZD_DISPLAY_G560_W;
        service->target_h = ZD_DISPLAY_G560_H;
        service->target_hz = ZD_DISPLAY_PRESENT_HZ;
    }
    g560_apply_pacing(service);
    return 0;
}

int zd_display_service_set_clock_hz(struct zd_display_service *service, uint64_t hz) {
    uint8_t tier;
    uint32_t ra;
    if (!service)
        return -ZD_EINVAL;
    service->clock_hz = hz;
    service->stats.clock_governor_runs++;
    if (hz < 1000000000ULL)
        tier = 0;
    else if (hz < 2000000000ULL)
        tier = 1;
    else if (hz < 3000000000ULL)
        tier = 2;
    else
        tier = 3;
    service->clock_tier = tier;
    ra = (tier == 0) ? 1u : (tier == 1) ? 2u : (tier == 2) ? 4u : 8u;
    service->render_ahead_max = ra;
    service->stats.clock_governor_adjustments++;
    /* Refresh stays clamped to the G560 60Hz ceiling (no high-refresh). */
    if (service->target_hz > service->max_hz)
        service->target_hz = service->max_hz;
    g560_apply_pacing(service);
    return 0;
}

int zd_display_service_set_low_latency(struct zd_display_service *service, uint8_t on) {
    if (!service)
        return -ZD_EINVAL;
    service->low_latency = on ? 1u : 0u;
    if (on)
        service->opt_flags |= ZD_DISPLAY_OPT_LOW_LATENCY;
    else
        service->opt_flags &= ~ZD_DISPLAY_OPT_LOW_LATENCY;
    return 0;
}

int zd_display_service_set_performance_profile(struct zd_display_service *service,
                                              uint8_t profile) {
    if (!service || profile > ZD_DISPLAY_PERF_MAX)
        return -ZD_EINVAL;
    if (profile == ZD_DISPLAY_PERF_MAX) {
        /* Full power, no eco, newest-frame coalescing. Keep at most one
         * in-flight frame: deeper render-ahead raises latency on a software
         * framebuffer and doesn't provide real hardware pipelining. */
        zd_display_service_set_power_mode(service, 1);
        service->clock_hz = 0; /* no hardware CPU-frequency control exists */
        service->clock_tier = 0;
        service->render_ahead_max = 1;
        service->opt_flags |= ZD_DISPLAY_OPT_RENDER_AHEAD;
        zd_display_service_set_low_latency(service, 1);
    } else {
        zd_display_service_set_low_latency(service, 0);
        service->opt_flags &= ~ZD_DISPLAY_OPT_RENDER_AHEAD;
        service->clock_hz = 0;
        service->clock_tier = 0;
        service->render_ahead_max = 1;
    }
    return 0;
}

int zd_display_service_set_tick_rate(struct zd_display_service *service,
                                    uint64_t ticks_per_sec) {
    if (!service)
        return -ZD_EINVAL;
    service->tick_rate_hz = ticks_per_sec;
    g560_apply_pacing(service);
    return 0;
}

int zd_display_service_set_pressure(struct zd_display_service *service, uint8_t level) {
    if (!service || level > 2)
        return -ZD_EINVAL;
    service->pressure = level;
    /* DVFS-style adaptive resolution: drop to 720p under pressure (still within
     * the G560 panel), restore native when pressure clears. */
    if (level >= 1 && !service->eco) {
        service->target_w = ZD_DISPLAY_ECO_W;
        service->target_h = ZD_DISPLAY_ECO_H;
    } else if (level == 0 && !service->eco) {
        service->target_w = ZD_DISPLAY_G560_W;
        service->target_h = ZD_DISPLAY_G560_H;
    }
    g560_apply_pacing(service);
    return 0;
}

int zd_display_service_set_deep_color(struct zd_display_service *service, uint8_t on) {
    if (!service)
        return -ZD_EINVAL;
    /* G560 built-in deep-color (10-bit) is software-rendered; the 2010 SDR panel
     * means hdr_capable stays 0 (no HDR claim). HDMI stays 8-bit. */
    service->deep_color = on ? 1u : 0u;
    service->conn[ZD_DISPLAY_CONN_BUILTIN].deep_color = on ? 1u : 0u;
    if (service->mode_bpp == 0)
        service->mode_bpp = on ? ZD_DISPLAY_DEEP_COLOR_BPP : 32u;
    return 0;
}

uint8_t zd_display_service_supports_deep_color(const struct zd_display_service *service,
                                              uint8_t conn) {
    if (!service || conn > ZD_DISPLAY_CONN_HDMI)
        return 0;
    return service->conn[conn].supports_deep_color;
}

uint8_t zd_display_service_hw_decode_supported(const struct zd_display_service *service,
                                             uint32_t codec) {
    (void)service; (void)codec;
    /* No hardware decode backend or capability probe is implemented yet;
     * report unsupported rather than inferring device capability. */
    return 0;
}

void zd_display_service_set_metrics(struct zd_display_service *service,
                                   struct zd_metrics *metrics) {
    if (service)
        service->metrics = metrics;
}

int zd_display_service_metrics(struct zd_display_service *service,
                              struct zd_display_stats *out) {
    if (!service || !out)
        return -ZD_EINVAL;
    *out = service->stats;
    return 0;
}

/* ============================================================================
 * Broad driver: real EDID parsing, connector enumeration + G560-clipped mode
 * lists, a multi-plane compositor (primary/overlay/cursor) with rotation,
 * integer scale, alpha blend and gamma, DPMS power states, vsync flip
 * accounting and hotplug. All G560-LOCKED: no 4K, 60Hz cap, SW-only,
 * hdr=0, hw_decode=0.
 * ==========================================================================*/

/* Synthesize the G560 panel's EDID from its fixed parameters (the on-hardware
 * ROM would be read by the firmware framebuffer tag; in the absence of a real
 * backend we build an equivalent, fully-valid 128-byte blob). */
static void build_g560_edid(uint8_t *b) {
    uint32_t i, sum = 0;
    static const uint8_t hdr[8] = {0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x00};
    for (i = 0; i < ZD_DISPLAY_EDID_SIZE; ++i)
        b[i] = 0;
    for (i = 0; i < 8; ++i)
        b[i] = hdr[i];
    b[8]  = 0x30; b[9]  = 0xAE;     /* manufacturer LEN */
    b[10] = 0x26; b[11] = 0x40;     /* product 0x4026 */
    b[12] = 0;    b[13] = 0; b[14] = 0; b[15] = 0;  /* serial 0 */
    b[16] = 1;    b[17] = 20;       /* week 1, year 2010 */
    b[18] = 1;    b[19] = 4;        /* EDID 1.4 */
    b[20] = 0x80;                    /* digital input */
    b[21] = 34;   b[22] = 19;       /* 34x19 cm */
    b[23] = 0x78;                    /* gamma 2.2 */
    b[24] = 0x02;                    /* RGB 4:4:4 */
    b[25] = 0xEE; b[26] = 0x91; b[27] = 0xA3; b[28] = 0x54; b[29] = 0x4C;
    b[30] = 0x99; b[31] = 0x26; b[32] = 0x0F; b[33] = 0x50; b[34] = 0x54;
    b[35] = 0x21; b[36] = 0x08; b[37] = 0x00;  /* established: 640x480/800x600/1024x768@60 */
    for (i = 38; i < 54; ++i) b[i] = 0x01;     /* standard timings: unused */
    /* detailed #1: 1366x768@60 preferred (pclk 6912*10kHz, 1440x800 totals) */
    b[54] = 0x00; b[55] = 0x1B;
    b[56] = 0x56; b[57] = 0x4A; b[58] = 0x50; b[59] = 0x00;
    b[60] = 0x20; b[61] = 0x30; b[62] = 0x10; b[63] = 0x10;
    b[64] = 0x11; b[65] = 0x00;
    b[66] = 0x58; b[67] = 0x01; b[68] = 0xC2; b[69] = 0x00;
    b[70] = 0x00; b[71] = 0x00;
    /* detailed #2: monitor name "G560" (descriptor, ignored by timing parser) */
    b[72] = 0x00; b[73] = 0x00; b[74] = 0x00; b[75] = 0xFC;
    b[76] = 0x00; b[77] = 'G'; b[78] = '5'; b[79] = '6'; b[80] = '0';
    b[81] = 0x00; b[82] = 0x00; b[83] = 0x00; b[84] = 0x00; b[85] = 0x00;
    b[86] = 0x00; b[87] = 0x00; b[88] = 0x00; b[89] = 0x0A;
    /* detailed #3/#4: dummy descriptors (00 00 => not detailed timing) */
    for (i = 90; i < 126; ++i) b[i] = 0x00;
    b[126] = 0x00;                              /* no extensions */
    for (i = 0; i < 127; ++i) sum += b[i];
    b[127] = (uint8_t)((256u - (sum & 0xFFu)) & 0xFFu);  /* checksum */
}

int zd_display_edid_parse(const uint8_t *edid, uint32_t len,
                         struct zd_display_edid *out) {
    uint32_t i, off;
    uint32_t pclk, ha, hb, va, vb, htot, vtot, hz;
    /* The 17 fixed resolutions of the EDID "established timings" bitmap. */
    static const struct {
        uint8_t byte; uint8_t bit; uint16_t w; uint16_t h; uint8_t hz;
    } estab[] = {
        {35,7,720,400,70},{35,6,720,400,88},
        {35,5,640,480,60},{35,4,640,480,67},{35,3,640,480,72},{35,2,640,480,75},
        {35,1,800,600,56},{35,0,800,600,60},
        {36,7,800,600,72},{36,6,800,600,75},{36,5,832,624,75},
        {36,4,1024,768,87},{36,3,1024,768,60},{36,2,1024,768,70},{36,1,1024,768,75},
        {36,0,1280,1024,75},{37,7,1152,870,75}
    };
    if (!edid || !out || len < ZD_DISPLAY_EDID_SIZE)
        return -ZD_EINVAL;
    for (i = 0; i < 8; ++i) {
        uint8_t expect = (i == 0 || i == 7) ? 0x00u : 0xFFu;
        if (edid[i] != expect)
            return -ZD_EINVAL;     /* bad EDID header */
    }
    for (i = 0; i < sizeof(*out); ++i)
        ((uint8_t *)out)[i] = 0;
    {
        uint8_t c1 = (uint8_t)((edid[8] >> 2) & 0x1F);
        uint8_t c2 = (uint8_t)(((edid[8] & 3) << 3) | (edid[9] >> 5));
        uint8_t c3 = (uint8_t)(edid[9] & 0x1F);
        out->vendor[0] = (char)('A' + c1 - 1);
        out->vendor[1] = (char)('A' + c2 - 1);
        out->vendor[2] = (char)('A' + c3 - 1);
        out->vendor[3] = 0;
    }
    out->product = (uint16_t)((uint16_t)edid[10] | ((uint16_t)edid[11] << 8));
    out->serial = (uint32_t)edid[12] | ((uint32_t)edid[13] << 8) |
                  ((uint32_t)edid[14] << 16) | ((uint32_t)edid[15] << 24);
    out->week = edid[16];
    out->year = 1990u + edid[17];
    out->version = edid[18];
    out->revision = edid[19];
    out->is_digital = (edid[20] & 0x80) ? 1u : 0u;
    out->max_clock_10mhz = 0;
    out->timing_count = 0;
    out->preferred_index = 0;
    /* Detailed timing descriptors -> authoritative modes. */
    for (off = 54; off + 18 <= 126; off += 18) {
        if (edid[off] == 0 && edid[off + 1] == 0)
            continue;   /* descriptor block, not a timing */
        pclk = (uint32_t)edid[off] | ((uint32_t)edid[off + 1] << 8);
        if (pclk == 0)
            continue;
        ha = (uint32_t)edid[off + 2] | (((uint32_t)edid[off + 4] & 0xF0u) << 4);
        hb = (uint32_t)edid[off + 3] | (((uint32_t)edid[off + 4] & 0x0Fu) << 8);
        va = (uint32_t)edid[off + 5] | (((uint32_t)edid[off + 7] & 0xF0u) << 4);
        vb = (uint32_t)edid[off + 6] | (((uint32_t)edid[off + 7] & 0x0Fu) << 8);
        htot = ha + hb; vtot = va + vb;
        if (htot == 0 || vtot == 0)
            continue;
        hz = (pclk * 10000u) / (htot * vtot);
        if (out->timing_count < ZD_DISPLAY_MAX_TIMINGS) {
            uint32_t idx = out->timing_count;
            uint8_t first = (idx == 0) ? 1u : 0u;
            out->timings[idx].width = ha;
            out->timings[idx].height = va;
            out->timings[idx].hz = hz ? (uint8_t)hz : 60u;
            out->timings[idx].preferred = first;
            if (first) out->preferred_index = idx;
            if (out->native_w == 0) { out->native_w = ha; out->native_h = va; }
            out->timing_count++;
        }
    }
    /* Established timings (well-defined fixed resolutions). */
    for (i = 0; i < sizeof(estab) / sizeof(estab[0]); ++i) {
        if (edid[estab[i].byte] & (1u << estab[i].bit)) {
            if (out->timing_count < ZD_DISPLAY_MAX_TIMINGS) {
                uint32_t idx = out->timing_count;
                out->timings[idx].width = estab[i].w;
                out->timings[idx].height = estab[i].h;
                out->timings[idx].hz = estab[i].hz;
                out->timings[idx].preferred = 0;
                out->timing_count++;
            }
        }
    }
    /* Standard timings (best-effort; the synthetic blob leaves them unused). */
    for (i = 38; i + 1 < 54; i += 2) {
        uint8_t b0 = edid[i], b1 = edid[i + 1];
        uint32_t sh, sv;
        if (b0 == 0x01 && b1 == 0x01) continue;   /* unused sentinel */
        if (b0 & 0x80) continue;                  /* reserved/other */
        sh = ((uint32_t)b0 + 31u) * 8u;
        sv = (b1 & 0x80) ? (sh * 3u / 4u) : (sh * 10u / 16u);
        if (out->timing_count < ZD_DISPLAY_MAX_TIMINGS) {
            uint32_t idx = out->timing_count;
            out->timings[idx].width = sh;
            out->timings[idx].height = sv;
            out->timings[idx].hz = (uint8_t)(60u + (b1 & 0x3F));
            out->timings[idx].preferred = 0;
            out->timing_count++;
        }
    }
    out->valid = (out->timing_count > 0) ? 1u : 0u;
    return out->valid ? 0 : -ZD_EINVAL;
}

/* Derive the G560-clipped mode list for a connector from its parsed EDID. */
static void build_modes(struct zd_display_connector_info *c) {
    uint32_t i, n = 0;
    uint32_t seen[ZD_DISPLAY_MAX_MODES];
    if (!c->edid.valid) { c->mode_count = 0; return; }
    for (i = 0; i < c->edid.timing_count && n < ZD_DISPLAY_MAX_MODES; ++i) {
        uint32_t w = c->edid.timings[i].width;
        uint32_t h = c->edid.timings[i].height;
        uint32_t hz = c->edid.timings[i].hz;
        uint32_t key, j;
        if (w == 0 || h == 0) continue;
        if (w > c->max_w) w = c->max_w;        /* G560 honesty: never 4K */
        if (h > c->max_h) h = c->max_h;
        if (hz > ZD_DISPLAY_MAX_HZ) hz = ZD_DISPLAY_MAX_HZ;  /* 60Hz cap */
        key = (w | (h << 16) | (hz << 24));
        for (j = 0; j < n; ++j)
            if (seen[j] == key) break;
        if (j < n) continue;                    /* dedupe */
        seen[n] = key;
        c->modes[n].width = w; c->modes[n].height = h;
        c->modes[n].hz = hz; c->modes[n].bpp = 32;
        c->modes[n].preferred = c->edid.timings[i].preferred;
        n++;
    }
    c->mode_count = n;
}

/* Real connector detection: read each connector's EDID (via ops.edid when the
 * backend provides it, else synthesize the G560 panel) and build its mode list.
 * Returns the number of connected connectors. */
static uint32_t detect_connectors(struct zd_display_service *s) {
    uint8_t blob[ZD_DISPLAY_EDID_SIZE];
    uint8_t connected[ZD_DISPLAY_MAX_CONNECTORS] = {0, 0};
    uint32_t len, i, cnt = 0;
    /* Built-in eDP: always present; G560 panel EDID (real or synthesized). */
    if (s->ops.edid &&
        s->ops.edid(s->ops.context, ZD_DISPLAY_CONN_BUILTIN, blob,
                    ZD_DISPLAY_EDID_SIZE, &len) == 0 &&
        len >= ZD_DISPLAY_EDID_SIZE &&
        zd_display_edid_parse(blob, len, &s->connectors[0].edid) == 0 &&
        s->connectors[0].edid.valid) {
        /* real EDID accepted */
    } else {
        build_g560_edid(blob);
        (void)zd_display_edid_parse(blob, ZD_DISPLAY_EDID_SIZE, &s->connectors[0].edid);
    }
    s->connectors[0].type = ZD_DISPLAY_CONN_BUILTIN;
    s->connectors[0].max_w = ZD_DISPLAY_G560_W;
    s->connectors[0].max_h = ZD_DISPLAY_G560_H;
    s->connectors[0].connected = s->connectors[0].edid.valid ? 1u : 0u;
    /* HDMI external: only connected when the backend reports an EDID. */
    s->connectors[1].type = ZD_DISPLAY_CONN_HDMI;
    s->connectors[1].max_w = ZD_DISPLAY_G560_MAX_W;
    s->connectors[1].max_h = ZD_DISPLAY_G560_MAX_H;
    s->connectors[1].connected = 0;
    if (s->ops.edid &&
        s->ops.edid(s->ops.context, ZD_DISPLAY_CONN_HDMI, blob,
                    ZD_DISPLAY_EDID_SIZE, &len) == 0 &&
        len >= ZD_DISPLAY_EDID_SIZE &&
        zd_display_edid_parse(blob, len, &s->connectors[1].edid) == 0 &&
        s->connectors[1].edid.valid) {
        s->connectors[1].connected = 1u;
    }
    for (i = 0; i < ZD_DISPLAY_MAX_CONNECTORS; ++i) {
        build_modes(&s->connectors[i]);
        s->connectors[i].dpms = ZD_DPMS_ON;
        if (s->connectors[i].connected) { connected[i] = 1u; cnt++; }
    }
    (void)connected;
    s->connector_count = cnt;
    s->stats.connectors_scanned++;
    return cnt;
}

int zd_display_service_scan_connectors(struct zd_display_service *service) {
    if (!service)
        return -ZD_EINVAL;
    return (int)detect_connectors(service);
}

int zd_display_service_connector_count(const struct zd_display_service *service) {
    if (!service)
        return -ZD_EINVAL;
    return (int)service->connector_count;
}

int zd_display_service_connector_info(struct zd_display_service *service,
                                     uint8_t index,
                                     struct zd_display_connector_info *out) {
    if (!service || !out || index >= ZD_DISPLAY_MAX_CONNECTORS)
        return -ZD_EINVAL;
    *out = service->connectors[index];
    return 0;
}

/* Copy XRGB8888 words while normalizing the unused high byte to opaque,
 * matching the generic compositor's output contract without libc memcpy. */
static inline __attribute__((always_inline)) void copy_opaque_xrgb(uint32_t *dst,
                                                                  const uint32_t *src,
                                                                  uint64_t pixels) {
    for (uint64_t i = 0; i < pixels; ++i)
        dst[i] = src[i] | 0xFF000000u;
}

/* Exact floor(value / 255) for value in [0, 65025], without integer divide.
 * This is the maximum range of an 8-bit source/destination alpha blend. */
static inline __attribute__((always_inline)) uint32_t div255_u16(uint32_t value) {
    return (value + 1u + (value >> 8)) >> 8;
}

/* Pure compositor: blend enabled planes (primary < overlay < cursor) into out,
 * an XRGB8888 buffer of dst_w*dst_h pixels. Applies per-plane integer scale,
 * rotation, alpha blend and the supplied gamma LUT. Used by present_planes and
 * by the unit tests. */
int __attribute__((hot)) zd_display_compose(const struct zd_display_plane *planes, uint32_t count,
                       uint32_t dst_w, uint32_t dst_h,
                       const uint16_t *gamma_lut, uint32_t gamma_entries,
                       uint32_t *out) {
    uint32_t p;
    int32_t dx, dy;
    uint32_t total;
    uint8_t use_gamma, copied_base = 0;
    if (!out || (count && !planes) || dst_w == 0 || dst_h == 0 ||
        dst_w > UINT32_MAX / dst_h)
        return -ZD_EINVAL;
    use_gamma = (gamma_lut && gamma_entries >= ZD_DISPLAY_GAMMA_ENTRIES) ? 1u : 0u;
    total = dst_w * dst_h;
    /* Fast path: a single, opaque, axis-aligned, full-frame primary with no
     * transform/scale/alpha and no gamma is a straight XRGB8888 word copy —
     * O(n) memmove-class throughput instead of the per-pixel branchy loop.
     * Covers the dominant "one window covering the panel" case on G560. */
    if (count == 1 && planes[0].enabled &&
        planes[0].type == ZD_PLANE_PRIMARY &&
        planes[0].alpha == 255 && planes[0].transform == ZD_TRANSFORM_NONE &&
        (planes[0].scale == 0 || planes[0].scale == 1) &&
        planes[0].pixels &&
        planes[0].dst_x == 0 && planes[0].dst_y == 0 &&
        planes[0].dst_w > 0 && planes[0].dst_h > 0 &&
        (uint32_t)planes[0].dst_w == dst_w &&
        (uint32_t)planes[0].dst_h == dst_h &&
        planes[0].src_w == dst_w && planes[0].src_h == dst_h &&
        dst_w <= UINT32_MAX / 4U &&
        planes[0].stride_bytes >= dst_w * 4U &&
        (planes[0].stride_bytes & 3u) == 0 &&
        ((uintptr_t)planes[0].pixels & 3u) == 0 && !use_gamma) {
        const uint32_t *src = (const uint32_t *)planes[0].pixels;
        uint32_t y;
        for (y = 0; y < dst_h; ++y)
            copy_opaque_xrgb(out + (uint64_t)y * dst_w,
                             src + (uint64_t)y * (planes[0].stride_bytes / 4U),
                             dst_w);
        return 0;
    }
    /* If plane zero is a full-screen opaque primary, it already covers every
     * output pixel. Seed scanout directly from it instead of clearing to black
     * and then drawing the primary again; later planes still blend in order. */
    if (count > 1 && planes[0].enabled &&
        planes[0].type == ZD_PLANE_PRIMARY && planes[0].alpha == 255 &&
        planes[0].transform == ZD_TRANSFORM_NONE &&
        (planes[0].scale == 0 || planes[0].scale == 1) &&
        planes[0].pixels && planes[0].dst_x == 0 && planes[0].dst_y == 0 &&
        planes[0].dst_w > 0 && planes[0].dst_h > 0 &&
        (uint32_t)planes[0].dst_w == dst_w &&
        (uint32_t)planes[0].dst_h == dst_h &&
        planes[0].src_w == dst_w && planes[0].src_h == dst_h &&
        dst_w <= UINT32_MAX / 4U &&
        planes[0].stride_bytes >= dst_w * 4U &&
        (planes[0].stride_bytes & 3u) == 0 &&
        ((uintptr_t)planes[0].pixels & 3u) == 0 && !use_gamma) {
        const uint32_t *src = (const uint32_t *)planes[0].pixels;
        uint32_t y;
        for (y = 0; y < dst_h; ++y)
            copy_opaque_xrgb(out + (uint64_t)y * dst_w,
                             src + (uint64_t)y * (planes[0].stride_bytes / 4U),
                             dst_w);
        copied_base = 1;
    }
    if (!copied_base)
        for (uint32_t k = 0; k < total; ++k)
            out[k] = 0xFF000000u;   /* opaque black */
    for (p = copied_base ? 1u : 0u; p < count; ++p) {
        const struct zd_display_plane *pl = &planes[p];
        uint8_t scale;
        if (!pl->enabled)
            continue;
        if (pl->type != ZD_PLANE_PRIMARY && pl->type != ZD_PLANE_OVERLAY &&
            pl->type != ZD_PLANE_CURSOR)
            continue;
        if (pl->alpha == 0)
            continue; /* fully transparent: no source reads or pixel work */
        if (pl->dst_w == 0 || pl->dst_h == 0)
            continue;
        if (pl->src_w == 0 || pl->src_h == 0)
            continue;
        if (!pl->pixels)
            return -ZD_EINVAL;
        scale = pl->scale ? pl->scale : 1u;
        /* Common opaque, untransformed plane: clip once, then copy contiguous
         * rows. This skips per-pixel screen/source bounds, transform dispatch,
         * gamma checks and alpha divisions. It also handles padded source rows
         * and partially off-screen planes. */
        if (pl->alpha == 255 && pl->transform == ZD_TRANSFORM_NONE &&
            scale == 1 && !use_gamma &&
            pl->src_w <= UINT32_MAX / 4U &&
            pl->stride_bytes >= pl->src_w * 4U &&
            (pl->stride_bytes & 3u) == 0 &&
            ((uintptr_t)pl->pixels & 3u) == 0) {
            int64_t sx0 = 0, sy0 = 0, sx1 = pl->dst_w, sy1 = pl->dst_h;
            int64_t screen_x0 = pl->dst_x, screen_y0 = pl->dst_y;
            if (sx0 < -(int64_t)pl->dst_x) sx0 = -(int64_t)pl->dst_x;
            if (sy0 < -(int64_t)pl->dst_y) sy0 = -(int64_t)pl->dst_y;
            if (sx1 > (int64_t)dst_w - pl->dst_x)
                sx1 = (int64_t)dst_w - pl->dst_x;
            if (sy1 > (int64_t)dst_h - pl->dst_y)
                sy1 = (int64_t)dst_h - pl->dst_y;
            if (sx1 > pl->src_w) sx1 = pl->src_w;
            if (sy1 > pl->src_h) sy1 = pl->src_h;
            if (sx0 < sx1 && sy0 < sy1) {
                uint64_t row_pixels = (uint64_t)(sx1 - sx0);
                uint64_t dst_x = (uint64_t)(screen_x0 + sx0);
                for (int64_t row = sy0; row < sy1; ++row) {
                    uint64_t src_off = (uint64_t)row * (pl->stride_bytes / 4U) +
                                       (uint64_t)sx0;
                    uint64_t dst_off = (uint64_t)(screen_y0 + row) * dst_w + dst_x;
                    copy_opaque_xrgb(&out[dst_off],
                                     (const uint32_t *)pl->pixels + src_off,
                                     row_pixels);
                }
            }
            continue;
        }
        for (dy = 0; dy < pl->dst_h; ++dy) {
            int32_t oy = pl->dst_y + (int32_t)dy;
            uint32_t sy_base;
            if (oy < 0 || (uint32_t)oy >= dst_h) continue;
            sy_base = (uint32_t)dy / scale;
            for (dx = 0; dx < pl->dst_w; ++dx) {
                int32_t ox = pl->dst_x + (int32_t)dx;
                uint32_t sx, u, v, sr;
                uint32_t pix, di;
                uint8_t b, g, r, a, db, dg, dr, nr, ng, nb;
                if (ox < 0 || (uint32_t)ox >= dst_w) continue;
                sx = (uint32_t)dx / scale;
                switch (pl->transform) {
                    case ZD_TRANSFORM_ROT_90:
                        u = pl->src_h - 1u - sy_base; v = sx; break;
                    case ZD_TRANSFORM_ROT_180:
                        u = pl->src_w - 1u - sx; v = pl->src_h - 1u - sy_base; break;
                    case ZD_TRANSFORM_ROT_270:
                        u = sy_base; v = pl->src_w - 1u - sx; break;
                    default:
                        u = sx; v = sy_base; break;
                }
                if (u >= pl->src_w || v >= pl->src_h) continue;  /* transparent */
                sr = v * pl->stride_bytes + u * 4u;
                if (sr + 4u > pl->src_h * pl->stride_bytes) continue;
                pix = *(const uint32_t *)((const uint8_t *)pl->pixels + sr);
                b = (uint8_t)(pix & 0xFFu);
                g = (uint8_t)((pix >> 8) & 0xFFu);
                r = (uint8_t)((pix >> 16) & 0xFFu);
                if (use_gamma) {
                    r = (uint8_t)(gamma_lut[r] & 0xFFu);
                    g = (uint8_t)(gamma_lut[g] & 0xFFu);
                    b = (uint8_t)(gamma_lut[b] & 0xFFu);
                }
                a = pl->alpha;
                di = (uint32_t)oy * dst_w + (uint32_t)ox;
                pix = out[di];
                db = (uint8_t)(pix & 0xFFu);
                dg = (uint8_t)((pix >> 8) & 0xFFu);
                dr = (uint8_t)((pix >> 16) & 0xFFu);
                nr = (uint8_t)div255_u16(r * a + dr * (255u - a));
                ng = (uint8_t)div255_u16(g * a + dg * (255u - a));
                nb = (uint8_t)div255_u16(b * a + db * (255u - a));
                out[di] = 0xFF000000u | ((uint32_t)nr << 16) |
                          ((uint32_t)ng << 8) | nb;
            }
        }
    }
    return 0;
}

int zd_display_service_plane_set(struct zd_display_service *service,
                                const struct zd_display_plane *plane) {
    uint32_t i;
    uint8_t found = 0;
    if (!service || !plane)
        return -ZD_EINVAL;
    if (plane->type > ZD_PLANE_CURSOR)
        return -ZD_EINVAL;
    for (i = 0; i < ZD_DISPLAY_MAX_PLANES; ++i)
        if (service->planes[i].type == plane->type) {
            service->planes[i] = *plane;
            found = 1; break;
        }
    if (!found)
        for (i = 0; i < ZD_DISPLAY_MAX_PLANES; ++i)
            if (!service->planes[i].enabled) {
                service->planes[i] = *plane;
                found = 1; break;
            }
    if (!found)
        return -ZD_ENOSPC;
    service->plane_count = 0;
    for (i = 0; i < ZD_DISPLAY_MAX_PLANES; ++i)
        if (service->planes[i].enabled) service->plane_count++;
    return 0;
}

int zd_display_service_plane_disable(struct zd_display_service *service,
                                    uint8_t type) {
    uint32_t i;
    if (!service || type > ZD_PLANE_CURSOR)
        return -ZD_EINVAL;
    for (i = 0; i < ZD_DISPLAY_MAX_PLANES; ++i)
        if (service->planes[i].type == type)
            service->planes[i].enabled = 0;
    service->plane_count = 0;
    for (i = 0; i < ZD_DISPLAY_MAX_PLANES; ++i)
        if (service->planes[i].enabled) service->plane_count++;
    return 0;
}

int zd_display_service_present_planes(struct zd_display_service *service,
                                     void *out_frame, uint32_t stride,
                                     uint64_t now_tick) {
    uint32_t mw, mh, need;
    if (!service || !out_frame || stride == 0)
        return -ZD_EINVAL;
    if (service->state == ZD_DISPLAY_DEGRADED)
        return -ZD_ENOENT;
    if (service->state == ZD_DISPLAY_SUSPENDED)
        return -ZD_ESTATE;
    if (service->state != ZD_DISPLAY_LIVE)
        return -ZD_ESTATE;
    mw = service->mode_w ? service->mode_w : service->width;
    mh = service->mode_h ? service->mode_h : service->height;
    if (mw == 0 || mh == 0)
        return -ZD_EINVAL;
    need = mw * mh;
    if (need > ZD_DISPLAY_G560_W * ZD_DISPLAY_G560_H)
        return -ZD_ENOMEM;   /* exceeds G560 scanout */
    if (zd_display_compose(service->planes, service->plane_count, mw, mh,
                           service->gamma_set && !service->gamma_hardware
                               ? service->gamma_lut : 0,
                           service->gamma_set && !service->gamma_hardware
                               ? ZD_DISPLAY_GAMMA_ENTRIES : 0,
                           (uint32_t *)out_frame) != 0)
        return -ZD_EINVAL;
    service->stats.frames_composited++;
    service->pending_damage.x = 0; service->pending_damage.y = 0;
    service->pending_damage.w = (int32_t)mw; service->pending_damage.h = (int32_t)mh;
    service->pending_valid = 1;
    return do_present(service, out_frame, stride, now_tick, 0, 0);
}

int zd_display_service_set_dpms(struct zd_display_service *service, uint8_t conn,
                               uint8_t state) {
    if (!service || conn >= ZD_DISPLAY_MAX_CONNECTORS || state > ZD_DPMS_OFF)
        return -ZD_EINVAL;
    if (state != ZD_DPMS_ON && !service->connectors[conn].connected)
        return -ZD_EINVAL;   /* cannot power a disconnected connector */
    service->connectors[conn].dpms = state;
    if (service->ops.set_dpms)
        service->ops.set_dpms(service->ops.context, conn, state);
    return 0;
}

int zd_display_service_set_gamma(struct zd_display_service *service,
                                const uint16_t *lut, uint32_t entries) {
    uint32_t i, n;
    if (!service || !lut || entries == 0)
        return -ZD_EINVAL;
    n = (entries > ZD_DISPLAY_GAMMA_ENTRIES) ? ZD_DISPLAY_GAMMA_ENTRIES : entries;
    for (i = 0; i < n; ++i)
        service->gamma_lut[i] = lut[i];
    service->gamma_set = 1;
    service->gamma_hardware = 0;
    if (service->ops.set_gamma) {
        int result=service->ops.set_gamma(service->ops.context,
                                          service->gamma_lut,
                                          ZD_DISPLAY_GAMMA_ENTRIES);
        service->gamma_hardware = result > 0 ? 1u : 0u;
    }
    return 0;
}

uint64_t zd_display_service_flip_count(const struct zd_display_service *service) {
    if (!service)
        return 0;
    if (service->ops.flip_count)
        return service->ops.flip_count(service->ops.context);
    return service->flip_count;
}

uint64_t zd_display_service_vblank_count(const struct zd_display_service *service) {
    if (!service || !service->ops.vblank_count)
        return 0; /* never synthesize a hardware vblank */
    return service->ops.vblank_count(service->ops.context);
}

int64_t zd_display_service_wait_vblank(const struct zd_display_service *service,
                                       uint64_t after,
                                       uint64_t timeout_ticks) {
    if (!service || !service->ops.wait_vblank)
        return -ZD_ENODEV;
    return service->ops.wait_vblank(service->ops.context,after,timeout_ticks);
}

int64_t zd_display_service_hardware_state(
    const struct zd_display_service *service,
    struct zeroos_display_hw_state *out) {
    if (!service || !out)
        return -ZD_EINVAL;
    if (!service->ops.hardware_state)
        return -ZD_ENODEV;
    return service->ops.hardware_state(service->ops.context,out);
}
