/* ZBrowser layout + display list.  See weblayout.h. */
#include <zeroos/desktop/weblayout.h>
#include <zeroos/desktop/draw.h>
#include <zeroos/desktop/zcss.h>
#include <zeroos/desktop/zcanvas.h>
#include <zeroos/desktop/zimgstore.h>
#include <zeroos/desktop/zimage.h>

#define WL_RUN_MAX 256
#define WL_GAP     4
#define WL_PARA    6

struct wl_ctx {
    struct zd_weblayout *lo;
    const struct zd_webdom *dom;
    const struct zcss_sheet *css;
    int32_t max_x;             /* content right edge */
    int32_t x_left;            /* block indent */
    int32_t cursor_x;          /* end of current run on the line */
    int32_t y;                 /* baseline top of current line */
    uint8_t base_scale;
    /* current run being composed */
    char run[WL_RUN_MAX];
    uint32_t run_len;
    int32_t run_x;
    uint8_t run_scale, run_role, run_underline, run_active;
    int32_t run_link;
    uint8_t in_flex_row;
    uint8_t in_pre;
    /* inherited CSS text state */
    uint32_t run_color;
    uint8_t run_has_color, run_bold, run_align;
};

static uint32_t w_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

static int w_is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static struct zd_weblayout_op *w_op(struct wl_ctx *c) {
    struct zd_weblayout *lo = c->lo;
    struct zd_weblayout_op *op;
    if (lo->op_count >= ZD_WEBLAYOUT_OPS) {
        lo->stats.overflow++;
        return 0;
    }
    op = &lo->ops[lo->op_count++];
    op->canvas_id = -1;
    op->img_id = -1;
    op->text_off = 0;
    op->has_color = 0;
    op->has_bg = 0;
    op->bold = 0;
    op->align = 0;
    op->color = 0;
    op->bg = 0;
    op->link = -1;
    return op;
}

static int32_t w_run_width(const struct wl_ctx *c) {
    return (int32_t)c->run_len * 7 * c->run_scale;
}

/* Emit the pending run as one TEXT op; returns its width. */
static int32_t w_flush_run(struct wl_ctx *c) {
    struct zd_weblayout *lo = c->lo;
    int32_t width;
    uint32_t i;

    if (!c->run_active || !c->run_len) {
        c->run_len = 0;
        c->run_active = 0;
        return 0;
    }
    width = w_run_width(c);
    if (lo->text_len + c->run_len + 1 <= ZD_WEBLAYOUT_TEXT_CAP) {
        struct zd_weblayout_op *op = w_op(c);
        if (op) {
            for (i = 0; i < c->run_len; ++i)
                lo->text[lo->text_len + i] = c->run[i];
            lo->text[lo->text_len + c->run_len] = 0;
            op->kind = ZD_WL_OP_TEXT;
            op->role = c->run_role;
            op->scale = c->run_scale;
            op->underline = c->run_underline;
            op->x = c->run_x;
            op->y = c->y;
            op->w = width;
            op->h = 8 * c->run_scale;
            op->text_off = lo->text_len;
            op->link = c->run_link;
            op->color = c->run_color;
            op->has_color = c->run_has_color;
            op->bold = c->run_bold;
            op->align = c->run_align;
            if (c->run_align == 2) /* center */
                op->x += (c->max_x - c->x_left - width) / 2;
            else if (c->run_align == 3) /* right */
                op->x += c->max_x - c->x_left - width;
            lo->text_len += c->run_len + 1;
            lo->stats.runs++;
            if (c->run_link >= 0)
                lo->stats.links++;
        }
    } else {
        lo->stats.overflow++;
    }
    c->run_len = 0;
    c->run_active = 0;
    return width;
}

static void w_newline(struct wl_ctx *c, uint8_t scale) {
    w_flush_run(c);
    if (c->in_flex_row)
        return; /* inside a flex row, <br> does not break the row */
    c->y += 8 * scale + WL_GAP;
    c->cursor_x = c->x_left;
}

static void w_run_begin(struct wl_ctx *c, uint8_t scale, uint8_t role,
                        int32_t link, uint8_t underline) {
    if (c->run_active &&
        (c->run_scale != scale || c->run_role != role ||
         c->run_link != link || c->run_underline != underline))
        c->cursor_x = c->run_x + w_flush_run(c);
    if (!c->run_active) {
        c->run_active = 1;
        c->run_x = c->cursor_x;
        c->run_scale = scale;
        c->run_role = role;
        c->run_link = link;
        c->run_underline = underline;
        c->run_len = 0;
    }
}

static void w_word(struct wl_ctx *c, const char *word, uint32_t len,
                   uint8_t scale, uint8_t role, int32_t link,
                   uint8_t underline) {
    int32_t avail, need;

    if (!len)
        return;
    w_run_begin(c, scale, role, link, underline);
    avail = c->max_x - c->cursor_x;
    need = (int32_t)len * 7 * scale +
           (c->run_len ? 7 * scale : 0);
    if (need > avail && c->run_len) {
        w_flush_run(c);
        c->y += 8 * scale + WL_GAP;
        c->cursor_x = c->x_left;
        c->lo->stats.wraps++;
        w_run_begin(c, scale, role, link, underline);
    } else if (need > avail && !c->run_len && c->cursor_x > c->x_left) {
        w_flush_run(c);
        c->y += 8 * scale + WL_GAP;
        c->cursor_x = c->x_left;
        c->lo->stats.wraps++;
        w_run_begin(c, scale, role, link, underline);
    }
    /* copy the word (plus a separating space inside the run) */
    {
        uint32_t i;
        if (c->run_len && c->run_len + 1 < WL_RUN_MAX)
            c->run[c->run_len++] = ' ';
        for (i = 0; i < len && c->run_len + 1 < WL_RUN_MAX; ++i)
            c->run[c->run_len++] = word[i];
        if (i < len) { /* run buffer full: flush, tail continues */
            c->cursor_x = c->run_x + w_flush_run(c);
            w_run_begin(c, scale, role, link, underline);
            for (; i < len && c->run_len + 1 < WL_RUN_MAX; ++i)
                c->run[c->run_len++] = word[i];
        }
        c->cursor_x = c->run_x + w_run_width(c);
    }
}

static void w_text_words(struct wl_ctx *c, const char *s, uint32_t n,
                         uint8_t scale, uint8_t role, int32_t link,
                         uint8_t underline) {
    uint32_t i = 0;
    if (c->in_pre) {
        /* verbatim: split on newlines only, hard-wrap long lines */
        while (i < n) {
            uint32_t start = i;
            while (i < n && s[i] != '\n')
                ++i;
            {
                uint32_t j = start;
                while (j < i) {
                    uint32_t take = i - j;
                    uint32_t cap = (uint32_t)((c->max_x - c->x_left) /
                                              (7 * scale));
                    if (!cap)
                        cap = 1;
                    if (take > cap)
                        take = cap;
                    w_run_begin(c, scale, role, link, underline);
                    {
                        uint32_t k;
                        for (k = 0; k < take && c->run_len + 1 < WL_RUN_MAX;
                             ++k)
                            c->run[c->run_len++] = s[j + k];
                        c->cursor_x = c->run_x + w_run_width(c);
                    }
                    j += take;
                    if (j < i) {
                        w_flush_run(c);
                        c->y += 8 * scale + WL_GAP;
                        c->cursor_x = c->x_left;
                        w_run_begin(c, scale, role, link, underline);
                    }
                }
            }
            if (i < n && s[i] == '\n') {
                w_newline(c, scale);
                ++i;
            }
        }
        return;
    }
    while (i < n) {
        uint32_t start;
        while (i < n && w_is_ws(s[i]))
            ++i;
        start = i;
        while (i < n && !w_is_ws(s[i]))
            ++i;
        if (i > start)
            w_word(c, s + start, i - start, scale, role, link, underline);
    }
}

static int32_t w_scale_for(const struct wl_ctx *c, uint16_t tag) {
    switch (tag) {
    case ZD_TAG_H1:
        return c->base_scale + 2 <= 4 ? c->base_scale + 2 : 4;
    case ZD_TAG_H2:
        return c->base_scale + 1 <= 4 ? c->base_scale + 1 : 4;
    default:
        return c->base_scale;
    }
}

static void w_walk(struct wl_ctx *c, uint16_t node, uint8_t scale,
                   uint8_t role, int32_t link, uint8_t underline);

static void w_block_begin(struct wl_ctx *c, int32_t indent, uint8_t scale) {
    if (c->in_flex_row)
        return; /* flex children flow inline */
    w_flush_run(c);
    c->y += WL_PARA;
    c->x_left += indent;
    c->cursor_x = c->x_left;
    (void)scale;
}

static void w_block_end(struct wl_ctx *c, int32_t indent) {
    if (c->in_flex_row)
        return;
    w_flush_run(c);
    c->x_left -= indent;
    c->cursor_x = c->x_left;
    c->y += WL_PARA;
}

static void w_walk_children(struct wl_ctx *c, uint16_t node, uint8_t scale,
                            uint8_t role, int32_t link, uint8_t underline) {
    const struct zd_webdom_node *n = zd_webdom_node(c->dom, node);
    uint16_t child;
    if (!n)
        return;
    child = n->first_child;
    while (child != ZD_WEBDOM_NIL) {
        w_walk(c, child, scale, role, link, underline);
        child = zd_webdom_node(c->dom, child)->next;
    }
}

/* Flexbox row layout: children flow left-to-right with a gap, then the
 * whole row is shifted per justify-content / align-items.  Ops emitted
 * per child are moved after measuring. */
static void w_flex_row(struct wl_ctx *c, uint16_t node, uint8_t scale,
                       uint8_t role, int32_t link, uint8_t underline,
                       const struct zcss_computed *cs) {
    struct zd_weblayout *lo = c->lo;
    const struct zd_webdom_node *n = zd_webdom_node(c->dom, node);
    uint16_t child;
    int32_t y0 = c->y;
    int32_t gap = cs->has_gap ? cs->gap : 8;
    int32_t avail = c->max_x - c->x_left;
    int32_t sw[32], sh[32];
    uint32_t op0[32], op1[32];
    int32_t nchild = 0, i;
    int32_t total_w = 0, row_h = 0;

    w_flush_run(c);
    c->in_flex_row = 1;
    c->cursor_x = c->x_left;
    child = n->first_child;
    while (child != ZD_WEBDOM_NIL && nchild < 32) {
        const struct zd_webdom_node *cn = zd_webdom_node(c->dom, child);
        /* skip whitespace-only text between flex items */
        if (cn && cn->kind == ZD_WEBDOM_TEXT) {
            uint32_t tl = 0;
            const char *ts = zd_webdom_text(c->dom, cn, &tl);
            uint32_t k;
            int ws_only = 1;
            for (k = 0; k < tl; ++k)
                if (ts[k] != ' ' && ts[k] != '\t' && ts[k] != '\n' &&
                    ts[k] != '\r') {
                    ws_only = 0;
                    break;
                }
            if (ws_only) {
                child = cn->next;
                continue;
            }
        }
        {
            uint32_t o0 = lo->op_count;
            int32_t startx = c->cursor_x;
            c->y = y0;
            w_walk(c, child, scale, role, link, underline);
            w_flush_run(c);
            sw[nchild] = c->cursor_x - startx;
            if (sw[nchild] < 0)
                sw[nchild] = 0;
            {
                int32_t maxh = 0;
                uint32_t k;
                for (k = o0; k < lo->op_count; ++k) {
                    int32_t oh = (lo->ops[k].y - y0) + lo->ops[k].h;
                    if (oh > maxh)
                        maxh = oh;
                }
                sh[nchild] = maxh;
            }
            op0[nchild] = o0;
            op1[nchild] = lo->op_count;
            total_w += sw[nchild];
            if (sh[nchild] > row_h)
                row_h = sh[nchild];
            nchild++;
            c->cursor_x += gap;
        }
        child = zd_webdom_node(c->dom, child)->next;
    }
    c->in_flex_row = 0;
    if (nchild > 1)
        total_w += gap * (nchild - 1);
    if (row_h <= 0)
        row_h = 8 * scale;

    /* justify-content + align-items: shift each child's ops */
    {
        int32_t dx = 0, extra_gap = 0, acc = 0;
        int32_t justify = cs->has_justify ? cs->justify : 0;
        int32_t align_items = cs->has_align_items ? cs->align_items : 0;
        if (justify == 1)
            dx = (avail - total_w) / 2;
        else if (justify == 2)
            dx = avail - total_w;
        else if (justify == 3 && nchild > 1)
            extra_gap = (avail - total_w) / (nchild - 1);
        else if (justify == 4 && nchild > 0) {
            extra_gap = (avail - total_w) / nchild;
            dx = extra_gap / 2;
        }
        if (dx < 0)
            dx = 0;
        if (extra_gap < 0)
            extra_gap = 0;
        for (i = 0; i < nchild; ++i) {
            int32_t shift_x = dx + acc;
            int32_t shift_y = 0;
            uint32_t k;
            if (align_items == 1)
                shift_y = (row_h - sh[i]) / 2;
            else if (align_items == 2)
                shift_y = row_h - sh[i];
            for (k = op0[i]; k < op1[i]; ++k) {
                lo->ops[k].x += shift_x;
                lo->ops[k].y += shift_y;
            }
            acc += extra_gap;
        }
    }
    c->y = y0 + row_h + WL_PARA;
    c->cursor_x = c->x_left;
}

/* CSS Grid layout (subset): explicit columns, children auto-placed
 * row-major, gap honoured, row height = tallest cell. */
static void w_grid(struct wl_ctx *c, uint16_t node, uint8_t scale,
                   uint8_t role, int32_t link, uint8_t underline,
                   const struct zcss_computed *cs) {
    struct zd_weblayout *lo = c->lo;
    const struct zd_webdom_node *n = zd_webdom_node(c->dom, node);
    uint16_t child;
    int32_t ncols = cs->grid_n;
    int32_t gap = cs->has_gap ? cs->gap : 8;
    int32_t avail = c->max_x - c->x_left;
    int32_t colx[ZCSS_GRID_MAX_COLS], colw[ZCSS_GRID_MAX_COLS];
    int32_t fixed = 0, frsum = 0, i;
    int32_t y0 = c->y, row_y = y0, row_h = 0, col = 0;

    if (ncols <= 0 || ncols > ZCSS_GRID_MAX_COLS)
        ncols = 1;
    for (i = 0; i < ncols; ++i) {
        if (cs->grid_w[i] > 0) {
            colw[i] = cs->grid_w[i];
            fixed += colw[i];
        } else {
            colw[i] = 0;
            frsum += cs->grid_fr[i] > 0 ? cs->grid_fr[i] : 1;
        }
    }
    {
        int32_t free = avail - fixed - gap * (ncols - 1);
        if (free < 0)
            free = 0;
        for (i = 0; i < ncols; ++i)
            if (colw[i] == 0) {
                int32_t w = frsum > 0 ? free * (cs->grid_fr[i] > 0 ? cs->grid_fr[i] : 1) / frsum : 0;
                colw[i] = w > 0 ? w : 8;
            }
    }
    colx[0] = c->x_left;
    for (i = 1; i < ncols; ++i)
        colx[i] = colx[i - 1] + colw[i - 1] + gap;

    w_flush_run(c);
    c->in_flex_row = 1; /* reuse: block children flow inline-ish */
    child = n->first_child;
    while (child != ZD_WEBDOM_NIL) {
        const struct zd_webdom_node *cn = zd_webdom_node(c->dom, child);
        int ws_only = 0;
        if (cn && cn->kind == ZD_WEBDOM_TEXT) {
            uint32_t tl = 0, k;
            const char *ts = zd_webdom_text(c->dom, cn, &tl);
            ws_only = 1;
            for (k = 0; k < tl; ++k)
                if (ts[k] != ' ' && ts[k] != '\t' && ts[k] != '\n' && ts[k] != '\r')
                    ws_only = 0;
        }
        if (!ws_only) {
            uint32_t o0 = lo->op_count;
            int32_t maxh = 0;
            uint32_t k;
            c->y = row_y;
            c->cursor_x = colx[col];
            w_walk(c, child, scale, role, link, underline);
            w_flush_run(c);
            for (k = o0; k < lo->op_count; ++k) {
                int32_t oh = (lo->ops[k].y - row_y) + lo->ops[k].h;
                if (oh > maxh)
                    maxh = oh;
            }
            if (maxh > row_h)
                row_h = maxh;
            col++;
            if (col == ncols) {
                row_y += (row_h > 0 ? row_h : 8 * scale) + gap;
                row_h = 0;
                col = 0;
            }
        }
        child = zd_webdom_node(c->dom, child)->next;
    }
    c->in_flex_row = 0;
    c->y = row_y + (row_h > 0 ? row_h : 0) + WL_PARA;
    c->cursor_x = c->x_left;
}

static void w_walk(struct wl_ctx *c, uint16_t node, uint8_t scale,
                   uint8_t role, int32_t link, uint8_t underline) {
    const struct zd_webdom_node *n = zd_webdom_node(c->dom, node);
    struct zd_weblayout *lo = c->lo;
    struct zcss_computed cs, inh;
    uint32_t save_color = c->run_color;
    uint8_t save_has_color = c->run_has_color, save_bold = c->run_bold,
            save_align = c->run_align;
    struct zd_weblayout_op *bg_op = 0;
    int css_applied = 0;

    if (!n)
        return;
    if (n->kind == ZD_WEBDOM_TEXT) {
        uint32_t len = 0;
        const char *s = zd_webdom_text(c->dom, n, &len);
        w_text_words(c, s, len, scale, role, link, underline);
        return;
    }
    if (n->kind != ZD_WEBDOM_ELEMENT)
        return;

    /* ---- CSS subset: display, colour, weight, size, align, spacing ---- */
    inh.has_color = c->run_has_color;
    inh.color = c->run_color;
    inh.has_bold = 1;
    inh.bold = c->run_bold;
    inh.has_scale = 1;
    inh.scale = scale;
    inh.has_underline = 1;
    inh.underline = underline;
    inh.has_align = 1;
    inh.align = c->run_align;
    inh.display_none = 0;
    inh.has_bg = 0;
    inh.bg = 0;
    inh.has_margin = 0;
    inh.margin_top = 0;
    inh.has_pad = 0;
    inh.pad_left = 0;
    zcss_compute(c->css, c->dom, node, &inh, &cs);
    if (cs.display_none) {
        c->run_color = save_color;
        c->run_has_color = save_has_color;
        c->run_bold = save_bold;
        c->run_align = save_align;
        return; /* subtree hidden */
    }
    if (cs.has_color) {
        c->run_color = cs.color;
        c->run_has_color = 1;
    }
    if (cs.has_bold)
        c->run_bold = cs.bold;
    if (cs.has_scale)
        scale = cs.scale;
    if (cs.has_align)
        c->run_align = cs.align;
    if (cs.has_underline)
        underline = cs.underline;
    if (cs.has_margin && cs.margin_top > 0) {
        w_flush_run(c);
        c->y += cs.margin_top;
        c->cursor_x = c->x_left;
    }
    if (cs.has_pad && cs.pad_left > 0) {
        w_flush_run(c);
        c->x_left += cs.pad_left;
        c->cursor_x = c->x_left;
    }
    if (cs.has_bg && (n->flags & ZD_WEBDOM_F_BLOCK)) {
        /* reserve a background rect op under the subtree */
        bg_op = w_op(c);
        if (bg_op) {
            zd_memset(bg_op, 0, sizeof(*bg_op));
            bg_op->kind = ZD_WL_OP_FILL;
            bg_op->has_bg = 1;
            bg_op->bg = cs.bg;
            bg_op->link = -1;
            bg_op->y = c->y;
            bg_op->x = c->x_left;
        }
    }
    css_applied = 1;
    (void)css_applied;

    /* display:flex row container: lay children out horizontally */
    if (n->kind == ZD_WEBDOM_ELEMENT && cs.has_flex_display &&
        cs.flex_display && (!cs.has_flex_dir || cs.flex_dir == 0)) {
        w_flex_row(c, node, scale, role, link, underline, &cs);
        c->run_color = save_color;
        c->run_has_color = save_has_color;
        c->run_bold = save_bold;
        c->run_align = save_align;
        return;
    }
    /* display:grid container: explicit columns, auto rows */
    if (n->kind == ZD_WEBDOM_ELEMENT && cs.has_grid_display &&
        cs.grid_display && cs.grid_n > 0) {
        w_grid(c, node, scale, role, link, underline, &cs);
        c->run_color = save_color;
        c->run_has_color = save_has_color;
        c->run_bold = save_bold;
        c->run_align = save_align;
        return;
    }

    switch (n->tag) {
    case ZD_TAG_TITLE:
    case ZD_TAG_HEAD:
    case ZD_TAG_META:
    case ZD_TAG_LINK:
    case ZD_TAG_SCRIPT:
    case ZD_TAG_STYLE:
        break; /* never rendered (CSS state still restored below) */
    case ZD_TAG_H1:
    case ZD_TAG_H2:
    case ZD_TAG_H3:
    case ZD_TAG_H4:
    case ZD_TAG_H5:
    case ZD_TAG_H6: {
        uint8_t hs = (uint8_t)w_scale_for(c, n->tag);
        uint8_t hr = n->tag <= ZD_TAG_H2 ? ZD_WL_ROLE_ACCENT
                                         : ZD_WL_ROLE_TEXT;
        w_flush_run(c);
        c->y += WL_PARA;
        w_walk_children(c, node, hs, hr, -1, 0);
        w_flush_run(c);
        c->y += 8 * hs + WL_GAP + WL_PARA;
        c->cursor_x = c->x_left;
        break;
    }
    case ZD_TAG_P:
    case ZD_TAG_DIV:
    case ZD_TAG_SECTION:
    case ZD_TAG_ARTICLE:
    case ZD_TAG_HEADER:
    case ZD_TAG_FOOTER:
    case ZD_TAG_NAV:
    case ZD_TAG_ASIDE:
    case ZD_TAG_FORM:
    case ZD_TAG_DL:
        w_block_begin(c, 0, scale);
        w_walk_children(c, node, scale, role, link, underline);
        w_block_end(c, 0);
        break;
    case ZD_TAG_BR:
        w_newline(c, scale);
        break;
    case ZD_TAG_HR: {
        struct zd_weblayout_op *op;
        w_flush_run(c);
        c->y += WL_GAP;
        op = w_op(c);
        if (op) {
            op->kind = ZD_WL_OP_FILL;
            op->role = ZD_WL_ROLE_BORDER;
            op->x = c->x_left;
            op->y = c->y;
            op->w = c->max_x - c->x_left;
            op->h = 1;
            op->link = -1;
        }
        c->y += 1 + WL_GAP * 2;
        c->cursor_x = c->x_left;
        break;
    }
    case ZD_TAG_UL:
    case ZD_TAG_OL:
        w_block_begin(c, 0, scale);
        w_walk_children(c, node, scale, role, link, underline);
        w_block_end(c, 0);
        break;
    case ZD_TAG_LI: {
        struct zd_weblayout_op *op;
        w_flush_run(c);
        c->x_left += 16;
        c->cursor_x = c->x_left;
        /* bullet marker */
        op = w_op(c);
        if (op) {
            op->kind = ZD_WL_OP_FILL;
            op->role = ZD_WL_ROLE_ACCENT;
            op->x = c->x_left - 10;
            op->y = c->y + 3 * scale;
            op->w = 4;
            op->h = 4;
            op->link = -1;
        }
        w_walk_children(c, node, scale, role, link, underline);
        w_flush_run(c);
        c->x_left -= 16;
        c->cursor_x = c->x_left;
        c->y += 2;
        break;
    }
    case ZD_TAG_BLOCKQUOTE: {
        int32_t start_y;
        struct zd_weblayout_op *op;
        w_flush_run(c);
        start_y = c->y;
        c->x_left += 16;
        c->cursor_x = c->x_left;
        w_walk_children(c, node, scale, ZD_WL_ROLE_MUTED, link, underline);
        w_flush_run(c);
        op = w_op(c);
        if (op) {
            op->kind = ZD_WL_OP_FILL;
            op->role = ZD_WL_ROLE_ACCENT;
            op->x = c->x_left - 12;
            op->y = start_y;
            op->w = 2;
            op->h = c->y + 8 * scale - start_y;
            op->link = -1;
        }
        c->x_left -= 16;
        c->cursor_x = c->x_left;
        c->y += WL_PARA;
        break;
    }
    case ZD_TAG_PRE: {
        uint8_t save = c->in_pre;
        c->in_pre = 1;
        w_flush_run(c);
        c->y += WL_GAP;
        w_walk_children(c, node, 1, ZD_WL_ROLE_MUTED, link, underline);
        w_flush_run(c);
        c->y += 8 + WL_GAP;
        c->cursor_x = c->x_left;
        c->in_pre = save;
        break;
    }
    case ZD_TAG_A: {
        const char *href = 0;
        int32_t owner = (int32_t)node;
        if (zd_webdom_attr_get(c->dom, node, "href", &href) != 0)
            owner = link;
        w_walk_children(c, node, scale, ZD_WL_ROLE_LINK, owner, 1);
        break;
    }
    case ZD_TAG_U:
        w_walk_children(c, node, scale, role, link, 1);
        break;
    case ZD_TAG_B:
    case ZD_TAG_STRONG:
        w_walk_children(c, node, scale, ZD_WL_ROLE_TEXT, link, underline);
        break;
    case ZD_TAG_IMG: {
        const char *alt = 0, *wattr = 0, *hattr = 0;
        struct zd_weblayout_op *op;
        struct zimgstore_img *img;
        int32_t iw = 64, ih = 48;
        w_flush_run(c);
        c->cursor_x = c->x_left;
        op = w_op(c);
        img = zimgstore_get(zimgstore_by_node((int32_t)node));
        if (img) {
            iw = img->w;
            ih = img->h;
        } else {
            /* attributes give the box before decode completes */
            zd_webdom_attr_get(c->dom, node, "width", &wattr);
            zd_webdom_attr_get(c->dom, node, "height", &hattr);
            if (wattr) {
                int32_t v = 0;
                const char *p2 = wattr;
                while (*p2 >= '0' && *p2 <= '9') { v = v * 10 + (*p2 - '0'); ++p2; }
                if (v >= 1 && v <= 4096) iw = v;
            }
            if (hattr) {
                int32_t v = 0;
                const char *p2 = hattr;
                while (*p2 >= '0' && *p2 <= '9') { v = v * 10 + (*p2 - '0'); ++p2; }
                if (v >= 1 && v <= 4096) ih = v;
            }
        }
        /* clamp to the content width, keep aspect */
        {
            int32_t maxw = c->max_x - c->x_left;
            if (maxw < 16) maxw = 16;
            if (iw > maxw) {
                ih = (int32_t)((int64_t)ih * maxw / iw);
                iw = maxw;
                if (ih < 1) ih = 1;
            }
        }
        if (op) {
            op->kind = ZD_WL_OP_IMAGE;
            op->role = ZD_WL_ROLE_FILL;
            op->x = c->cursor_x;
            op->y = c->y;
            op->w = iw;
            op->h = ih;
            op->link = link;
            op->img_id = (int32_t)node;
        }
        lo->stats.images++;
        if (!img) {
            zd_webdom_attr_get(c->dom, node, "alt", &alt);
            if (alt && alt[0])
                w_text_words(c, alt, w_len(alt), scale, ZD_WL_ROLE_MUTED,
                             link, underline);
        }
        c->y += ih + WL_GAP;
        c->cursor_x = c->x_left;
        break;
    }
    case ZD_TAG_VIDEO:
    case ZD_TAG_AUDIO: {
        const char *wattr = 0, *hattr = 0;
        struct zd_weblayout_op *op;
        int32_t vw = 320, vh = 180;
        w_flush_run(c);
        c->cursor_x = c->x_left;
        if (n->tag == ZD_TAG_AUDIO) { vw = 200; vh = 28; }
        zd_webdom_attr_get(c->dom, node, "width", &wattr);
        zd_webdom_attr_get(c->dom, node, "height", &hattr);
        if (wattr) {
            int32_t v = 0;
            const char *p2 = wattr;
            while (*p2 >= '0' && *p2 <= '9') { v = v * 10 + (*p2 - '0'); ++p2; }
            if (v >= 16 && v <= 1024) vw = v;
        }
        if (hattr) {
            int32_t v = 0;
            const char *p2 = hattr;
            while (*p2 >= '0' && *p2 <= '9') { v = v * 10 + (*p2 - '0'); ++p2; }
            if (v >= 16 && v <= 768) vh = v;
        }
        op = w_op(c);
        if (op) {
            op->kind = ZD_WL_OP_VIDEO;
            op->role = ZD_WL_ROLE_FILL;
            op->x = c->cursor_x;
            op->y = c->y;
            op->w = vw;
            op->h = vh;
            op->link = link;
            op->img_id = (int32_t)node;
        }
        c->y += vh + WL_GAP;
        c->cursor_x = c->x_left;
        break;
    }
    case ZD_TAG_CANVAS: {
        const char *wattr = NULL, *hattr = NULL;
        int32_t cw = 200, chh = 100;
        struct zd_weblayout_op *op;
        w_flush_run(c);
        zd_webdom_attr_get(c->dom, node, "width", &wattr);
        zd_webdom_attr_get(c->dom, node, "height", &hattr);
        if (wattr) {
            int32_t v = 0;
            const char *p2 = wattr;
            while (*p2 >= '0' && *p2 <= '9') { v = v * 10 + (*p2 - '0'); ++p2; }
            if (v >= 16 && v <= ZCANVAS_W) cw = v;
        }
        if (hattr) {
            int32_t v = 0;
            const char *p2 = hattr;
            while (*p2 >= '0' && *p2 <= '9') { v = v * 10 + (*p2 - '0'); ++p2; }
            if (v >= 16 && v <= ZCANVAS_H) chh = v;
        }
        c->y += WL_GAP;
        op = w_op(c);
        if (op) {
            op->kind = ZD_WL_OP_CANVAS;
            op->role = ZD_WL_ROLE_FILL;
            op->x = c->x_left;
            op->y = c->y;
            op->w = cw;
            op->h = chh;
            op->link = -1;
            op->canvas_id = (int32_t)node; /* DOM node; resolved at paint */
        }
        c->y += chh + WL_GAP;
        c->cursor_x = c->x_left;
        break;
    }
    case ZD_TAG_INPUT:
    case ZD_TAG_BUTTON: {
        struct zd_weblayout_op *op;
        w_flush_run(c);
        op = w_op(c);
        if (op) {
            op->kind = ZD_WL_OP_FILL;
            op->role = ZD_WL_ROLE_FILL;
            op->x = c->cursor_x;
            op->y = c->y;
            op->w = 96;
            op->h = 8 * scale + 4;
            op->link = -1;
        }
        c->cursor_x += 96 + 4;
        break;
    }
    case ZD_TAG_SPAN:
    case ZD_TAG_I:
    case ZD_TAG_EM:
    case ZD_TAG_CODE:
    case ZD_TAG_LABEL:
    default:
        w_walk_children(c, node, scale, role, link, underline);
        break;
    }
    if (bg_op) {
        w_flush_run(c);
        bg_op->h = c->y - bg_op->y + 4;
        bg_op->w = c->max_x - bg_op->x;
        if (bg_op->w < 0)
            bg_op->w = 0;
        if (bg_op->h < 0)
            bg_op->h = 0;
    }
    if (cs.has_pad && cs.pad_left > 0) {
        w_flush_run(c);
        c->x_left -= cs.pad_left;
        c->cursor_x = c->x_left;
    }
    c->run_color = save_color;
    c->run_has_color = save_has_color;
    c->run_bold = save_bold;
    c->run_align = save_align;
}

/* ---- public API ---- */

void zd_weblayout_init(struct zd_weblayout *lo) {
    if (!lo)
        return;
    zd_memset(lo, 0, sizeof(*lo));
}

struct zd_weblayout_theme zd_weblayout_theme_light(void) {
    struct zd_weblayout_theme t;
    t.bg = 0x00f7f8fa;
    t.fg = 0x001a1d24;
    t.muted = 0x005a6270;
    t.link = 0x000b63ce;
    t.accent = 0x000b63ce;
    t.border = 0x00d8dce4;
    t.fill = 0x00e8ecf2;
    return t;
}

struct zd_weblayout_theme zd_weblayout_theme_aurora(void) {
    struct zd_weblayout_theme t;
    t.bg = 0x000b1220;
    t.fg = 0x00e8f1ff;
    t.muted = 0x008fa3bf;
    t.link = 0x0039d8ff;
    t.accent = 0x0039d8ff;
    t.border = 0x0022314a;
    t.fill = 0x0016233a;
    return t;
}

int zd_weblayout_run_css(struct zd_weblayout *lo, const struct zd_webdom *dom,
                         const struct zd_weblayout_viewport *vp,
                         const struct zcss_sheet *css) {
    struct wl_ctx c;

    if (!lo || !dom || !vp || vp->width <= 0 || vp->height <= 0)
        return -ZD_EINVAL;
    zd_memset(lo, 0, sizeof(*lo));
    zd_memset(&c, 0, sizeof(c));
    c.lo = lo;
    c.dom = dom;
    c.css = css;
    c.base_scale = vp->base_scale >= 1 && vp->base_scale <= 4 ? vp->base_scale
                                                              : 2;
    c.x_left = 8;
    c.max_x = vp->width - 8;
    c.cursor_x = c.x_left;
    c.y = 8;
    c.run_color = 0;
    c.run_has_color = 0;
    c.run_bold = 0;
    c.run_align = 0;
    {
        uint16_t root = zd_webdom_root(dom);
        const struct zd_webdom_node *rn =
            root != ZD_WEBDOM_NIL ? zd_webdom_node(dom, root) : 0;
        uint16_t child = rn ? rn->first_child : ZD_WEBDOM_NIL;
        while (child != ZD_WEBDOM_NIL) {
            w_walk(&c, child, c.base_scale, ZD_WL_ROLE_TEXT, -1, 0);
            {
                const struct zd_webdom_node *cn = zd_webdom_node(dom, child);
                child = cn ? cn->next : ZD_WEBDOM_NIL;
            }
        }
    }
    w_flush_run(&c);
    lo->content_height = c.y + 8 * c.base_scale + 16;
    lo->content_width = vp->width;
    return 0;
}

int zd_weblayout_run(struct zd_weblayout *lo, const struct zd_webdom *dom,
                     const struct zd_weblayout_viewport *vp) {
    return zd_weblayout_run_css(lo, dom, vp, 0);
}

int32_t zd_weblayout_content_height(const struct zd_weblayout *lo) {
    return lo ? lo->content_height : 0;
}

static uint32_t w_role_color(const struct zd_weblayout_theme *t,
                             uint8_t role) {
    switch (role) {
    case ZD_WL_ROLE_MUTED:
        return t->muted;
    case ZD_WL_ROLE_LINK:
        return t->link;
    case ZD_WL_ROLE_ACCENT:
        return t->accent;
    case ZD_WL_ROLE_BORDER:
        return t->border;
    case ZD_WL_ROLE_FILL:
        return t->fill;
    default:
        return t->fg;
    }
}

void zd_weblayout_paint(const struct zd_weblayout *lo, struct zd_bitmap *bm,
                        int32_t scroll_y,
                        const struct zd_weblayout_theme *theme) {
    uint32_t i;
    struct zd_weblayout_theme fallback;

    if (!lo || !bm)
        return;
    if (!theme) {
        fallback = zd_weblayout_theme_aurora();
        theme = &fallback;
    }
    for (i = 0; i < lo->op_count; ++i) {
        const struct zd_weblayout_op *op = &lo->ops[i];
        int32_t y = op->y - scroll_y;
        struct zd_rect r;
        if (y + op->h < 0 || y > bm->height)
            continue;
        if (op->kind == ZD_WL_OP_CANVAS) {
            int cid = zcanvas_by_node(op->canvas_id);
            struct zcanvas *cv = cid >= 0 ? zcanvas_get(cid) : 0;
            if (cv) {
                int32_t cx, cy;
                for (cy = 0; cy < cv->h && op->y - scroll_y + cy < bm->height;
                     ++cy) {
                    int32_t py = op->y - scroll_y + cy;
                    if (py < 0)
                        continue;
                    for (cx = 0; cx < cv->w && op->x + cx < bm->width; ++cx) {
                        int32_t px2 = op->x + cx;
                        if (px2 < 0)
                            continue;
                        bm->pixels[(size_t)py * (size_t)bm->stride_px + px2] =
                            cv->px[cy * ZCANVAS_W + cx];
                    }
                }
            } else {
                /* no context yet: draw placeholder box */
                r.x = op->x;
                r.y = y;
                r.w = op->w;
                r.h = op->h;
                zd_draw_fill_rect(bm, r, w_role_color(theme, op->role));
            }
        } else if (op->kind == ZD_WL_OP_IMAGE) {
            int iid = op->img_id >= 0 ? zimgstore_by_node(op->img_id) : -1;
            struct zimgstore_img *im = iid >= 0 ? zimgstore_get(iid) : 0;
            if (im) {
                int32_t cx, cy;
                /* scale the decoded image into the op box (nearest) */
                for (cy = 0; cy < op->h; ++cy) {
                    int32_t py = y + cy;
                    int32_t sy;
                    if (py < 0 || py >= bm->height)
                        continue;
                    sy = (int32_t)((int64_t)cy * im->h / op->h);
                    for (cx = 0; cx < op->w; ++cx) {
                        int32_t px2 = op->x + cx;
                        int32_t sx;
                        if (px2 < 0 || px2 >= bm->width)
                            continue;
                        sx = (int32_t)((int64_t)cx * im->w / op->w);
                        bm->pixels[(size_t)py * (size_t)bm->stride_px + px2] =
                            im->px[(size_t)sy * (size_t)im->w + sx];
                    }
                }
            } else {
                /* not decoded yet: placeholder box */
                r.x = op->x;
                r.y = y;
                r.w = op->w;
                r.h = op->h;
                zd_draw_fill_rect(bm, r, w_role_color(theme, op->role));
            }
        } else if (op->kind == ZD_WL_OP_VIDEO) {
            /* dark player box with a play glyph bar */
            r.x = op->x;
            r.y = y;
            r.w = op->w;
            r.h = op->h;
            zd_draw_fill_rect(bm, r, 0x101418);
            r.x = op->x + 8;
            r.y = y + op->h - 22;
            r.w = op->w > 16 ? op->w - 16 : op->w;
            r.h = 14;
            zd_draw_fill_rect(bm, r, 0x2a2f36);
            r.x = op->x + op->w / 2 - 12;
            r.y = y + op->h / 2 - 12;
            r.w = 24;
            r.h = 24;
            zd_draw_fill_rect(bm, r, 0x3d444d);
        } else if (op->kind == ZD_WL_OP_TEXT) {
            const char *s = lo->text + op->text_off;
            uint32_t col = op->has_color ? op->color
                                         : w_role_color(theme, op->role);
            zd_draw_text(bm, op->x, y, s, col, op->scale);
            if (op->bold) /* fake bold: overdraw one pixel right */
                zd_draw_text(bm, op->x + 1, y, s, col, op->scale);
            if (op->underline) {
                r.x = op->x;
                r.y = y + 8 * op->scale - 1;
                r.w = op->w;
                r.h = 1;
                zd_draw_fill_rect(bm, r, col);
            }
        } else {
            r.x = op->x;
            r.y = y;
            r.w = op->w;
            r.h = op->h;
            zd_draw_fill_rect(bm, r,
                              op->has_bg ? op->bg
                                          : w_role_color(theme, op->role));
        }
    }
}

int32_t zd_weblayout_hit_test(const struct zd_weblayout *lo, int32_t x,
                              int32_t y, int32_t scroll_y) {
    uint32_t i;
    if (!lo)
        return -1;
    y += scroll_y;
    for (i = 0; i < lo->op_count; ++i) {
        const struct zd_weblayout_op *op = &lo->ops[i];
        if (op->kind != ZD_WL_OP_TEXT || op->link < 0)
            continue;
        if (x >= op->x && x < op->x + op->w &&
            y >= op->y && y < op->y + op->h)
            return op->link;
    }
    return -1;
}

uint32_t zd_weblayout_find(struct zd_weblayout *lo,
                           const struct zd_webdom *dom, const char *needle) {
    uint32_t i, nlen;

    if (!lo || !needle)
        return 0;
    lo->find_count = 0;
    nlen = w_len(needle);
    if (!nlen)
        return 0;
    for (i = 0; i < lo->op_count && lo->find_count < ZD_WEBLAYOUT_FIND_MAX;
         ++i) {
        const struct zd_weblayout_op *op = &lo->ops[i];
        const char *s;
        uint32_t j;
        if (op->kind != ZD_WL_OP_TEXT)
            continue;
        s = lo->text + op->text_off;
        for (j = 0; s[j]; ++j) {
            uint32_t k = 0;
            while (k < nlen && s[j + k] &&
                   zd_lower_ascii(s[j + k]) == zd_lower_ascii(needle[k]))
                ++k;
            if (k == nlen) {
                uint32_t m;
                int dup = 0;
                for (m = 0; m < lo->find_count; ++m)
                    if (lo->find_y[m] == op->y)
                        dup = 1;
                if (!dup) {
                    lo->find_y[lo->find_count++] = op->y;
                }
                break;
            }
        }
    }
    (void)dom;
    return lo->find_count;
}
