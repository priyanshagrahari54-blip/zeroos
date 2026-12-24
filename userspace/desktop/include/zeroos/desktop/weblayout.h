/* ZBrowser layout + display list (Stage 7 browser core).
 *
 * Turns the DOM into a flat, bounded display list of style runs and
 * rectangles — the painter walks it in one pass (ZERO render-idle: a
 * static page emits no frames).  Metrics come from the 8x8 bitmap font
 * (7px advance per cell per scale) so layout cost is deterministic on
 * the G560: no floats, no heap, one linear pass over the DOM.
 *
 * Colour is semantic (roles), so the same layout paints in the Light
 * or Aurora theme — and the auto day/night switch never re-lays-out.
 */
#ifndef ZEROOS_DESKTOP_WEBLAYOUT_H
#define ZEROOS_DESKTOP_WEBLAYOUT_H

#include <stdint.h>
#include <zeroos/desktop/common.h>
#include <zeroos/desktop/webdom.h>

struct zd_bitmap;

#ifndef ZD_WEBLAYOUT_OPS
#define ZD_WEBLAYOUT_OPS      1024
#endif
#ifndef ZD_WEBLAYOUT_TEXT_CAP
#define ZD_WEBLAYOUT_TEXT_CAP 8192u
#endif
#define ZD_WEBLAYOUT_FIND_MAX 16

enum zd_weblayout_op_kind {
    ZD_WL_OP_FILL = 0,   /* solid rect (hr, quote bar, placeholder) */
    ZD_WL_OP_TEXT,       /* NUL-terminated run in the layout arena */
    ZD_WL_OP_IMAGE,      /* <img>: scaled blit from the zimgstore registry */
    ZD_WL_OP_CANVAS,     /* <canvas>: blitted from the zcanvas registry */
    ZD_WL_OP_VIDEO       /* <video>: dark box placeholder (click plays) */
};

/* semantic colour roles, mapped by the theme at paint time */
enum zd_weblayout_role {
    ZD_WL_ROLE_TEXT = 0,
    ZD_WL_ROLE_MUTED,
    ZD_WL_ROLE_LINK,
    ZD_WL_ROLE_ACCENT,
    ZD_WL_ROLE_BORDER,
    ZD_WL_ROLE_FILL
};

struct zd_weblayout_op {
    uint8_t kind;          /* enum zd_weblayout_op_kind */
    uint8_t role;          /* enum zd_weblayout_role */
    uint8_t scale;         /* font scale 1..4 */
    uint8_t underline;
    int32_t x, y, w, h;
    uint32_t text_off;     /* TEXT: offset of a NUL-terminated run */
    int32_t link;          /* owning <a> node index, or -1 */
    int32_t canvas_id;    /* CANVAS: zcanvas registry id, or -1 */
    int32_t img_id;       /* IMAGE: DOM node owning it in zimgstore, -1 */
    /* direct CSS overrides (zcss); role is used when has_color == 0 */
    uint32_t color;
    uint32_t bg;           /* FILL: background colour when has_bg */
    uint8_t has_color, has_bg, bold, align; /* align: 0 none, 2 center, 3 right */
};

struct zd_weblayout_theme {
    uint32_t bg, fg, muted, link, accent, border, fill;
};

struct zd_weblayout_viewport {
    int32_t width;         /* content width in px */
    int32_t height;        /* visible height in px */
    uint8_t base_scale;    /* zoom: 1..4 (2 = 16px body text) */
};

struct zd_weblayout {
    struct zd_weblayout_op ops[ZD_WEBLAYOUT_OPS];
    char text[ZD_WEBLAYOUT_TEXT_CAP];
    uint32_t text_len;
    uint32_t op_count;
    int32_t content_height;
    int32_t content_width;
    int32_t find_y[ZD_WEBLAYOUT_FIND_MAX];
    uint32_t find_count;
    struct {
        uint32_t runs, wraps, overflow, images, links;
    } stats;
};

struct zcss_sheet; /* zcss.h */

void zd_weblayout_init(struct zd_weblayout *lo);

/* Lay out `dom` for `vp`.  Returns 0, or -ZD_EINVAL.  Pool overflow
 * truncates the tail of the page (stats.overflow) rather than failing:
 * partial content is better than a blank tab. */
int zd_weblayout_run(struct zd_weblayout *lo, const struct zd_webdom *dom,
                     const struct zd_weblayout_viewport *vp);

/* Same, but applies a parsed CSS subset stylesheet (see zcss.h).  The
 * sheet may be NULL (identical to zd_weblayout_run).  Inline style=
 * attributes are honoured either way. */
int zd_weblayout_run_css(struct zd_weblayout *lo, const struct zd_webdom *dom,
                         const struct zd_weblayout_viewport *vp,
                         const struct zcss_sheet *css);

int32_t zd_weblayout_content_height(const struct zd_weblayout *lo);

/* Paint the display list into `bm` at vertical offset `scroll_y`,
 * clipped to `bm` bounds (the compositor clip narrows it further). */
void zd_weblayout_paint(const struct zd_weblayout *lo, struct zd_bitmap *bm,
                        int32_t scroll_y,
                        const struct zd_weblayout_theme *theme);

/* Link hit test in content coordinates (y includes scroll).  Returns
 * the owning <a> node index or -1. */
int32_t zd_weblayout_hit_test(const struct zd_weblayout *lo, int32_t x,
                              int32_t y, int32_t scroll_y);

/* Find-in-page: record up to ZD_WEBLAYOUT_FIND_MAX match rows (ys).
 * Returns the match count. */
uint32_t zd_weblayout_find(struct zd_weblayout *lo,
                           const struct zd_webdom *dom, const char *needle);

/* Theme presets (Light / Aurora dark — auto day/night pair). */
struct zd_weblayout_theme zd_weblayout_theme_light(void);
struct zd_weblayout_theme zd_weblayout_theme_aurora(void);

#endif /* ZEROOS_DESKTOP_WEBLAYOUT_H */
