/* Arc browser chrome + cookie manager UI.  See zchrome.h for the layout
 * contract.  Freestanding: no libc, no heap. */

#include <zeroos/desktop/zchrome.h>

/* ============================ Arc chrome ============================ */

void zd_chrome_init(struct zd_chrome *c, struct zd_rect win) {
    zd_memset(c, 0, sizeof(*c));
    c->win = win;
    c->active = 0;
    zd_chrome_layout(c);
}

int zd_chrome_add_tab(struct zd_chrome *c, const char *label) {
    uint32_t i;
    if (c->ntabs >= ZCHROME_MAX_TABS)
        return -ZD_EOVERFLOW;
    i = c->ntabs++;
    zd_memset(&c->tabs[i], 0, sizeof(c->tabs[i]));
    if (label)
        zd_str_copy(c->tabs[i].label, ZCHROME_LABEL, label);
    else
        zd_str_copy(c->tabs[i].label, ZCHROME_LABEL, "New tab");
    c->tabs[i].used = 1;
    c->active = i;
    zd_chrome_layout(c);
    return (int)i;
}

int zd_chrome_close_tab(struct zd_chrome *c, uint32_t idx) {
    uint32_t i;
    if (idx >= c->ntabs)
        return -ZD_ENOENT;
    for (i = idx; i + 1 < c->ntabs; ++i)
        c->tabs[i] = c->tabs[i + 1];
    c->ntabs--;
    zd_memset(&c->tabs[c->ntabs], 0, sizeof(c->tabs[0]));
    if (c->active > idx)
        c->active--;
    else if (c->active == idx && c->active >= c->ntabs && c->ntabs)
        c->active = c->ntabs - 1;
    zd_chrome_layout(c);
    return 0;
}

int zd_chrome_select(struct zd_chrome *c, uint32_t idx) {
    if (idx >= c->ntabs)
        return -ZD_ENOENT;
    c->active = idx;
    return 0;
}

void zd_chrome_set_security(struct zd_chrome *c, int state) {
    if (c)
        c->security = (uint8_t)(state >= 0 && state <= ZCHROME_SEC_MIXED ? state : ZCHROME_SEC_NONE);
}

void zd_chrome_set_url(struct zd_chrome *c, const char *url) {
    c->url_len = 0;
    c->cursor = 0;
    c->editing = 0;
    if (url) {
        zd_str_copy(c->url, ZCHROME_URL, url);
        c->url_len = (uint32_t)zd_str_length(c->url);
        c->cursor = c->url_len;
    }
}

int zd_chrome_omnibox_char(struct zd_chrome *c, char ch) {
    uint32_t i;
    if (c->url_len + 1 >= ZCHROME_URL)
        return -ZD_EOVERFLOW;
    c->editing = 1;
    for (i = c->url_len; i > c->cursor; --i)
        c->url[i] = c->url[i - 1];
    c->url[c->cursor++] = ch;
    c->url_len++;
    c->url[c->url_len] = 0;
    return 0;
}

int zd_chrome_omnibox_backspace(struct zd_chrome *c) {
    uint32_t i;
    if (c->cursor == 0)
        return 0;
    c->editing = 1;
    for (i = c->cursor - 1; i + 1 < c->url_len; ++i)
        c->url[i] = c->url[i + 1];
    c->cursor--;
    c->url_len--;
    c->url[c->url_len] = 0;
    return 0;
}

void zd_chrome_layout(struct zd_chrome *c) {
    uint32_t i;
    int32_t x;
    int32_t strip_y = c->win.y + 8;
    int32_t tab_w;
    int32_t avail;

    c->tab_strip.x = c->win.x + 8;
    c->tab_strip.y = strip_y;
    c->tab_strip.w = c->win.w - 16;
    c->tab_strip.h = 36;

    /* floating rounded capsules: new-tab button first (right end), tabs
     * share the remaining width */
    c->new_tab_btn.w = 36;
    c->new_tab_btn.h = 36;
    c->new_tab_btn.y = strip_y;
    c->new_tab_btn.x = c->win.x + c->win.w - 12 - 36;

    avail = c->new_tab_btn.x - (c->win.x + 12) - 8;
    tab_w = 160;
    if (c->ntabs > 0 && (int32_t)c->ntabs * 160 +
            (int32_t)(c->ntabs - 1) * 8 > avail)
        tab_w = (avail - (int32_t)(c->ntabs - 1) * 8) / (int32_t)c->ntabs;
    if (tab_w < 24)
        tab_w = 24;

    x = c->win.x + 12;
    for (i = 0; i < ZCHROME_MAX_TABS; ++i) {
        if (i < c->ntabs) {
            c->tab_rects[i].x = x;
            c->tab_rects[i].y = strip_y;
            c->tab_rects[i].w = tab_w;
            c->tab_rects[i].h = 36;
            x += tab_w + 8;
        } else {
            zd_memset(&c->tab_rects[i], 0, sizeof(c->tab_rects[i]));
        }
    }

    /* slim omnibox */
    c->omnibox.x = c->win.x + 12;
    c->omnibox.y = c->win.y + 52;
    c->omnibox.w = c->win.w - 24;
    c->omnibox.h = 32;

    /* content */
    c->content.x = c->win.x + 8;
    c->content.y = c->omnibox.y + 40;
    c->content.w = c->win.w - 16;
    c->content.h = c->win.y + c->win.h - 8 - c->content.y;
    if (c->content.h < 0)
        c->content.h = 0;
}

enum zd_chrome_hit zd_chrome_hit_test(const struct zd_chrome *c, int32_t x,
                                      int32_t y, uint32_t *out_idx) {
    uint32_t i;
    struct zd_rect r;
    r.x = x;
    r.y = y;
    r.w = 1;
    r.h = 1;
    for (i = 0; i < c->ntabs; ++i) {
        if (zd_rect_intersects(r, c->tab_rects[i])) {
            if (out_idx)
                *out_idx = i;
            return ZCHROME_HIT_TAB;
        }
    }
    if (zd_rect_intersects(r, c->new_tab_btn))
        return ZCHROME_HIT_NEW_TAB;
    if (zd_rect_intersects(r, c->omnibox))
        return ZCHROME_HIT_OMNIBOX;
    if (zd_rect_intersects(r, c->content))
        return ZCHROME_HIT_CONTENT;
    return ZCHROME_HIT_NONE;
}

void zd_chrome_paint(struct zd_chrome *c, struct zd_bitmap *bm,
                     const struct zd_theme *t) {
    uint32_t i;
    /* content surface first, then floating chrome */
    zd_paint_glass(bm, c->content, t, 12);
    for (i = 0; i < c->ntabs; ++i) {
        zd_paint_chip(bm, c->tab_rects[i], t,
                      c->tabs[i].label[0] ? c->tabs[i].label : "tab",
                      i == c->active);
    }
    /* new-tab pill */
    zd_paint_pill_button(bm, c->new_tab_btn, t, "+", 0);
    /* slim omnibox with security indicator chip */
    zd_paint_glass(bm, c->omnibox, t, 16);
    {
        int32_t text_x = c->omnibox.x + 12;
        if (c->security == ZCHROME_SEC_HTTPS ||
            c->security == ZCHROME_SEC_MIXED) {
            /* green lock chip: https pages (amber when mixed content was
             * blocked on this page) */
            const char *chip = (c->security == ZCHROME_SEC_MIXED) ? "mixed" : "https";
            uint32_t col = (c->security == ZCHROME_SEC_MIXED) ? 0x00b58105u : 0x00187347u;
            struct zd_rect r;
            r.x = c->omnibox.x + 8;
            r.y = c->omnibox.y + 8;
            r.w = 44;
            r.h = c->omnibox.h - 16;
            zd_paint_pill_button(bm, r, t, chip, 0);
            (void)col;
            text_x = c->omnibox.x + 58;
        } else if (c->security == ZCHROME_SEC_HTTP) {
            /* plain http: amber "Not secure" warning chip */
            struct zd_rect r;
            r.x = c->omnibox.x + 8;
            r.y = c->omnibox.y + 8;
            r.w = 78;
            r.h = c->omnibox.h - 16;
            zd_paint_pill_button(bm, r, t, "Not secure", 0);
            text_x = c->omnibox.x + 92;
        }
        zd_draw_text(bm, text_x, c->omnibox.y + 12,
                     c->url_len ? c->url : "Search or enter address",
                     t->text_secondary, 1);
    }
}

/* ======================== cookie manager UI ======================== */

void zd_cookiemgr_init(struct zd_cookiemgr *m, struct zd_cookiejar *j) {
    zd_memset(m, 0, sizeof(*m));
    m->jar = j;
    m->selected = -1;
}

void zd_cookiemgr_set_filter(struct zd_cookiemgr *m, const char *text) {
    if (text)
        zd_str_copy(m->filter, ZCHROME_FILTER, text);
    else
        m->filter[0] = 0;
    m->scroll = 0;
    m->selected = -1;
}

static int cookie_matches(const struct zd_cookiemgr *m,
                          const struct zd_cookie *ck) {
    if (!m->filter[0])
        return 1;
    return zd_str_contains_ci(ck->name, m->filter) ||
           zd_str_contains_ci(ck->domain, m->filter);
}

uint32_t zd_cookiemgr_rows(const struct zd_cookiemgr *m) {
    uint32_t i, n = 0;
    if (!m->jar)
        return 0;
    for (i = 0; i < ZD_COOKIE_MAX; ++i) {
        const struct zd_cookie *ck = &m->jar->cookies[i];
        if (ck->used && ck->name[0] && cookie_matches(m, ck))
            n++;
    }
    return n;
}

int zd_cookiemgr_row(const struct zd_cookiemgr *m, uint32_t i,
                     struct zd_cookie *out) {
    uint32_t k, n = 0;
    if (!m->jar || !out)
        return -ZD_EINVAL;
    for (k = 0; k < ZD_COOKIE_MAX; ++k) {
        const struct zd_cookie *ck = &m->jar->cookies[k];
        if (!ck->used || !ck->name[0] || !cookie_matches(m, ck))
            continue;
        if (n == i) {
            *out = *ck;
            return 0;
        }
        n++;
    }
    return -ZD_ENOENT;
}

int zd_cookiemgr_select(struct zd_cookiemgr *m, int32_t i) {
    if (i >= 0 && (uint32_t)i >= zd_cookiemgr_rows(m))
        return -ZD_ENOENT;
    m->selected = i;
    return 0;
}

int zd_cookiemgr_delete_selected(struct zd_cookiemgr *m) {
    struct zd_cookie ck;
    if (m->selected < 0)
        return -ZD_ENOENT;
    if (zd_cookiemgr_row(m, (uint32_t)m->selected, &ck) != 0) {
        m->selected = -1;
        return -ZD_ENOENT;
    }
    if (zd_cookiejar_delete(m->jar, ck.name, ck.domain) != 0)
        return -ZD_ENOENT;
    if ((uint32_t)m->selected >= zd_cookiemgr_rows(m))
        m->selected = (int32_t)zd_cookiemgr_rows(m) - 1;
    return 0;
}

uint32_t zd_cookiemgr_clear_all(struct zd_cookiemgr *m) {
    m->selected = -1;
    m->scroll = 0;
    return zd_cookiejar_clear(m->jar);
}

void zd_cookiemgr_paint(const struct zd_cookiemgr *m, struct zd_bitmap *bm,
                        const struct zd_theme *t, struct zd_rect r) {
    uint32_t i, n;
    char line[80];
    zd_paint_glass(bm, r, t, 12);
    zd_draw_text(bm, r.x + 12, r.y + 10, "Cookies", t->text_primary, 1);
    if (m->filter[0]) {
        zd_draw_text(bm, r.x + 12, r.y + 26, m->filter, t->text_muted, 1);
    }
    n = zd_cookiemgr_rows(m);
    for (i = 0; i < n && i < ZCHROME_ROWS; ++i) {
        struct zd_cookie ck;
        int32_t ry = r.y + 44 + (int32_t)i * 20;
        struct zd_rect row;
        if (zd_cookiemgr_row(m, i + m->scroll, &ck) != 0)
            break;
        row.x = r.x + 8;
        row.y = ry;
        row.w = r.w - 16;
        row.h = 18;
        zd_paint_chip(bm, row, t, ck.name, (int32_t)(i + m->scroll) == m->selected);
        (void)line;
    }
}
