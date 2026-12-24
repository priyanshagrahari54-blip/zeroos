/* zcss — bounded CSS subset engine for ZeroBrowser.
 *
 * Supported (the subset that actually changes how real pages look):
 *  - selectors: tag, .class, #id, tag.class, tag#id, descendant "A B",
 *    comma-separated groups
 *  - declarations: color, background / background-color, font-weight,
 *    font-size (px), text-align, display (none/block/inline),
 *    text-decoration (underline/none), margin-top (px), padding-left (px)
 *  - colours: #rgb, #rrggbb, rgb(r,g,b) and ~25 named colours
 *  - cascade: inline style > #id > .class > tag, later rules win ties;
 *    colour/font-size/font-weight/text-decoration inherit
 *
 * House rules: no heap, fixed pools, bounds-checked, freestanding C11. */
#ifndef ZEROOS_DESKTOP_ZCSS_H
#define ZEROOS_DESKTOP_ZCSS_H

#include <stdint.h>
#include <zeroos/desktop/common.h>
#include <zeroos/desktop/webdom.h>

#define ZCSS_MAX_RULES   192
#define ZCSS_MAX_DECLS   6      /* per rule */
#define ZCSS_SEL_LEN     28

enum zcss_prop {
    ZCSS_PROP_NONE = 0,
    ZCSS_PROP_COLOR,        /* color value */
    ZCSS_PROP_BG,           /* color value */
    ZCSS_PROP_BOLD,         /* 1 = bold */
    ZCSS_PROP_FONTSIZE,     /* px in ival */
    ZCSS_PROP_ALIGN,        /* 1 left, 2 center, 3 right */
    ZCSS_PROP_DISPLAY_NONE, /* 1 = hide */
    ZCSS_PROP_UNDERLINE,    /* 1 = underline, 0 = none */
    ZCSS_PROP_MARGIN_TOP,   /* px */
    ZCSS_PROP_PAD_LEFT,     /* px */
    ZCSS_PROP_DISPLAY_FLEX, /* 1 = display:flex */
    ZCSS_PROP_FLEX_DIR,     /* 0 row, 1 column */
    ZCSS_PROP_JUSTIFY,      /* 0 start, 1 center, 2 end, 3 between, 4 around */
    ZCSS_PROP_ALIGN_ITEMS,  /* 0 start, 1 center, 2 end */
    ZCSS_PROP_GAP,          /* px */
    ZCSS_PROP_FLEX_GROW,    /* grow factor */
    ZCSS_PROP_DISPLAY_GRID, /* 1 = display:grid */
    ZCSS_PROP_GRID_COLS     /* grid-template-columns: tracks in the decl */
};

#define ZCSS_GRID_MAX_COLS 8

struct zcss_decl {
    uint8_t prop;           /* enum zcss_prop */
    uint8_t pad[3];
    uint32_t color;         /* color props */
    int32_t ival;           /* numeric props */
    /* grid-template-columns track list (when prop == ZCSS_PROP_GRID_COLS) */
    int32_t grid_w[ZCSS_GRID_MAX_COLS];  /* fixed px width, -1 = fr */
    int32_t grid_fr[ZCSS_GRID_MAX_COLS]; /* fr weight (0 = fixed px) */
    uint8_t grid_n;
};

struct zcss_sel {
    uint8_t tag;            /* ZD_TAG_* or 0 = any */
    uint8_t has_id, has_cls;
    uint8_t has_psel;       /* ancestor selector present */
    char id[ZCSS_SEL_LEN];
    char cls[ZCSS_SEL_LEN];
    /* single-level descendant ancestor "A B": A part */
    uint8_t ptag;
    uint8_t phas_id, phas_cls;
    char pid[ZCSS_SEL_LEN];
    char pcls[ZCSS_SEL_LEN];
};

struct zcss_rule {
    struct zcss_sel sel;
    struct zcss_decl decls[ZCSS_MAX_DECLS];
    uint8_t ndecls;
    uint8_t pad[3];
    uint16_t order;         /* source order for tie-breaking */
};

struct zcss_sheet {
    struct zcss_rule rules[ZCSS_MAX_RULES];
    uint32_t rule_count;
    uint32_t dropped;       /* rules past the cap */
};

/* computed style of one element */
struct zcss_computed {
    uint32_t color;
    uint32_t bg;
    uint8_t has_color, has_bg;
    uint8_t bold, has_bold;
    uint8_t scale, has_scale;   /* 1..4 */
    uint8_t align, has_align;   /* 1 left, 2 center, 3 right */
    uint8_t display_none;
    uint8_t underline, has_underline;
    int32_t margin_top;
    uint8_t has_margin;
    int32_t pad_left;
    uint8_t has_pad;
    /* flexbox (subset: row/column, justify, align-items, gap) */
    uint8_t flex_display, has_flex_display;
    uint8_t flex_dir, has_flex_dir;      /* 0 row, 1 column */
    uint8_t justify, has_justify;
    uint8_t align_items, has_align_items;
    int32_t gap, has_gap;
    int32_t flex_grow, has_flex_grow;
    /* CSS grid (subset: explicit columns, auto rows, gap) */
    uint8_t grid_display, has_grid_display;
    uint8_t grid_n;
    int32_t grid_w[ZCSS_GRID_MAX_COLS];
    int32_t grid_fr[ZCSS_GRID_MAX_COLS];
};

void zcss_init(struct zcss_sheet *sh);

/* Parse a stylesheet (the contents of a <style> block).  Returns the
 * number of rules stored (cumulative).  Never fails: malformed rules
 * are skipped and counted in dropped. */
uint32_t zcss_parse_sheet(struct zcss_sheet *sh, const char *text);

/* Parse one inline style attribute ("color:red; font-weight:bold"). */
void zcss_parse_inline(const char *style_attr, struct zcss_computed *out);

/* Compute the cascaded style of DOM node `node` from `sheet` plus its
 * inline style attribute.  `inherited` may be NULL. */
void zcss_compute(const struct zcss_sheet *sh, const struct zd_webdom *dom,
                  uint16_t node, const struct zcss_computed *inherited,
                  struct zcss_computed *out);

/* Helpers (exposed for tests). */
int zcss_parse_color(const char *s, uint32_t *out); /* 0 ok, <0 unknown */
uint8_t zcss_scale_for_px(int32_t px);              /* 1..4 */

#endif /* ZEROOS_DESKTOP_ZCSS_H */
