/* ZBrowser engine orchestrator.  See webengine.h. */
#include <zeroos/desktop/webengine.h>
#include <zeroos/desktop/url.h>
#include <zeroos/desktop/draw.h>

static uint32_t e_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

static void e_copy(char *d, uint32_t cap, const char *s) {
    uint32_t i = 0;
    if (!d || !cap)
        return;
    if (!s) {
        d[0] = 0;
        return;
    }
    while (s[i] && i + 1 < cap) {
        d[i] = s[i];
        ++i;
    }
    d[i] = 0;
}

static struct zd_webengine_page *e_page(struct zd_webengine *e,
                                        uint32_t slot) {
    if (!e || slot >= ZD_WEBENGINE_TABS || !e->pages[slot].used)
        return 0;
    return &e->pages[slot];
}

void zd_webengine_init(struct zd_webengine *e,
                       const struct zd_webengine_config *cfg) {
    if (!e)
        return;
    zd_memset(e, 0, sizeof(*e));
    if (cfg)
        e->cfg = *cfg;
    zd_webhttp_init(&e->http, e->cfg.connect, e->cfg.read, e->cfg.write,
                    e->cfg.close, e->cfg.resolve, e->cfg.io_ctx);
    zd_webcache_init(&e->cache);
    zd_webdom_init(&e->dom);
    zd_weblayout_init(&e->layout);
    zd_webpolicy_init(&e->policy);
    zd_webpolicy_load_defaults(&e->policy);
    zd_browser_init(&e->tabs, 0, 0, 0);
    if (e->cfg.private_mode) {
        zd_webpolicy_set_private(&e->policy, 1);
        zd_webcache_set_disabled(&e->cache, 1);
    }
    e->focused = UINT32_MAX;
}

int zd_webengine_new_tab(struct zd_webengine *e, uint32_t *slot_out) {
    uint32_t i;
    uint32_t tab_id = 0;

    if (!e || !slot_out)
        return -ZD_EINVAL;
    for (i = 0; i < ZD_WEBENGINE_TABS; ++i) {
        if (!e->pages[i].used) {
            struct zd_webengine_page *p = &e->pages[i];
            zd_memset(p, 0, sizeof(*p));
            p->used = 1;
            p->stage = ZD_WE_IDLE;
            p->zoom = 2;
            if (zd_browser_open(&e->tabs, 0, &tab_id) == 0)
                p->tab_id = tab_id;
            e->focused = i;
            *slot_out = i;
            return 0;
        }
    }
    return -ZD_ENOSPC;
}

int zd_webengine_close_tab(struct zd_webengine *e, uint32_t slot) {
    struct zd_webengine_page *p = e_page(e, slot);
    if (!p)
        return -ZD_ENOENT;
    if (p->tab_id)
        zd_browser_close(&e->tabs, p->tab_id);
    p->used = 0;
    if (e->focused == slot)
        e->focused = UINT32_MAX;
    return 0;
}

int zd_webengine_focus(struct zd_webengine *e, uint32_t slot) {
    struct zd_webengine_page *p = e_page(e, slot);
    if (!p)
        return -ZD_ENOENT;
    if (e->focused == slot)
        return 0;
    e->focused = slot;
    if (p->tab_id)
        zd_browser_event(&e->tabs, p->tab_id, ZD_TAB_EV_FOCUS, 0);
    /* relayout the newly focused document from its cached copy */
    if (p->stage == ZD_WE_READY && p->url[0]) {
        const struct zd_webcache_entry *entry = 0;
        uint32_t len = 0;
        const uint8_t *body;
        zd_webcache_probe(&e->cache, p->url, 0, &entry);
        body = entry ? zd_webcache_body(&e->cache, entry, &len) : 0;
        if (body && len) {
            struct zd_weblayout_viewport vp;
            zd_memcpy(e->body, body, len);
            e->body_len = len;
            zd_webdom_reset(&e->dom);
            while (zd_webdom_parse(&e->dom, e->body, e->body_len,
                                   e->body_len + 1) == 0)
                ;
            vp.width = 1366 - 32;
            vp.height = 768 - 96;
            vp.base_scale = p->zoom;
            zd_weblayout_run(&e->layout, &e->dom, &vp);
            e->stats.layouts++;
        }
    }
    return 0;
}

/* Begin (or restart) a network fetch for the focused pipeline. */
static int e_start_fetch(struct zd_webengine *e, const char *url,
                         uint32_t hops, uint64_t now_ms) {
    struct zd_webhttp_request req;
    const struct zd_webcache_entry *entry = 0;
    int state;

    zd_memset(&req, 0, sizeof(req));
    req.url = url;
    req.method = ZD_WEBHTTP_M_GET;
    req.sink = (uint8_t *)e->body;
    req.sink_cap = ZD_WEBENGINE_BODY_CAP;
    req.hops = (uint8_t)hops;
    req.allow_downgrade = e->cfg.allow_downgrade;
    state = zd_webcache_probe(&e->cache, url, now_ms, &entry);
    if (state == ZD_WEBCACHE_STALE && entry) {
        if (entry->has_etag)
            req.if_none_match = entry->etag;
        if (entry->has_last_modified)
            req.if_modified_since = entry->last_modified;
    }
    if (zd_webhttp_begin(&e->http, &req, now_ms) < 0)
        return -ZD_EBUSY;
    e->fetch_hops = hops;
    e_copy(e->fetch_url, ZD_WEBENGINE_URL, url);
    e->stats.fetches++;
    return 0;
}

int zd_webengine_navigate(struct zd_webengine *e, uint32_t slot,
                          const char *url, uint64_t now_ms) {
    struct zd_webengine_page *p = e_page(e, slot);
    struct zd_url parsed;
    char origin[ZD_WEBPOLICY_ORIGIN];
    const struct zd_webcache_entry *entry = 0;

    if (!p || !url)
        return -ZD_EINVAL;
    if (zd_url_parse(url, &parsed) < 0)
        return -ZD_EINVAL;
    e->stats.navigations++;

    /* security gate: scheme already validated; blocklist + permissions */
    e_copy(origin, sizeof(origin), "https://");
    {
        uint32_t o = e_len(origin), i = 0;
        while (parsed.host[i] && o + 1 < sizeof(origin))
            origin[o++] = parsed.host[i++];
        origin[o] = 0;
    }
    if (zd_webpolicy_blocked(&e->policy, url)) {
        e->stats.blocked++;
        p->last_error = -ZD_EPERM;
        p->stage = ZD_WE_FAILED;
        return -ZD_EPERM;
    }
    if (zd_webpolicy_check_fetch(&e->policy, origin, url, ZD_WP_IMAGES,
                                 zd_webpolicy_url_secure(p->url)) < 0) {
        e->stats.blocked++;
        p->last_error = -ZD_EPERM;
        p->stage = ZD_WE_FAILED;
        return -ZD_EPERM;
    }

    /* push history (never in private browsing) */
    if (!e->cfg.private_mode) {
    if (p->hist_count == 0 ||
        p->hist[p->hist_pos][0] == 0 ||
        e_len(url) >= ZD_WEBENGINE_URL) {
        /* first entry (long urls are not stored in history) */
    }
    if (e_len(url) < ZD_WEBENGINE_URL) {
        uint32_t next = p->hist_count ? p->hist_pos + 1 : 0;
        if (next >= ZD_WEBENGINE_HIST) {
            uint32_t k;
            for (k = 1; k < ZD_WEBENGINE_HIST; ++k)
                e_copy(p->hist[k - 1], ZD_WEBENGINE_URL, p->hist[k]);
            next = ZD_WEBENGINE_HIST - 1;
            if (p->hist_count > 0)
                p->hist_count--;
        }
        e_copy(p->hist[next], ZD_WEBENGINE_URL, url);
        p->hist_pos = next;
        if (p->hist_count <= next)
            p->hist_count = next + 1;
    }
    }

    e_copy(p->url, ZD_WEBENGINE_URL, url);
    p->scroll_y = 0;
    p->last_error = 0;
    e->secure_page = zd_webpolicy_url_secure(url);
    if (p->tab_id)
        zd_browser_event(&e->tabs, p->tab_id, ZD_TAB_EV_FOCUS, now_ms);

    /* fresh cache hit: no network at all */
    if (zd_webcache_probe(&e->cache, url, now_ms, &entry) ==
        ZD_WEBCACHE_FRESH) {
        uint32_t len = 0;
        const uint8_t *body = zd_webcache_body(&e->cache, entry, &len);
        if (body && len) {
            zd_memcpy(e->body, body, len);
            e->body_len = len;
            p->doc_bytes = len;
            p->stage = ZD_WE_PARSING;
            zd_webdom_reset(&e->dom);
            e->stats.cache_hits++;
            e->focused = slot;
            return 0;
        }
    }
    if (e_start_fetch(e, url, 0, now_ms) < 0) {
        p->stage = ZD_WE_FAILED;
        p->last_error = -ZD_EBUSY;
        e->stats.failures++;
        return -ZD_EBUSY;
    }
    p->stage = ZD_WE_FETCHING;
    e->focused = slot;
    return 0;
}

/* Move the focused page into PARSING with `e->body` populated. */
static void e_begin_parse(struct zd_webengine *e) {
    struct zd_webengine_page *p = e_page(e, e->focused);
    if (!p)
        return;
    p->doc_bytes = e->body_len;
    p->stage = ZD_WE_PARSING;
    zd_webdom_reset(&e->dom);
    e->stats.parse_quanta++;
}

uint32_t zd_webengine_tick(struct zd_webengine *e, uint64_t now_ms) {
    uint32_t busy = 0;

    if (!e)
        return 0;
    e->stats.ticks++;

    /* lifecycle tick for every page */
    {
        uint32_t i;
        for (i = 0; i < ZD_WEBENGINE_TABS; ++i) {
            struct zd_webengine_page *p = &e->pages[i];
            if (p->used && p->tab_id)
                zd_browser_event(&e->tabs, p->tab_id, ZD_TAB_EV_TICK,
                                 now_ms);
        }
    }

    {
        struct zd_webengine_page *p = e_page(e, e->focused);
        if (!p)
            return 0;

        if (p->stage == ZD_WE_FETCHING) {
            int r = zd_webhttp_pump(&e->http, now_ms);
            busy++;
            if (r == ZD_WEBHTTP_P_REDIRECT) {
                char next[ZD_WEBENGINE_URL];
                if (zd_webhttp_resolve_relative(
                        e->fetch_url, zd_webhttp_location(&e->http), next,
                        sizeof(next)) == 0 &&
                    zd_webhttp_redirect_allowed(
                        e->fetch_url, next, e->fetch_hops,
                        e->cfg.allow_downgrade) == 0 &&
                    e_start_fetch(e, next, e->fetch_hops + 1, now_ms) == 0) {
                    e->stats.redirects++;
                    return busy;
                }
                p->stage = ZD_WE_FAILED;
                p->last_error = -ZD_EPERM;
                e->stats.failures++;
                return busy;
            }
            if (r == ZD_WEBHTTP_P_FAILED) {
                p->stage = ZD_WE_FAILED;
                p->last_error = -ZD_EBUSY;
                e->stats.failures++;
                return busy;
            }
            if (r == ZD_WEBHTTP_P_DONE) {
                struct zd_webcache_store_req sr;
                const char *cc;
                uint32_t max_age = 0;
                uint8_t no_store = 0;

                e->body_len = e->http.sink_len;
                if (e->http.status == 304) {
                    cc = zd_webhttp_header(&e->http, "cache-control");
                    zd_webcache_parse_control(cc, &max_age, &no_store);
                    zd_webcache_revalidated(
                        &e->cache, e->fetch_url, max_age,
                        zd_webhttp_header(&e->http, "etag"),
                        zd_webhttp_header(&e->http, "last-modified"),
                        now_ms);
                    e->stats.cache_revalidations++;
                    /* serve the cached copy */
                    {
                        const struct zd_webcache_entry *entry = 0;
                        uint32_t len = 0;
                        const uint8_t *body;
                        zd_webcache_probe(&e->cache, e->fetch_url, now_ms,
                                          &entry);
                        body = entry ? zd_webcache_body(&e->cache, entry,
                                                        &len)
                                     : 0;
                        if (body && len) {
                            zd_memcpy(e->body, body, len);
                            e->body_len = len;
                        }
                    }
                    e_begin_parse(e);
                    return busy;
                }
                if (e->http.status != 200) {
                    p->stage = ZD_WE_FAILED;
                    p->last_error = -ZD_ENOENT;
                    e->stats.failures++;
                    return busy;
                }
                cc = zd_webhttp_header(&e->http, "cache-control");
                zd_webcache_parse_control(cc, &max_age, &no_store);
                zd_memset(&sr, 0, sizeof(sr));
                sr.url = e->fetch_url;
                sr.status = 200;
                sr.etag = zd_webhttp_header(&e->http, "etag");
                sr.last_modified = zd_webhttp_header(&e->http,
                                                     "last-modified");
                sr.max_age_secs = max_age;
                sr.body = (const uint8_t *)e->body;
                sr.body_len = e->body_len;
                sr.now_ms = now_ms;
                sr.no_store = no_store | e->cfg.private_mode;
                zd_webcache_store(&e->cache, &sr, 0);
                e_begin_parse(e);
            }
        }

        if (p->stage == ZD_WE_PARSING) {
            uint32_t budget = e->cfg.parse_budget
                                  ? e->cfg.parse_budget
                                  : ZD_WEBENGINE_PARSE_BUDGET;
            int r;
            busy++;
            r = zd_webdom_parse(&e->dom, e->body, e->body_len, budget);
            e->stats.parse_quanta++;
            if (r == 1) {
                struct zd_weblayout_viewport vp;
                char title[ZD_WEBENGINE_TITLE];
                vp.width = 1366 - 32;
                vp.height = 768 - 96;
                vp.base_scale = p->zoom;
                zd_weblayout_run(&e->layout, &e->dom, &vp);
                e->stats.layouts++;
                if (zd_webdom_title(&e->dom, title, sizeof(title)) == 0)
                    e_copy(p->title, ZD_WEBENGINE_TITLE, title);
                if (p->tab_id)
                    zd_browser_event(&e->tabs, p->tab_id, ZD_TAB_EV_FOCUS,
                                     now_ms);
                p->stage = ZD_WE_READY;
            } else if (r < 0) {
                p->stage = ZD_WE_FAILED;
                p->last_error = r;
                e->stats.failures++;
            }
        }
    }
    return busy;
}

int zd_webengine_back(struct zd_webengine *e, uint64_t now_ms) {
    struct zd_webengine_page *p = e_page(e, e->focused);
    if (!p || p->hist_pos == 0 || p->hist_count < 2)
        return -ZD_ESTATE;
    return zd_webengine_navigate(e, e->focused,
                                 p->hist[p->hist_pos - 1], now_ms);
}

int zd_webengine_forward(struct zd_webengine *e, uint64_t now_ms) {
    struct zd_webengine_page *p = e_page(e, e->focused);
    if (!p || p->hist_pos + 1 >= p->hist_count)
        return -ZD_ESTATE;
    return zd_webengine_navigate(e, e->focused,
                                 p->hist[p->hist_pos + 1], now_ms);
}

void zd_webengine_scroll(struct zd_webengine *e, int32_t dy) {
    struct zd_webengine_page *p = e_page(e, e->focused);
    int32_t max_scroll;
    if (!p)
        return;
    max_scroll = zd_weblayout_content_height(&e->layout) - 400;
    if (max_scroll < 0)
        max_scroll = 0;
    p->scroll_y += dy;
    if (p->scroll_y < 0)
        p->scroll_y = 0;
    if (p->scroll_y > max_scroll)
        p->scroll_y = max_scroll;
}

void zd_webengine_zoom(struct zd_webengine *e, uint8_t zoom) {
    struct zd_webengine_page *p = e_page(e, e->focused);
    struct zd_weblayout_viewport vp;
    if (!p || zoom < 1 || zoom > 4)
        return;
    p->zoom = zoom;
    vp.width = 1366 - 32;
    vp.height = 768 - 96;
    vp.base_scale = zoom;
    if (zd_weblayout_run(&e->layout, &e->dom, &vp) == 0)
        e->stats.layouts++;
}

uint32_t zd_webengine_find(struct zd_webengine *e, const char *needle) {
    if (!e)
        return 0;
    return zd_weblayout_find(&e->layout, &e->dom, needle);
}

int32_t zd_webengine_link_at(struct zd_webengine *e, int32_t x, int32_t y) {
    struct zd_webengine_page *p = e_page(e, e->focused);
    if (!p)
        return -1;
    return zd_weblayout_hit_test(&e->layout, x, y, p->scroll_y);
}

void zd_webengine_paint(struct zd_webengine *e, struct zd_bitmap *bm,
                        const struct zd_weblayout_theme *theme) {
    struct zd_webengine_page *p = e_page(e, e->focused);
    struct zd_weblayout_theme fallback;
    if (!e || !bm)
        return;
    if (!theme) {
        fallback = zd_weblayout_theme_aurora();
        theme = &fallback;
    }
    {
        struct zd_rect all;
        all.x = 0;
        all.y = 0;
        all.w = bm->width;
        all.h = bm->height;
        zd_draw_fill_rect(bm, all, theme->bg);
    }
    if (p)
        zd_weblayout_paint(&e->layout, bm, p->scroll_y, theme);
}

void zd_webengine_renderer_crash(struct zd_webengine *e, uint64_t now_ms) {
    struct zd_webengine_page *p = e_page(e, e->focused);
    if (!p)
        return;
    e->stats.crashes++;
    if (p->tab_id)
        zd_browser_event(&e->tabs, p->tab_id, ZD_TAB_EV_RENDERER_CRASH,
                         now_ms);
    p->stage = ZD_WE_FAILED;
    p->last_error = -ZD_EBUSY;
}

int zd_webengine_recover(struct zd_webengine *e, uint64_t now_ms) {
    struct zd_webengine_page *p = e_page(e, e->focused);
    if (!p)
        return -ZD_ENOENT;
    if (p->tab_id)
        zd_browser_event(&e->tabs, p->tab_id, ZD_TAB_EV_RELOAD, now_ms);
    e->stats.recoveries++;
    return zd_webengine_navigate(e, e->focused, p->url, now_ms);
}

int zd_webengine_stage(const struct zd_webengine *e, uint32_t slot) {
    const struct zd_webengine_page *p;
    if (!e || slot >= ZD_WEBENGINE_TABS || !e->pages[slot].used)
        return -ZD_ENOENT;
    p = &e->pages[slot];
    return p->stage;
}

const char *zd_webengine_title(const struct zd_webengine *e, uint32_t slot) {
    const struct zd_webengine_page *p;
    if (!e || slot >= ZD_WEBENGINE_TABS || !e->pages[slot].used)
        return "";
    p = &e->pages[slot];
    return p->title;
}

void zd_webengine_set_private(struct zd_webengine *e, uint8_t on) {
    uint32_t i, k;
    if (!e)
        return;
    e->cfg.private_mode = on ? 1 : 0;
    zd_webpolicy_set_private(&e->policy, e->cfg.private_mode);
    zd_webcache_set_disabled(&e->cache, e->cfg.private_mode);
    if (e->cfg.private_mode) {
        /* entering incognito: no traces left behind */
        for (i = 0; i < ZD_WEBENGINE_TABS; ++i) {
            struct zd_webengine_page *p = &e->pages[i];
            for (k = 0; k < ZD_WEBENGINE_HIST; ++k)
                p->hist[k][0] = 0;
            p->hist_count = 0;
            p->hist_pos = 0;
        }
    }
}
