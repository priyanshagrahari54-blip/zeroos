/* zcss — bounded CSS subset engine.  See zcss.h. */
#include <zeroos/desktop/zcss.h>

/* ---- tiny helpers --------------------------------------------------- */

static uint32_t z_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

static int z_is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static char z_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static void z_copy_low(char *dst, uint32_t cap, const char *src, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n && i + 1 < cap; ++i)
        dst[i] = z_lower(src[i]);
    dst[i] = 0;
}

static int z_streq_low(const char *a, const char *b) {
    while (*a && *b) {
        if (z_lower(*a) != z_lower(*b))
            return 0;
        ++a;
        ++b;
    }
    return *a == 0 && *b == 0;
}

static int z_starts_low(const char *s, const char *pfx) {
    while (*pfx) {
        if (z_lower(*s) != z_lower(*pfx))
            return 0;
        ++s;
        ++pfx;
    }
    return 1;
}

/* ---- colours -------------------------------------------------------- */

struct zcss_named {
    const char *n;
    uint32_t rgb;
};

static const struct zcss_named zcss_colors[] = {
    {"black", 0x000000},   {"white", 0xffffff},   {"red", 0xff0000},
    {"green", 0x008000},   {"blue", 0x0000ff},    {"gray", 0x808080},
    {"grey", 0x808080},    {"yellow", 0xffff00},  {"orange", 0xffa500},
    {"purple", 0x800080},  {"pink", 0xffc0cb},    {"brown", 0xa52a2a},
    {"navy", 0x000080},    {"teal", 0x008080},    {"lime", 0x00ff00},
    {"aqua", 0x00ffff},    {"cyan", 0x00ffff},    {"magenta", 0xff00ff},
    {"fuchsia", 0xff00ff}, {"silver", 0xc0c0c0},  {"maroon", 0x800000},
    {"olive", 0x808000},   {"indigo", 0x4b0082},  {"gold", 0xffd700},
    {"crimson", 0xdc143c}, {"salmon", 0xfa8072},  {"coral", 0xff7f50},
    {"darkgray", 0xa9a9a9},{"lightgray", 0xd3d3d3},{"darkgrey", 0xa9a9a9},
    {"lightgrey", 0xd3d3d3},{"rebeccapurple", 0x663399}
};

static int hexval(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

int zcss_parse_color(const char *s, uint32_t *out) {
    uint32_t i;
    if (!s || !out)
        return -1;
    while (z_is_ws(*s))
        ++s;
    if (s[0] == '#') {
        int n3 = hexval(s[1]) >= 0 && hexval(s[2]) >= 0 && hexval(s[3]) >= 0 &&
                 hexval(s[4]) < 0;
        int n6 = hexval(s[1]) >= 0 && hexval(s[2]) >= 0 && hexval(s[3]) >= 0 &&
                 hexval(s[4]) >= 0 && hexval(s[5]) >= 0 && hexval(s[6]) >= 0;
        if (n6) {
            uint32_t v = 0;
            for (i = 1; i <= 6; ++i)
                v = (v << 4) | (uint32_t)hexval(s[i]);
            *out = v;
            return 0;
        }
        if (n3) {
            int r = hexval(s[1]), g = hexval(s[2]), b = hexval(s[3]);
            *out = (uint32_t)((r * 17) << 16 | (g * 17) << 8 | (b * 17));
            return 0;
        }
        return -1;
    }
    if (z_starts_low(s, "rgb(") || z_starts_low(s, "rgba(")) {
        const char *p = s + (s[3] == 'a' ? 5 : 4);
        uint32_t vals[3] = {0, 0, 0};
        for (i = 0; i < 3; ++i) {
            uint32_t v = 0;
            while (*p && (*p < '0' || *p > '9'))
                ++p;
            if (*p < '0' || *p > '9')
                return -1;
            while (*p >= '0' && *p <= '9') {
                v = v * 10 + (uint32_t)(*p - '0');
                ++p;
            }
            vals[i] = v > 255 ? 255 : v;
        }
        *out = (vals[0] << 16) | (vals[1] << 8) | vals[2];
        return 0;
    }
    for (i = 0; i < sizeof(zcss_colors) / sizeof(zcss_colors[0]); ++i) {
        if (z_streq_low(s, zcss_colors[i].n)) {
            *out = zcss_colors[i].rgb;
            return 0;
        }
    }
    return -1;
}

uint8_t zcss_scale_for_px(int32_t px) {
    int32_t sc = (px + 4) / 8;
    if (sc < 1)
        sc = 1;
    if (sc > 4)
        sc = 4;
    return (uint8_t)sc;
}

/* ---- declaration parsing -------------------------------------------- */

static int z_parse_int(const char *s, int32_t *out) {
    int32_t v = 0, sign = 1;
    if (*s == '-') {
        sign = -1;
        ++s;
    } else if (*s == '+') {
        ++s;
    }
    if (*s < '0' || *s > '9')
        return -1;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        ++s;
    }
    *out = v * sign;
    return 0;
}

/* parse one "prop: value" into decl; returns 1 when recognized */
static int z_parse_decl(const char *prop, const char *val,
                        struct zcss_decl *d) {
    uint32_t color;
    int32_t iv;
    d->prop = ZCSS_PROP_NONE;
    d->color = 0;
    d->ival = 0;
    if (z_streq_low(prop, "color")) {
        if (zcss_parse_color(val, &color) == 0) {
            d->prop = ZCSS_PROP_COLOR;
            d->color = color;
            return 1;
        }
    } else if (z_streq_low(prop, "background-color") ||
               z_streq_low(prop, "background")) {
        if (zcss_parse_color(val, &color) == 0) {
            d->prop = ZCSS_PROP_BG;
            d->color = color;
            return 1;
        }
    } else if (z_streq_low(prop, "font-weight")) {
        if (z_streq_low(val, "bold") || z_streq_low(val, "bolder") ||
            (val[0] >= '6' && val[0] <= '9')) {
            d->prop = ZCSS_PROP_BOLD;
            d->ival = 1;
            return 1;
        }
        if (z_streq_low(val, "normal")) {
            d->prop = ZCSS_PROP_BOLD;
            d->ival = 0;
            return 1;
        }
    } else if (z_streq_low(prop, "font-size")) {
        if (z_parse_int(val, &iv) == 0 && iv > 0) {
            d->prop = ZCSS_PROP_FONTSIZE;
            d->ival = iv;
            return 1;
        }
        if (z_streq_low(val, "small")) {
            d->prop = ZCSS_PROP_FONTSIZE;
            d->ival = 13;
            return 1;
        }
        if (z_streq_low(val, "medium")) {
            d->prop = ZCSS_PROP_FONTSIZE;
            d->ival = 16;
            return 1;
        }
        if (z_streq_low(val, "large")) {
            d->prop = ZCSS_PROP_FONTSIZE;
            d->ival = 18;
            return 1;
        }
        if (z_streq_low(val, "x-large")) {
            d->prop = ZCSS_PROP_FONTSIZE;
            d->ival = 24;
            return 1;
        }
    } else if (z_streq_low(prop, "text-align")) {
        if (z_streq_low(val, "left")) {
            d->prop = ZCSS_PROP_ALIGN;
            d->ival = 1;
            return 1;
        }
        if (z_streq_low(val, "center")) {
            d->prop = ZCSS_PROP_ALIGN;
            d->ival = 2;
            return 1;
        }
        if (z_streq_low(val, "right")) {
            d->prop = ZCSS_PROP_ALIGN;
            d->ival = 3;
            return 1;
        }
    } else if (z_streq_low(prop, "display")) {
        if (z_streq_low(val, "none")) {
            d->prop = ZCSS_PROP_DISPLAY_NONE;
            d->ival = 1;
            return 1;
        }
        if (z_streq_low(val, "block") || z_streq_low(val, "inline")) {
            d->prop = ZCSS_PROP_DISPLAY_NONE;
            d->ival = 0;
            return 1;
        }
        if (z_streq_low(val, "flex") || z_streq_low(val, "inline-flex")) {
            d->prop = ZCSS_PROP_DISPLAY_FLEX;
            d->ival = 1;
            return 1;
        }
        if (z_streq_low(val, "grid") || z_streq_low(val, "inline-grid")) {
            d->prop = ZCSS_PROP_DISPLAY_GRID;
            d->ival = 1;
            return 1;
        }
    } else if (z_streq_low(prop, "text-decoration") ||
               z_streq_low(prop, "text-decoration-line")) {
        if (z_starts_low(val, "underline")) {
            d->prop = ZCSS_PROP_UNDERLINE;
            d->ival = 1;
            return 1;
        }
        if (z_streq_low(val, "none")) {
            d->prop = ZCSS_PROP_UNDERLINE;
            d->ival = 0;
            return 1;
        }
    } else if (z_streq_low(prop, "margin-top")) {
        if (z_parse_int(val, &iv) == 0 && iv >= 0) {
            d->prop = ZCSS_PROP_MARGIN_TOP;
            d->ival = iv > 200 ? 200 : iv;
            return 1;
        }
    } else if (z_streq_low(prop, "padding-left")) {
        if (z_parse_int(val, &iv) == 0 && iv >= 0) {
            d->prop = ZCSS_PROP_PAD_LEFT;
            d->ival = iv > 200 ? 200 : iv;
            return 1;
        }
    } else if (z_streq_low(prop, "display")) {
        /* handled above; unreachable but keep structure */
    } else if (z_streq_low(prop, "grid-template-columns") ||
               z_streq_low(prop, "grid-auto-columns")) {
        /* parse a track list: "100px 200px", "1fr 2fr", "repeat(3, 1fr)",
         * "auto auto" — up to ZCSS_GRID_MAX_COLS tracks */
        const char *v = val;
        int32_t ws[ZCSS_GRID_MAX_COLS], frs[ZCSS_GRID_MAX_COLS];
        int n = 0, i;
        while (*v == ' ')
            ++v;
        if (z_starts_low(v, "repeat(")) {
            /* repeat(N, X) */
            int32_t cnt = 0;
            const char *p2 = v + 7;
            while (*p2 == ' ')
                ++p2;
            while (*p2 >= '0' && *p2 <= '9') {
                cnt = cnt * 10 + (*p2 - '0');
                ++p2;
            }
            while (*p2 == ' ')
                ++p2;
            if (*p2 == ',')
                ++p2;
            while (*p2 == ' ')
                ++p2;
            if (cnt > ZCSS_GRID_MAX_COLS)
                cnt = ZCSS_GRID_MAX_COLS;
            for (i = 0; i < cnt; ++i) {
                if (z_starts_low(p2, "1fr") == 0 || z_starts_low(p2, "auto") == 0) {
                    ws[i] = -1;
                    frs[i] = 1;
                } else {
                    int32_t px = 0;
                    const char *p3 = p2;
                    while (*p3 >= '0' && *p3 <= '9') { px = px * 10 + (*p3 - '0'); ++p3; }
                    ws[i] = px > 0 ? px : 100;
                    frs[i] = 0;
                }
                n++;
            }
        } else {
            while (*v && n < ZCSS_GRID_MAX_COLS) {
                int32_t px = 0;
                const char *st = v;
                while (*v && *v != ' ')
                    ++v;
                /* token [st, v) */
                if ((v - st >= 3 && st[0] == 'a' && st[1] == 'u' && st[2] == 't' &&
                     st[3] == 'o') ||
                    (v - st >= 3 && st[0] == '1' && st[1] == 'f' && st[2] == 'r')) {
                    ws[n] = -1;
                    frs[n] = 1;
                } else if (v - st >= 2 && st[0] == 'f' && st[1] == 'r') {
                    ws[n] = -1;
                    frs[n] = 1;
                } else if (v - st >= 3 && (st[v - st - 3] == 'f' &&
                                          st[v - st - 2] == 'r')) {
                    /* Nfr */
                    int32_t f = 0;
                    const char *p3 = st;
                    while (*p3 >= '0' && *p3 <= '9') { f = f * 10 + (*p3 - '0'); ++p3; }
                    ws[n] = -1;
                    frs[n] = f > 0 ? f : 1;
                } else {
                    const char *p3 = st;
                    while (*p3 >= '0' && *p3 <= '9') { px = px * 10 + (*p3 - '0'); ++p3; }
                    if (px > 0) {
                        ws[n] = px;
                        frs[n] = 0;
                    } else {
                        ws[n] = -1;
                        frs[n] = 1; /* unknown track -> flexible */
                    }
                }
                n++;
                while (*v == ' ')
                    ++v;
            }
        }
        if (n > 0) {
            d->prop = ZCSS_PROP_GRID_COLS;
            d->ival = n;
            d->grid_n = (uint8_t)n;
            for (i = 0; i < n; ++i) {
                d->grid_w[i] = ws[i];
                d->grid_fr[i] = frs[i];
            }
            return 1;
        }
    } else if (z_streq_low(prop, "flex-direction")) {
        if (z_streq_low(val, "column") || z_streq_low(val, "column-reverse")) {
            d->prop = ZCSS_PROP_FLEX_DIR;
            d->ival = 1;
            return 1;
        }
        if (z_streq_low(val, "row") || z_streq_low(val, "row-reverse")) {
            d->prop = ZCSS_PROP_FLEX_DIR;
            d->ival = 0;
            return 1;
        }
    } else if (z_streq_low(prop, "justify-content")) {
        if (z_streq_low(val, "center")) {
            d->prop = ZCSS_PROP_JUSTIFY;
            d->ival = 1;
            return 1;
        }
        if (z_streq_low(val, "flex-end") || z_streq_low(val, "right")) {
            d->prop = ZCSS_PROP_JUSTIFY;
            d->ival = 2;
            return 1;
        }
        if (z_streq_low(val, "space-between")) {
            d->prop = ZCSS_PROP_JUSTIFY;
            d->ival = 3;
            return 1;
        }
        if (z_streq_low(val, "space-around")) {
            d->prop = ZCSS_PROP_JUSTIFY;
            d->ival = 4;
            return 1;
        }
        if (z_streq_low(val, "flex-start") || z_streq_low(val, "left")) {
            d->prop = ZCSS_PROP_JUSTIFY;
            d->ival = 0;
            return 1;
        }
    } else if (z_streq_low(prop, "align-items")) {
        if (z_streq_low(val, "center")) {
            d->prop = ZCSS_PROP_ALIGN_ITEMS;
            d->ival = 1;
            return 1;
        }
        if (z_streq_low(val, "flex-end")) {
            d->prop = ZCSS_PROP_ALIGN_ITEMS;
            d->ival = 2;
            return 1;
        }
        if (z_streq_low(val, "flex-start") || z_streq_low(val, "stretch")) {
            d->prop = ZCSS_PROP_ALIGN_ITEMS;
            d->ival = 0;
            return 1;
        }
    } else if (z_streq_low(prop, "gap") || z_streq_low(prop, "column-gap")) {
        if (z_parse_int(val, &iv) == 0 && iv >= 0) {
            d->prop = ZCSS_PROP_GAP;
            d->ival = iv > 200 ? 200 : iv;
            return 1;
        }
    } else if (z_streq_low(prop, "flex-grow")) {
        if (z_parse_int(val, &iv) == 0 && iv >= 0) {
            d->prop = ZCSS_PROP_FLEX_GROW;
            d->ival = iv > 8 ? 8 : iv;
            return 1;
        }
    } else if (z_streq_low(prop, "flex")) {
        if (z_parse_int(val, &iv) == 0 && iv >= 0) {
            d->prop = ZCSS_PROP_FLEX_GROW;
            d->ival = iv > 8 ? 8 : iv;
            return 1;
        }
    }
    return 0;
}

/* Parse a declaration list ("a:b; c:d") applying each into decls[].
 * Returns count. */
static uint32_t z_parse_decls(const char *text, uint32_t len,
                              struct zcss_decl *decls, uint32_t max) {
    uint32_t n = 0, i = 0;
    while (i < len && n < max) {
        /* skip ws/semicolons */
        while (i < len && (z_is_ws(text[i]) || text[i] == ';'))
            ++i;
        if (i >= len)
            break;
        /* property name */
        {
            char prop[32];
            uint32_t pn = 0;
            while (i < len && text[i] != ':' && pn + 1 < sizeof(prop))
                prop[pn++] = text[i++];
            prop[pn] = 0;
            if (i >= len || text[i] != ':')
                break;
            ++i;
            while (i < len && z_is_ws(text[i]))
                ++i;
            {
                char val[64];
                uint32_t vn = 0;
                while (i < len && text[i] != ';' && vn + 1 < sizeof(val))
                    val[vn++] = text[i++];
                val[vn] = 0;
                /* trim trailing ws */
                while (vn && z_is_ws(val[vn - 1]))
                    val[--vn] = 0;
                if (z_parse_decl(prop, val, &decls[n]))
                    ++n;
            }
        }
    }
    return n;
}

/* ---- selector parsing ----------------------------------------------- */

static uint8_t z_tag_of(const char *s, uint32_t n) {
    static const char *const names[] = {
        "html", "head", "body", "title", "h1", "h2", "h3", "h4", "h5", "h6",
        "p", "div", "span", "a", "ul", "ol", "li", "img", "br", "hr", "b",
        "strong", "i", "em", "u", "code", "pre", "blockquote", "nav",
        "header", "footer", "section", "article", "aside", "form", "input",
        "button", "label", "dl", "dt", "dd", "script", "style", "meta",
        "link"};
    uint32_t i;
    char low[16];
    if (n >= sizeof(low))
        return ZD_TAG_UNKNOWN;
    z_copy_low(low, sizeof(low), s, n);
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (z_streq_low(low, names[i]))
            return (uint8_t)(i + 1); /* names[0] == ZD_TAG_HTML == 1 */
    }
    return ZD_TAG_UNKNOWN;
}

/* parse a simple compound selector ("div.foo#bar") into sel fields.
 * Returns 0 ok. */
static int z_parse_simple(const char *s, uint32_t n, struct zcss_sel *sel,
                          int parent) {
    uint32_t i = 0;
    uint8_t tag = 0, has_id = 0, has_cls = 0;
    char id[ZCSS_SEL_LEN], cls[ZCSS_SEL_LEN];
    if (n == 0)
        return -1;
    if (s[0] != '.' && s[0] != '#') {
        uint32_t start = i;
        while (i < n && s[i] != '.' && s[i] != '#')
            ++i;
        tag = z_tag_of(s + start, i - start);
        if (tag == ZD_TAG_UNKNOWN && !(i - start == 1 && s[start] == '*'))
            return -1;
    }
    while (i < n) {
        char kind = s[i];
        uint32_t start, ln;
        if (kind != '.' && kind != '#')
            return -1;
        ++i;
        start = i;
        while (i < n && s[i] != '.' && s[i] != '#')
            ++i;
        ln = i - start;
        if (ln == 0 || ln >= ZCSS_SEL_LEN)
            return -1;
        if (kind == '#') {
            if (has_id)
                return -1;
            z_copy_low(id, sizeof(id), s + start, ln);
            has_id = 1;
        } else {
            if (has_cls)
                return -1; /* one class per compound in this subset */
            z_copy_low(cls, sizeof(cls), s + start, ln);
            has_cls = 1;
        }
    }
    if (parent) {
        sel->ptag = tag;
        sel->phas_id = has_id;
        sel->phas_cls = has_cls;
        if (has_id) {
            uint32_t q = 0;
            while (id[q]) { sel->pid[q] = id[q]; ++q; }
            sel->pid[q] = 0;
        }
        if (has_cls) {
            uint32_t q = 0;
            while (cls[q]) { sel->pcls[q] = cls[q]; ++q; }
            sel->pcls[q] = 0;
        }
        sel->has_psel = 1;
    } else {
        sel->tag = tag;
        sel->has_id = has_id;
        sel->has_cls = has_cls;
        if (has_id) {
            uint32_t q = 0;
            while (id[q]) { sel->id[q] = id[q]; ++q; }
            sel->id[q] = 0;
        }
        if (has_cls) {
            uint32_t q = 0;
            while (cls[q]) { sel->cls[q] = cls[q]; ++q; }
            sel->cls[q] = 0;
        }
    }
    return 0;
}

/* parse a full selector list ("h1, .note") -> up to 4 sels; returns count */
static uint32_t z_parse_selector(const char *s, uint32_t n,
                                 struct zcss_sel *sels, uint32_t max) {
    uint32_t count = 0, i = 0;
    while (i < n && count < max) {
        uint32_t start, end;
        while (i < n && z_is_ws(s[i]))
            ++i;
        start = i;
        while (i < n && s[i] != ',')
            ++i;
        end = i;
        if (i < n && s[i] == ',')
            ++i;
        /* trim */
        while (end > start && z_is_ws(s[end - 1]))
            --end;
        if (end > start) {
            /* split on the LAST space for descendant selectors */
            uint32_t sp = end, k;
            struct zcss_sel sel;
            uint8_t any_space = 0;
            zd_memset(&sel, 0, sizeof(sel));
            for (k = start; k < end; ++k)
                if (s[k] == ' ' || s[k] == '\t')
                    any_space = 1;
            if (any_space) {
                k = end;
                while (k > start && s[k - 1] != ' ' && s[k - 1] != '\t')
                    --k;
                sp = k;
                while (sp > start && z_is_ws(s[sp - 1]))
                    --sp;
                if (sp > start &&
                    z_parse_simple(s + start, sp - start, &sel, 1) == 0) {
                    uint32_t ms = k;
                    while (ms < end && z_is_ws(s[ms]))
                        ++ms;
                    if (ms < end &&
                        z_parse_simple(s + ms, end - ms, &sel, 0) == 0) {
                        sels[count++] = sel;
                        continue;
                    }
                }
                /* fall through: try whole as simple (no descendant) */
            }
            if (z_parse_simple(s + start, end - start, &sel, 0) == 0)
                sels[count++] = sel;
        }
    }
    return count;
}

/* ---- stylesheet parsing --------------------------------------------- */

void zcss_init(struct zcss_sheet *sh) {
    if (!sh)
        return;
    zd_memset(sh, 0, sizeof(*sh));
}

uint32_t zcss_parse_sheet(struct zcss_sheet *sh, const char *text) {
    uint32_t len, i = 0;
    if (!sh || !text)
        return sh ? sh->rule_count : 0;
    len = z_len(text);
    while (i < len) {
        /* skip whitespace and comments */
        if (z_is_ws(text[i])) {
            ++i;
            continue;
        }
        if (text[i] == '/' && i + 1 < len && text[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(text[i] == '*' && text[i + 1] == '/'))
                ++i;
            i += 2;
            continue;
        }
        /* at-rules (@media etc.): skip block */
        if (text[i] == '@') {
            int depth = 0;
            while (i < len && text[i] != '{' && text[i] != ';')
                ++i;
            if (i < len && text[i] == ';') {
                ++i;
                continue;
            }
            while (i < len) {
                if (text[i] == '{')
                    ++depth;
                else if (text[i] == '}') {
                    --depth;
                    if (depth <= 0) {
                        ++i;
                        break;
                    }
                }
                ++i;
            }
            continue;
        }
        /* selector up to '{' */
        {
            uint32_t sstart = i;
            uint32_t dstart, dend;
            struct zcss_sel sels[4];
            uint32_t ns, k;
            while (i < len && text[i] != '{')
                ++i;
            if (i >= len)
                break;
            ns = z_parse_selector(text + sstart, i - sstart, sels, 4);
            ++i; /* past '{' */
            dstart = i;
            {
                int depth = 1;
                while (i < len && depth > 0) {
                    if (text[i] == '{')
                        ++depth;
                    else if (text[i] == '}')
                        --depth;
                    if (depth > 0)
                        ++i;
                }
            }
            dend = i;
            if (i < len)
                ++i; /* past '}' */
            if (ns == 0) {
                sh->dropped++;
                continue;
            }
            for (k = 0; k < ns; ++k) {
                struct zcss_decl decls[ZCSS_MAX_DECLS];
                uint32_t nd = z_parse_decls(text + dstart, dend - dstart,
                                            decls, ZCSS_MAX_DECLS);
                if (sh->rule_count >= ZCSS_MAX_RULES) {
                    sh->dropped++;
                    continue;
                }
                if (nd > 0) {
                    struct zcss_rule *r = &sh->rules[sh->rule_count++];
                    uint32_t q;
                    zd_memset(r, 0, sizeof(*r));
                    r->sel = sels[k];
                    r->ndecls = (uint8_t)nd;
                    r->order = (uint16_t)sh->rule_count;
                    for (q = 0; q < nd; ++q)
                        r->decls[q] = decls[q];
                } else {
                    sh->dropped++;
                }
            }
        }
    }
    return sh->rule_count;
}

/* ---- inline style ---------------------------------------------------- */

void zcss_parse_inline(const char *style_attr, struct zcss_computed *out) {
    struct zcss_decl decls[ZCSS_MAX_DECLS];
    uint32_t n, i;
    if (!out || !style_attr)
        return;
    n = z_parse_decls(style_attr, z_len(style_attr), decls, ZCSS_MAX_DECLS);
    for (i = 0; i < n; ++i) {
        struct zcss_decl *d = &decls[i];
        switch (d->prop) {
        case ZCSS_PROP_COLOR:
            out->color = d->color;
            out->has_color = 1;
            break;
        case ZCSS_PROP_BG:
            out->bg = d->color;
            out->has_bg = 1;
            break;
        case ZCSS_PROP_BOLD:
            out->bold = (uint8_t)(d->ival ? 1 : 0);
            out->has_bold = 1;
            break;
        case ZCSS_PROP_FONTSIZE:
            out->scale = zcss_scale_for_px(d->ival);
            out->has_scale = 1;
            break;
        case ZCSS_PROP_ALIGN:
            out->align = (uint8_t)d->ival;
            out->has_align = 1;
            break;
        case ZCSS_PROP_DISPLAY_NONE:
            out->display_none = (uint8_t)(d->ival ? 1 : 0);
            break;
        case ZCSS_PROP_UNDERLINE:
            out->underline = (uint8_t)(d->ival ? 1 : 0);
            out->has_underline = 1;
            break;
        case ZCSS_PROP_MARGIN_TOP:
            out->margin_top = d->ival;
            out->has_margin = 1;
            break;
        case ZCSS_PROP_PAD_LEFT:
            out->pad_left = d->ival;
            out->has_pad = 1;
            break;
        case ZCSS_PROP_DISPLAY_FLEX:
            out->flex_display = (uint8_t)d->ival;
            out->has_flex_display = 1;
            break;
        case ZCSS_PROP_FLEX_DIR:
            out->flex_dir = (uint8_t)d->ival;
            out->has_flex_dir = 1;
            break;
        case ZCSS_PROP_JUSTIFY:
            out->justify = (uint8_t)d->ival;
            out->has_justify = 1;
            break;
        case ZCSS_PROP_ALIGN_ITEMS:
            out->align_items = (uint8_t)d->ival;
            out->has_align_items = 1;
            break;
        case ZCSS_PROP_GAP:
            out->gap = d->ival;
            out->has_gap = 1;
            break;
        case ZCSS_PROP_FLEX_GROW:
            out->flex_grow = d->ival;
            out->has_flex_grow = 1;
            break;
        case ZCSS_PROP_DISPLAY_GRID:
            out->grid_display = (uint8_t)d->ival;
            out->has_grid_display = 1;
            break;
        case ZCSS_PROP_GRID_COLS:
            out->grid_n = d->grid_n;
            {
                int gi;
                for (gi = 0; gi < d->grid_n && gi < ZCSS_GRID_MAX_COLS; ++gi) {
                    out->grid_w[gi] = d->grid_w[gi];
                    out->grid_fr[gi] = d->grid_fr[gi];
                }
            }
            break;
        default:
            break;
        }
    }
}

/* ---- matching + cascade ---------------------------------------------- */

static int z_attr_eq_low(const struct zd_webdom *dom, uint16_t node,
                         const char *attr, const char *want) {
    const char *v = NULL;
    if (zd_webdom_attr_get(dom, node, attr, &v) != 0 || !v)
        return 0;
    return z_streq_low(v, want);
}

static int z_has_class(const struct zd_webdom *dom, uint16_t node,
                       const char *cls) {
    const char *v = NULL;
    const char *p;
    if (zd_webdom_attr_get(dom, node, "class", &v) != 0 || !v)
        return 0;
    p = v;
    while (*p) {
        const char *start, *end;
        while (*p && z_is_ws(*p))
            ++p;
        start = p;
        while (*p && !z_is_ws(*p))
            ++p;
        end = p;
        if ((uint32_t)(end - start) == z_len(cls)) {
            uint32_t i, match = 1;
            for (i = 0; i < (uint32_t)(end - start); ++i)
                if (z_lower(start[i]) != z_lower(cls[i])) {
                    match = 0;
                    break;
                }
            if (match)
                return 1;
        }
    }
    return 0;
}

static int z_match_simple(const struct zcss_sel *sel,
                          const struct zd_webdom *dom, uint16_t node) {
    const struct zd_webdom_node *n = zd_webdom_node(dom, node);
    if (!n || n->kind != ZD_WEBDOM_ELEMENT)
        return 0;
    if (sel->tag && n->tag != sel->tag)
        return 0;
    if (sel->has_id && !z_attr_eq_low(dom, node, "id", sel->id))
        return 0;
    if (sel->has_cls && !z_has_class(dom, node, sel->cls))
        return 0;
    return 1;
}

static int z_match_anc(const struct zcss_sel *sel,
                       const struct zd_webdom *dom, uint16_t node) {
    const struct zd_webdom_node *n = zd_webdom_node(dom, node);
    int guard = 0;
    if (!n || !sel->has_psel)
        return 1;
    {
        uint16_t p = n->parent;
        while (p != ZD_WEBDOM_NIL && guard++ < 16) {
            const struct zd_webdom_node *pn = zd_webdom_node(dom, p);
            if (!pn)
                break;
            if (pn->kind == ZD_WEBDOM_ELEMENT) {
                int ok = 1;
                if (sel->ptag && pn->tag != sel->ptag)
                    ok = 0;
                if (ok && sel->phas_id && !z_attr_eq_low(dom, p, "id", sel->pid))
                    ok = 0;
                if (ok && sel->phas_cls && !z_has_class(dom, p, sel->pcls))
                    ok = 0;
                if (ok)
                    return 1;
            }
            p = pn->parent;
        }
    }
    return 0;
}

static int z_match(const struct zcss_sel *sel, const struct zd_webdom *dom,
                   uint16_t node) {
    return z_match_simple(sel, dom, node) && z_match_anc(sel, dom, node);
}

/* specificity: inline=10000, id=100, class=10, tag=1 (+ancestor parts) */
static uint32_t z_spec(const struct zcss_sel *sel, int inline_style) {
    uint32_t sp = 0;
    if (inline_style)
        return 10000;
    if (sel->tag)
        sp += 1;
    if (sel->has_cls)
        sp += 10;
    if (sel->has_id)
        sp += 100;
    if (sel->has_psel) {
        if (sel->ptag)
            sp += 1;
        if (sel->phas_cls)
            sp += 10;
        if (sel->phas_id)
            sp += 100;
    }
    return sp;
}

void zcss_compute(const struct zcss_sheet *sh, const struct zd_webdom *dom,
                  uint16_t node, const struct zcss_computed *inherited,
                  struct zcss_computed *out) {
    uint32_t i;
    /* best (specificity, order) per property */
    uint32_t best_color = 0, best_bg = 0, best_bold = 0, best_scale = 0,
             best_align = 0, best_disp = 0, best_ul = 0, best_mt = 0,
             best_pl = 0;
    const char *inline_attr = NULL;
    int has_inline = 0;

    if (!out)
        return;
    zd_memset(out, 0, sizeof(*out));
    if (inherited) {
        /* inheritable properties */
        if (inherited->has_color) {
            out->color = inherited->color;
            out->has_color = 1;
        }
        if (inherited->has_bold) {
            out->bold = inherited->bold;
            out->has_bold = 1;
        }
        if (inherited->has_scale) {
            out->scale = inherited->scale;
            out->has_scale = 1;
        }
        if (inherited->has_underline) {
            out->underline = inherited->underline;
            out->has_underline = 1;
        }
    }
    if (!sh || !dom)
        return;
    if (zd_webdom_attr_get(dom, node, "style", &inline_attr) == 0 &&
        inline_attr && inline_attr[0])
        has_inline = 1;

    for (i = 0; i < sh->rule_count; ++i) {
        const struct zcss_rule *r = &sh->rules[i];
        uint32_t sp, q;
        if (!z_match(&r->sel, dom, node))
            continue;
        sp = z_spec(&r->sel, 0) * 1000u + r->order;
        for (q = 0; q < r->ndecls; ++q) {
            const struct zcss_decl *d = &r->decls[q];
            switch (d->prop) {
            case ZCSS_PROP_COLOR:
                if (sp >= best_color) { best_color = sp; out->color = d->color; out->has_color = 1; }
                break;
            case ZCSS_PROP_BG:
                if (sp >= best_bg) { best_bg = sp; out->bg = d->color; out->has_bg = 1; }
                break;
            case ZCSS_PROP_BOLD:
                if (sp >= best_bold) { best_bold = sp; out->bold = (uint8_t)(d->ival ? 1 : 0); out->has_bold = 1; }
                break;
            case ZCSS_PROP_FONTSIZE:
                if (sp >= best_scale) { best_scale = sp; out->scale = zcss_scale_for_px(d->ival); out->has_scale = 1; }
                break;
            case ZCSS_PROP_ALIGN:
                if (sp >= best_align) { best_align = sp; out->align = (uint8_t)d->ival; out->has_align = 1; }
                break;
            case ZCSS_PROP_DISPLAY_NONE:
                if (sp >= best_disp) { best_disp = sp; out->display_none = (uint8_t)(d->ival ? 1 : 0); }
                break;
            case ZCSS_PROP_UNDERLINE:
                if (sp >= best_ul) { best_ul = sp; out->underline = (uint8_t)d->ival; out->has_underline = 1; }
                break;
            case ZCSS_PROP_MARGIN_TOP:
                if (sp >= best_mt) { best_mt = sp; out->margin_top = d->ival; out->has_margin = 1; }
                break;
            case ZCSS_PROP_PAD_LEFT:
                if (sp >= best_pl) { best_pl = sp; out->pad_left = d->ival; out->has_pad = 1; }
                break;
            case ZCSS_PROP_DISPLAY_FLEX:
                if (sp >= best_disp) { best_disp = sp; out->flex_display = (uint8_t)d->ival; out->has_flex_display = 1; }
                break;
            case ZCSS_PROP_FLEX_DIR:
                out->flex_dir = (uint8_t)d->ival; out->has_flex_dir = 1;
                break;
            case ZCSS_PROP_JUSTIFY:
                out->justify = (uint8_t)d->ival; out->has_justify = 1;
                break;
            case ZCSS_PROP_ALIGN_ITEMS:
                out->align_items = (uint8_t)d->ival; out->has_align_items = 1;
                break;
            case ZCSS_PROP_GAP:
                out->gap = d->ival; out->has_gap = 1;
                break;
            case ZCSS_PROP_FLEX_GROW:
                out->flex_grow = d->ival; out->has_flex_grow = 1;
                break;
            case ZCSS_PROP_DISPLAY_GRID:
                if (sp >= best_disp) { best_disp = sp; out->grid_display = (uint8_t)d->ival; out->has_grid_display = 1; }
                break;
            case ZCSS_PROP_GRID_COLS:
                out->grid_n = d->grid_n;
                {
                    int gi;
                    for (gi = 0; gi < d->grid_n && gi < ZCSS_GRID_MAX_COLS; ++gi) {
                        out->grid_w[gi] = d->grid_w[gi];
                        out->grid_fr[gi] = d->grid_fr[gi];
                    }
                }
                break;
            default:
                break;
            }
        }
    }
    if (has_inline) {
        struct zcss_computed inl;
        zd_memset(&inl, 0, sizeof(inl));
        zcss_parse_inline(inline_attr, &inl);
        if (inl.has_color) { out->color = inl.color; out->has_color = 1; }
        if (inl.has_bg) { out->bg = inl.bg; out->has_bg = 1; }
        if (inl.has_bold) { out->bold = inl.bold; out->has_bold = 1; }
        if (inl.has_scale) { out->scale = inl.scale; out->has_scale = 1; }
        if (inl.has_align) { out->align = inl.align; out->has_align = 1; }
        if (inl.display_none) { out->display_none = 1; }
        else if (inline_attr && z_starts_low(inline_attr, "display") == 0) {
            /* inline display:block/none handled inside parse_inline */
        }
        if (inl.has_underline) { out->underline = inl.underline; out->has_underline = 1; }
        if (inl.has_margin) { out->margin_top = inl.margin_top; out->has_margin = 1; }
        if (inl.has_pad) { out->pad_left = inl.pad_left; out->has_pad = 1; }
        if (inl.has_flex_display) { out->flex_display = inl.flex_display; out->has_flex_display = 1; }
        if (inl.has_flex_dir) { out->flex_dir = inl.flex_dir; out->has_flex_dir = 1; }
        if (inl.has_justify) { out->justify = inl.justify; out->has_justify = 1; }
        if (inl.has_align_items) { out->align_items = inl.align_items; out->has_align_items = 1; }
        if (inl.has_gap) { out->gap = inl.gap; out->has_gap = 1; }
        if (inl.has_flex_grow) { out->flex_grow = inl.flex_grow; out->has_flex_grow = 1; }
        if (inl.has_grid_display) { out->grid_display = inl.grid_display; out->has_grid_display = 1; }
        if (inl.grid_n > 0) {
            int gi;
            out->grid_n = inl.grid_n;
            for (gi = 0; gi < inl.grid_n && gi < ZCSS_GRID_MAX_COLS; ++gi) {
                out->grid_w[gi] = inl.grid_w[gi];
                out->grid_fr[gi] = inl.grid_fr[gi];
            }
        }
    }
}
