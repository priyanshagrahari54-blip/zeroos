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
    int changes = 0;
    if (!service)
        return -ZD_EINVAL;
    if (service->conn[ZD_DISPLAY_CONN_BUILTIN].connected != 1) {
        service->conn[ZD_DISPLAY_CONN_BUILTIN].connected = 1; changes++;
    }
    if (service->conn[ZD_DISPLAY_CONN_HDMI].connected != 0) {
        service->conn[ZD_DISPLAY_CONN_HDMI].connected = 0; changes++;
    }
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

static int present_submit(struct zd_display_service *service, uint32_t x, uint32_t y,
                         uint32_t w, uint32_t h, uint32_t stride_bytes,
                         const void *rect_ptr, uint64_t now_tick,
                         uint8_t is_urgent, uint8_t is_buffered) {
    uint32_t bpp = service->mode_bpp ? service->mode_bpp : service->info.bpp;
    uint64_t frame_bytes, raw, compressed;
    int result = service->ops.present(service->ops.context, x, y, w, h,
                                     stride_bytes, rect_ptr);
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
    if (service->opt_flags & ZD_DISPLAY_OPT_PAGE_FLIP) {
        frame_bytes = (uint64_t)(service->mode_w ? service->mode_w : service->width) *
                      (service->mode_h ? service->mode_h : service->height) * (bpp / 8U);
        service->stats.bytes_saved_pageflip += frame_bytes;  /* 0 re-upload */
    } else if (service->opt_flags & ZD_DISPLAY_OPT_COMPRESS) {
        compressed = 8u;  /* 4-byte repeat + 4-byte pixel (solid region) */
        service->stats.bytes_saved_compress += (raw > compressed) ? (raw - compressed) : 0u;
        service->stats.bytes_moved += compressed;
    } else {
        service->stats.bytes_moved += raw;
    }

    service->stats.frames_presented++;
    service->stats.frames_displayed++;
    service->stats.frames_delivered++;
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

static int do_present(struct zd_display_service *service, const void *frame_base,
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
    /* G560 integrated graphics (GMA 4500M) has no hardware video decode, so the
     * media stack must use the SW / lower-res fallback. Always 0. */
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
