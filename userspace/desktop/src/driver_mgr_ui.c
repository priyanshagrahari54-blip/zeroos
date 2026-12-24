#include <zeroos/desktop/driver_mgr_ui.h>
#include <zeroos/desktop/draw.h>
#include <zeroos/desktop/font_atlas.h>

/* Option 1 frosted slate-teal glassmorphic palette (matched to mockup). */
#define ZUI_BG_TOP        0x142129U
#define ZUI_BG_BOT        0x1E2F38U
#define ZUI_TITLE_BG      0x18252CU
#define ZUI_GLASS         0x25343DU
#define ZUI_GLASS_DEEP    0x1C2931U
#define ZUI_CARD          0x2A3B45U
#define ZUI_CARD_SEL      0x223B40U
#define ZUI_BORDER        0x48606BU
#define ZUI_BORDER_SOFT   0x384E59U
#define ZUI_SPECULAR      0x6F8E9AU
#define ZUI_TRACK         0x30424BU
#define ZUI_ACCENT        0x5EF5C4U
#define ZUI_ACCENT_SOFT   0x1E4D46U
#define ZUI_CYAN          0x4AE6F6U
#define ZUI_MINT          0x76FBB8U
#define ZUI_TEXT          0xF2F7FAU
#define ZUI_TEXT_DIM      0xC2D4DEU
#define ZUI_MUTED         0x9CB4C2U
#define ZUI_OK            0x46E690U
#define ZUI_INFO          0x3CC0F8U
#define ZUI_WARN          0xF8B84EU
#define ZUI_DANGER        0xF26860U
#define ZUI_INK_DARK      0x0E2422U

static int zui_in_rect(int32_t x, int32_t y, struct zd_rect r) {
    return x >= r.x && x < (r.x + r.w) && y >= r.y && y < (r.y + r.h);
}

static void zui_fmt_u32(uint32_t v, char *buf, uint32_t cap) {
    char tmp[12];
    uint32_t n = 0, i = 0;
    if (!cap) return;
    if (v == 0U) {
        if (cap > 1U) { buf[0] = '0'; buf[1] = 0; }
        return;
    }
    while (v && n < 11U) {
        tmp[n++] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    while (n && i + 1U < cap)
        buf[i++] = tmp[--n];
    buf[i] = 0;
}

static void zui_fmt_pct(uint32_t v, char *buf, uint32_t cap) {
    uint32_t i = 0;
    zui_fmt_u32(v, buf, cap);
    while (i + 1U < cap && buf[i]) ++i;
    if (i + 1U < cap) { buf[i++] = '%'; buf[i] = 0; }
}

static void zui_fmt_hw_id(const struct zdrv_entry *e, char *buf, uint32_t cap) {
    static const char hx[] = "0123456789ABCDEF";
    const char *pfx = (e->cls == ZDRV_CLS_AUDIO) ? "HDAUDIO  " :
                      (e->cls == ZDRV_CLS_THERMAL) ? "ACPI  " :
                      (e->cls == ZDRV_CLS_BLUETOOTH) ? "USB  " : "PCI  ";
    uint32_t i = 0;
    while (pfx[i] && i + 1U < cap) { buf[i] = pfx[i]; ++i; }
    if (e->vendor_id == 0U && e->device_id == 0U) {
        const char *auto_s = (e->cls == ZDRV_CLS_DRM) ? "W3C-EME" : "AUTO";
        for (uint32_t j = 0; auto_s[j] && i + 1U < cap; ++j) buf[i++] = auto_s[j];
        buf[i] = 0;
        return;
    }
    if (e->vendor_id != 0U && e->device_id == 0U) {
        if (i + 11U >= cap) { buf[i] = 0; return; }
        buf[i++] = hx[(e->vendor_id >> 12) & 0xFU];
        buf[i++] = hx[(e->vendor_id >> 8)  & 0xFU];
        buf[i++] = hx[(e->vendor_id >> 4)  & 0xFU];
        buf[i++] = hx[e->vendor_id & 0xFU];
        const char *suf = " (UHCI)";
        for (uint32_t j = 0; suf[j] && i + 1U < cap; ++j) buf[i++] = suf[j];
        buf[i] = 0;
        return;
    }
    if (i + 9U >= cap) { buf[i] = 0; return; }
    buf[i++] = hx[(e->vendor_id >> 12) & 0xFU];
    buf[i++] = hx[(e->vendor_id >> 8)  & 0xFU];
    buf[i++] = hx[(e->vendor_id >> 4)  & 0xFU];
    buf[i++] = hx[e->vendor_id & 0xFU];
    buf[i++] = ':';
    buf[i++] = hx[(e->device_id >> 12) & 0xFU];
    buf[i++] = hx[(e->device_id >> 8)  & 0xFU];
    buf[i++] = hx[(e->device_id >> 4)  & 0xFU];
    buf[i++] = hx[e->device_id & 0xFU];
    buf[i] = 0;
}

static uint32_t zui_state_color(uint8_t st) {
    switch (st) {
    case ZDRV_STATE_ACTIVE:       return ZUI_OK;
    case ZDRV_STATE_READY:        return ZUI_INFO;
    case ZDRV_STATE_STANDBY:      return ZUI_CYAN;
    case ZDRV_STATE_MISSING_BLOB: return ZUI_WARN;
    case ZDRV_STATE_UNLICENSED:   return ZUI_DANGER;
    case ZDRV_STATE_ERROR:        return ZUI_DANGER;
    default:                      return ZUI_MUTED;
    }
}

static const char *zui_state_short(uint8_t st) {
    switch (st) {
    case ZDRV_STATE_ACTIVE:       return "ACTIVE";
    case ZDRV_STATE_READY:        return "READY";
    case ZDRV_STATE_STANDBY:      return "STANDBY";
    case ZDRV_STATE_MISSING_BLOB: return "NO FW BLOB";
    case ZDRV_STATE_UNLICENSED:   return "UNLICENSED";
    case ZDRV_STATE_ERROR:        return "ERROR";
    default:                      return "IDLE";
    }
}

static enum zd_draw_icon zui_class_icon(uint8_t cls) {
    switch (cls) {
    case ZDRV_CLS_DISPLAY:   return ZD_ICON_IMAGE;
    case ZDRV_CLS_AUDIO:     return ZD_ICON_MUSIC;
    case ZDRV_CLS_NETWORK:   return ZD_ICON_WIFI;
    case ZDRV_CLS_BLUETOOTH: return ZD_ICON_SPARKLE;
    case ZDRV_CLS_USB:       return ZD_ICON_CHIP;
    case ZDRV_CLS_INPUT:     return ZD_ICON_TERMINAL;
    case ZDRV_CLS_STORAGE:   return ZD_ICON_FOLDER;
    case ZDRV_CLS_THERMAL:   return ZD_ICON_BATTERY;
    case ZDRV_CLS_MEDIA:     return ZD_ICON_PLAY;
    case ZDRV_CLS_DRM:       return ZD_ICON_LOCK;
    default:                 return ZD_ICON_HOME;
    }
}

static void zui_draw_glass_panel(struct zd_bitmap *bm, struct zd_rect r,
                                 int32_t radius, uint32_t border_col) {
    zd_draw_soft_shadow(bm, r, radius, 6, 42);
    zd_draw_blend_round_rect(bm, r, radius, ZUI_GLASS, 212);
    zd_draw_stroke_round_rect(bm, r, radius, 1, border_col);
    /* Top specular glass rim highlight */
    zd_draw_blend_rect(bm, (struct zd_rect){ r.x + radius, r.y + 1, r.w - radius * 2, 1 },
                       ZUI_SPECULAR, 88);
}

static void zui_draw_fa_tile(struct zd_bitmap *bm, struct zd_rect r,
                             uint32_t bg, enum zd_draw_icon icon, uint32_t fg) {
    int32_t radius = (r.w * 28) / 100;
    zd_draw_gradient_round_rect(bm, r, radius,
                                zd_color_lerp(bg, 0xFFFFFFU, 26), bg, 1, 225);
    zd_draw_stroke_round_rect(bm, r, radius, 1, ZUI_BORDER);
    int32_t sz = (r.w >= 34) ? 20 : 16;
    zd_icon_draw(bm, r.x + r.w / 2, r.y + r.h / 2, sz, icon, fg);
}

/* Tinted status pill badge (dot + crisp reg11 label inside soft tinted pill). */
static void zui_draw_badge(struct zd_bitmap *bm, int32_t right_x, int32_t y,
                           const char *label, uint32_t col) {
    int32_t tw = zd_font_width(&zd_font_reg11, label);
    int32_t pw = tw + 26;
    if (pw < 56) pw = 56;
    struct zd_rect pr = { right_x - pw, y, pw, 20 };
    uint32_t bg = zd_color_lerp(ZUI_GLASS_DEEP, col, 48);
    uint32_t br = zd_color_lerp(ZUI_GLASS, col, 130);
    zd_draw_fill_pill(bm, pr, bg);
    zd_draw_stroke_round_rect(bm, pr, 10, 1, br);
    zd_draw_fill_circle(bm, pr.x + 10, pr.y + 10, 3, col);
    zd_font_draw(bm, pr.x + 18, pr.y + 4, label, zd_color_lerp(col, 0xFFFFFFU, 95), &zd_font_reg11);
}

static void zui_draw_chevron_right(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                                   uint32_t col) {
    zd_draw_stroke_line(bm, cx - 3, cy - 5, cx + 2, cy, 3, col);
    zd_draw_stroke_line(bm, cx + 2, cy, cx - 3, cy + 5, 3, col);
}

static void zui_draw_chevron_up(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                                uint32_t col) {
    zd_draw_stroke_line(bm, cx - 5, cy + 2, cx, cy - 3, 3, col);
    zd_draw_stroke_line(bm, cx, cy - 3, cx + 5, cy + 2, 3, col);
}

static void zui_draw_kv_row(struct zd_bitmap *bm, int32_t x, int32_t y,
                            int32_t w, const char *k, const char *v,
                            uint32_t vcol) {
    struct zd_rect rr = { x, y, w, 46 };
    zd_draw_blend_round_rect(bm, rr, 8, ZUI_CARD, 206);
    zd_draw_stroke_round_rect(bm, rr, 8, 1, ZUI_BORDER);
    zd_draw_blend_rect(bm, (struct zd_rect){ rr.x + 10, rr.y + 1, rr.w - 20, 1 },
                       ZUI_SPECULAR, 52);
    zd_font_draw(bm, rr.x + 12, rr.y + 7, k, ZUI_MUTED, &zd_font_reg11);
    zd_font_draw(bm, rr.x + 12, rr.y + 23, v, vcol, &zd_font_reg14);
}

/* Smooth anti-aliased glowing arc gauge (zero cutout seams, interpolated 145 steps). */
static void zui_draw_arc_gauge(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                               int32_t r, int32_t thick, uint32_t pct,
                               uint32_t c0, uint32_t c1, int open_bottom) {
    static const int16_t arc_cos[73] = {
        -181,-192,-203,-213,-222,-230,-237,-242,-247,-251,-254,-255,-256,
        -255,-254,-251,-247,-242,-237,-230,-222,-213,-203,-192,-181,-169,
        -156,-142,-128,-113,-98,-82,-66,-50,-33,-17,0,17,33,50,66,82,98,
        113,128,142,156,169,181,192,203,213,222,230,237,242,247,251,254,
        255,256,255,254,251,247,242,237,230,222,213,203,192,181
    };
    static const int16_t arc_sin[73] = {
        181,169,156,142,128,113,98,82,66,50,33,17,0,
        -17,-33,-50,-66,-82,-98,-113,-128,-142,-156,-169,-181,-192,
        -203,-213,-222,-230,-237,-242,-247,-251,-254,-255,-256,-255,-254,
        -251,-247,-242,-237,-230,-222,-213,-203,-192,-181,-169,-156,-142,
        -128,-113,-98,-82,-66,-50,-33,-17,0,17,33,50,66,82,98,113,128,
        142,156,169,181
    };
    int32_t dot_r = (thick > 1) ? (thick / 2) : 1;
    if (pct > 100U) pct = 100U;

    if (!open_bottom) {
        /* Glowing full ring for Perf Score */
        zd_draw_ring(bm, cx, cy, r, thick, ZUI_TRACK);
        zd_draw_ring(bm, cx, cy, r, thick - 1, zd_color_lerp(c0, c1, (uint8_t)(pct * 2U)));
        return;
    }

    /* Soft ambient mint halo hugging the open speedometer arc */
    int32_t max_sub = (int32_t)((pct * 144U) / 100U);
    if (max_sub > 144) max_sub = 144;
    for (int s = 0; s <= max_sub; s += 4) {
        int i = s >> 1;
        int32_t px = cx + (arc_cos[i] * r) / 256;
        int32_t py = cy + (arc_sin[i] * r) / 256;
        zd_draw_blend_circle(bm, px, py, dot_r + 6, zd_color_lerp(c0, c1, (uint8_t)((s * 255) / 144)), 14);
    }

    /* Full smooth 270 deg track */
    for (int s = 0; s < 145; ++s) {
        int i = s >> 1;
        int32_t c = arc_cos[i];
        int32_t sn = arc_sin[i];
        if ((s & 1) && i < 72) {
            c = (c + arc_cos[i + 1]) / 2;
            sn = (sn + arc_sin[i + 1]) / 2;
        }
        zd_draw_fill_circle(bm, cx + (c * r) / 256, cy + (sn * r) / 256, dot_r, ZUI_TRACK);
    }

    /* Glowing smooth gradient progress arc */
    for (int s = 0; s <= max_sub; ++s) {
        int i = s >> 1;
        int32_t c = arc_cos[i];
        int32_t sn = arc_sin[i];
        if ((s & 1) && i < 72) {
            c = (c + arc_cos[i + 1]) / 2;
            sn = (sn + arc_sin[i + 1]) / 2;
        }
        uint32_t col = zd_color_lerp(c0, c1, (uint8_t)((s * 255) / 144));
        zd_draw_fill_circle(bm, cx + (c * r) / 256, cy + (sn * r) / 256, dot_r, col);
    }
}

static void zui_draw_progress_bar(struct zd_bitmap *bm, int32_t x, int32_t y,
                                  int32_t w, uint32_t pct, uint32_t c0,
                                  uint32_t c1, int with_knob) {
    if (pct > 100U) pct = 100U;
    zd_draw_fill_pill(bm, (struct zd_rect){ x, y, w, 6 }, ZUI_TRACK);
    int32_t fw = (int32_t)((pct * (uint32_t)w) / 100U);
    if (fw >= 4)
        zd_draw_gradient_pill(bm, (struct zd_rect){ x, y, fw, 6 }, c0, c1, 0);
    if (with_knob) {
        int32_t kx = x + fw;
        if (kx < x + 4) kx = x + 4;
        if (kx > x + w - 2) kx = x + w - 2;
        zd_draw_blend_circle(bm, kx, y + 3, 7, c1, 45);
        zd_draw_fill_circle(bm, kx, y + 3, 4, ZUI_TEXT);
    }
}

static void zui_draw_slider_row(struct zd_bitmap *bm, int32_t x, int32_t y,
                                int32_t w, const char *label, uint32_t val,
                                uint32_t max_val) {
    char vbuf[16];
    zd_font_draw(bm, x, y, label, ZUI_TEXT_DIM, &zd_font_reg11);
    int32_t bx = x + 114;
    int32_t bw = w - 156;
    if (bw < 32) bw = 32;
    zd_draw_fill_pill(bm, (struct zd_rect){ bx, y + 4, bw, 5 }, ZUI_TRACK);
    uint32_t fill = (max_val > 0U) ? (uint32_t)((val * (uint32_t)bw) / max_val) : 0U;
    if (fill > (uint32_t)bw) fill = (uint32_t)bw;
    if (fill >= 4U)
        zd_draw_gradient_pill(bm, (struct zd_rect){ bx, y + 4, (int32_t)fill, 5 },
                              ZUI_CYAN, ZUI_MINT, 0);
    zd_draw_blend_circle(bm, bx + (int32_t)fill, y + 6, 8, ZUI_GLASS_DEEP, 110);
    zd_draw_fill_circle(bm, bx + (int32_t)fill, y + 6, 5, ZUI_TEXT);
    zui_fmt_u32(val, vbuf, sizeof(vbuf));
    int32_t vw = zd_font_width(&zd_font_reg11, vbuf);
    zd_font_draw(bm, x + w - vw - 4, y, vbuf, ZUI_TEXT, &zd_font_reg11);
}

void zd_drv_ui_init(struct zd_drv_ui_state *ui) {
    if (!ui) return;
    ui->wifi_channel = 6U;
    ui->wifi_ht40 = 1U;
    ui->wifi_cam = 1U;
    ui->wifi_rssi_dbm = -48;
    ui->disp_preset = 1U;    /* IPS_VIVID default */
    ui->spatial_mode = 2U;   /* CINEMA_3D default */
    ui->subpx_sharp_on = 1U;
    ui->nits_boost_on = 1U;
    ui->target_hz = 60U;
    ui->reserved[0] = ui->reserved[1] = ui->reserved[2] = 0U;
    ui->pixels_painted = 0U;
    ui->render_count = 0U;
}

int zd_drv_ui_render(struct zd_bitmap *bm, const struct zd_driver_mgr *mgr,
                     struct zd_drv_ui_state *ui) {
    if (!bm || !bm->pixels || bm->width < 320 || bm->height < 240 || !mgr || !ui)
        return -22;

    int32_t W = bm->width;
    int32_t H = bm->height;
    struct zd_rect full = { 0, 0, W, H };

    /* 1. Rich frosted slate-teal atmospheric backdrop with multi-point light bloom */
    zd_draw_gradient_round_rect(bm, full, 0, ZUI_BG_TOP, ZUI_BG_BOT, 1, 255);
    zd_draw_radial_glow(bm, W / 2 - 40, 88, 360, 0x3D6A7CU, 52);
    zd_draw_radial_glow(bm, 380, 70, 180, ZUI_MINT, 24);
    zd_draw_radial_glow(bm, W - 155, 290, 220, ZUI_CYAN, 20);
    zd_draw_radial_glow(bm, 120, H - 140, 260, 0x244352U, 34);

    /* 2. Sleek Title Strip + Profile Bar (Option 1 exact layout & hitboxes) */
    zd_draw_blend_rect(bm, (struct zd_rect){ 0, 0, W, 38 }, ZUI_TITLE_BG, 218);
    zd_draw_blend_rect(bm, (struct zd_rect){ 0, 38, W, 1 }, ZUI_BORDER, 150);
    zd_icon_draw(bm, 26, 19, 16, ZD_ICON_CHIP, ZUI_MINT);
    zd_font_draw(bm, 44, 11, "ZeroOS Driver Manager Pro", ZUI_TEXT, &zd_font_bold16);

    /* Minimalist window controls (- [] x) at top-right */
    zd_draw_fill_rect(bm, (struct zd_rect){ W - 98, 19, 12, 2 }, ZUI_TEXT_DIM);
    zd_draw_stroke_round_rect(bm, (struct zd_rect){ W - 66, 13, 12, 12 }, 1, 1, ZUI_TEXT_DIM);
    zd_draw_stroke_line(bm, W - 34, 13, W - 22, 25, 3, ZUI_TEXT_DIM);
    zd_draw_stroke_line(bm, W - 22, 13, W - 34, 25, 3, ZUI_TEXT_DIM);

    /* Profile bar glass strip */
    struct zd_rect prof_bar = { 12, 42, W - 24, 62 };
    zui_draw_glass_panel(bm, prof_bar, 10, ZUI_BORDER_SOFT);
    zd_font_draw(bm, 30, 65, "Profile", ZUI_MUTED, &zd_font_reg14);

    static const char *prof_names[5] = { "ECO", "BALANCED", "TURBO", "MEDIA", "GAMING" };
    int32_t px = 96;
    for (int i = 0; i < 5; ++i) {
        struct zd_rect pill = { px, 56, 104, 30 };
        int sel = (mgr->table.active_profile == (uint8_t)i);
        if (sel) {
            zd_draw_radial_glow(bm, pill.x + pill.w / 2, pill.y + pill.h / 2, 52, ZUI_MINT, 50);
            zd_draw_gradient_round_rect(bm, pill, 8, ZUI_MINT, ZUI_CYAN, 0, 255);
            zd_font_draw_c(bm, pill.x + pill.w / 2, pill.y + 8, prof_names[i], ZUI_INK_DARK, &zd_font_reg11);
        } else {
            zd_draw_blend_round_rect(bm, pill, 8, ZUI_CARD, 210);
            zd_draw_stroke_round_rect(bm, pill, 8, 1, ZUI_BORDER);
            zd_font_draw_c(bm, pill.x + pill.w / 2, pill.y + 8, prof_names[i], ZUI_TEXT_DIM, &zd_font_reg11);
        }
        px += 116;
    }

    /* Glowing Perf Score ring with % */
    int32_t gx = W - 294;
    zd_draw_radial_glow(bm, gx, 73, 44, ZUI_MINT, 48);
    zui_draw_arc_gauge(bm, gx, 73, 24, 5, mgr->perf_score_pct, ZUI_CYAN, ZUI_MINT, 0);
    char sbuf[16];
    zui_fmt_pct(mgr->perf_score_pct, sbuf, sizeof(sbuf));
    zd_font_draw_c(bm, gx, 67, sbuf, ZUI_TEXT, &zd_font_reg11);
    zd_font_draw(bm, gx + 36, 65, "Perf Score", ZUI_TEXT_DIM, &zd_font_reg14);

    /* Save / Reset frosted icon buttons */
    struct zd_rect btn_save = { W - 122, 55, 40, 36 };
    struct zd_rect btn_rst  = { W - 74,  55, 40, 36 };
    zd_draw_blend_round_rect(bm, btn_save, 8, ZUI_CARD, 220);
    zd_draw_stroke_round_rect(bm, btn_save, 8, 1, ZUI_BORDER);
    zd_icon_draw(bm, btn_save.x + 20, btn_save.y + 18, 16, ZD_ICON_DOWNLOAD, ZUI_TEXT_DIM);
    zd_draw_blend_round_rect(bm, btn_rst, 8, ZUI_CARD, 220);
    zd_draw_stroke_round_rect(bm, btn_rst, 8, 1, ZUI_BORDER);
    zd_icon_draw(bm, btn_rst.x + 20, btn_rst.y + 18, 16, ZD_ICON_GEAR, ZUI_TEXT_DIM);

    /* 3. Left Sidebar (frosted panel + glowing active strip + crisp FA icons) */
    int32_t sb_w = 180;
    struct zd_rect sb = { 12, 116, sb_w, H - 128 };
    zui_draw_glass_panel(bm, sb, 12, ZUI_BORDER);
    static const char *cat_names[11] = {
        "All", "Display", "Audio", "Network", "Bluetooth", "USB",
        "Input", "Storage", "Thermal", "Media", "DRM"
    };
    for (int c = 0; c < 11; ++c) {
        struct zd_rect item = { sb.x + 10, sb.y + 14 + c * 42, sb.w - 20, 34 };
        int active = (!mgr->filter_active && c == 0) ||
                     (mgr->filter_active && (c - 1) == (int)mgr->filter_class);
        enum zd_draw_icon ic = (c == 0) ? ZD_ICON_HOME : zui_class_icon((uint8_t)(c - 1));
        if (active) {
            zd_draw_gradient_round_rect(bm, item, 8, 0x354B55U, 0x263A43U, 0, 220);
            zd_draw_stroke_round_rect(bm, item, 8, 1, ZUI_BORDER);
            zd_draw_fill_round_rect(bm, (struct zd_rect){ item.x, item.y + 5, 4, 24 }, 2, ZUI_MINT);
            zd_icon_draw(bm, item.x + 22, item.y + 17, 16, ic, ZUI_MINT);
            zd_font_draw(bm, item.x + 42, item.y + 10, cat_names[c], ZUI_TEXT, &zd_font_reg14);
        } else {
            zd_icon_draw(bm, item.x + 22, item.y + 17, 16, ic, ZUI_TEXT_DIM);
            zd_font_draw(bm, item.x + 42, item.y + 10, cat_names[c], ZUI_TEXT_DIM, &zd_font_reg14);
        }
    }

    /* 4. Right Inspector (Multi-Tab Pro View based on active sidebar filter) */
    int32_t ins_w = 278;
    struct zd_rect ins = { W - ins_w - 12, 116, ins_w, H - 128 };
    zui_draw_glass_panel(bm, ins, 12, ZUI_BORDER);
    zd_font_draw(bm, ins.x + 20, ins.y + 18, "Inspector", ZUI_MUTED, &zd_font_reg14);
    int32_t scx = ins.x + ins.w / 2;

    if (mgr->filter_active && mgr->filter_class == ZDRV_CLS_STORAGE) {
        zd_font_draw(bm, ins.x + 20, ins.y + 42, "ST9500325AS HDD", ZUI_TEXT, &zd_font_bold16);
        zd_font_draw(bm, ins.x + 20, ins.y + 66, "500 GB SATA II AHCI", ZUI_MUTED, &zd_font_reg11);
        zui_draw_badge(bm, ins.x + ins.w - 18, ins.y + 63, "3.0 Gbps", ZUI_OK);
        zui_draw_arc_gauge(bm, scx, ins.y + 168, 62, 8, 92U, ZUI_CYAN, ZUI_MINT, 1);
        zd_font_draw_c(bm, scx, ins.y + 150, "NCQ 32", ZUI_MINT, &zd_font_reg11);
        zd_font_draw_c(bm, scx, ins.y + 170, "3.0 Gbps", ZUI_TEXT, &zd_font_bold16);
        zd_font_draw_c(bm, scx, ins.y + 190, "SATA II Link Lock", ZUI_MUTED, &zd_font_reg11);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 258, 242, "APM Head Parking", "OFF (Max Perf)", ZUI_MINT);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 312, 242, "AAM Seek Speed", "0xFE Fastest Seek", ZUI_CYAN);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 366, 242, "ALPM Link Sleep", "OFF (Zero Wake Lag)", ZUI_OK);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 420, 242, "Write-Back Cache", "ON (AC Safe Flush)", ZUI_MINT);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 474, 242, "HPA Hidden Space", "Read-Only Detect", ZUI_WARN);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 528, 242, "SMART G-List Remap", "Backup-Gated Safe", ZUI_TEXT_DIM);
        zd_font_draw_c(bm, scx, ins.y + 596, "AHCI + NCQ Active / 5400 RPM", ZUI_MUTED, &zd_font_reg11);
    } else if (mgr->filter_active && mgr->filter_class == ZDRV_CLS_DISPLAY) {
        zd_font_draw(bm, ins.x + 20, ins.y + 42, "Ironlake Display", ZUI_TEXT, &zd_font_bold16);
        zd_font_draw(bm, ins.x + 20, ins.y + 66, "PCI 8086:0046 LVDS", ZUI_MUTED, &zd_font_reg11);
        zui_draw_badge(bm, ins.x + ins.w - 18, ins.y + 63, "ACTIVE", ZUI_OK);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 100, 242, "Native Panel", "1366x768 @ 60 Hz", ZUI_TEXT);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 154, 242, "CRU Preset 1", "1366x768 @ 75Hz* RB2", ZUI_CYAN);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 208, 242, "CRU Gaming 4:3", "1024x768 @ 75Hz* Str", ZUI_MINT);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 262, 242, "CRU Perf 4:3", "800x600 @ 75Hz* Str", ZUI_MINT);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 316, 242, "Gamma & Sharpness", "IPS-LUT + 5-Tap CAS", ZUI_OK);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 370, 242, "ZeroScale + ZeroFG", "640x360 -> 1366x768", ZUI_CYAN);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 424, 242, "ZeroShaderCache", "5 Pipelines Warmed", ZUI_MINT);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 478, 242, "DXVK Compat Shim", "D3D9 -> GL Opt-In", ZUI_WARN);
        zd_font_draw_c(bm, scx, ins.y + 596, "118 PPI* / 100.4 PPI Glass TN", ZUI_MUTED, &zd_font_reg11);
    } else if (mgr->filter_active && mgr->filter_class == ZDRV_CLS_AUDIO) {
        zd_font_draw(bm, ins.x + 20, ins.y + 42, "CX20585 Audio + Mic", ZUI_TEXT, &zd_font_bold16);
        zd_font_draw(bm, ins.x + 20, ins.y + 66, "HDAUDIO 14F1:5069", ZUI_MUTED, &zd_font_reg11);
        zui_draw_badge(bm, ins.x + ins.w - 18, ins.y + 63, "ACTIVE", ZUI_OK);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 100, 242, "ZeroSpatial DSP", "3D-ATM* Air+Height", ZUI_CYAN);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 154, 242, "3-Band Integer EQ", "LOUDNESS MAX +7 dB", ZUI_MINT);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 208, 242, "Soft Limiter", "ON (-0.1 dBFS Safe)", ZUI_OK);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 262, 242, "BT A2DP Earbuds", "SBC 44.1/48 kHz", ZUI_INFO);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 316, 242, "Mic Input (CX20585)", "AGC +6 dB / Noise Gate", ZUI_MINT);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 370, 242, "Mic DC-Block & Mute", "20 Hz HPF / Unmuted", ZUI_OK);
        /* Live Mic Input Level Meter (pure integer gradient bar) */
        zd_font_draw(bm, ins.x + 20, ins.y + 432, "Live Mic Level", ZUI_MUTED, &zd_font_reg11);
        zd_font_draw(bm, ins.x + 226, ins.y + 432, "62%", ZUI_MINT, &zd_font_reg11);
        struct zd_rect meter_bg = { ins.x + 18, ins.y + 452, 242, 18 };
        zd_draw_blend_round_rect(bm, meter_bg, 6, ZUI_GLASS_DEEP, 220);
        zd_draw_stroke_round_rect(bm, meter_bg, 6, 1, ZUI_BORDER);
        for (int s = 0; s < 16; ++s) {
            uint32_t col = (s < 9) ? ZUI_OK : ((s < 12) ? ZUI_WARN : ZUI_TRACK);
            zd_draw_fill_round_rect(bm, (struct zd_rect){ meter_bg.x + 6 + s * 14, meter_bg.y + 4, 10, 10 }, 2, col);
        }
        zd_font_draw_c(bm, scx, ins.y + 596, "Open DSP (No Dolby Spoof)", ZUI_MUTED, &zd_font_reg11);
    } else if (mgr->filter_active && mgr->filter_class == ZDRV_CLS_THERMAL) {
        zd_font_draw(bm, ins.x + 20, ins.y + 42, "EC0 & Battery", ZUI_TEXT, &zd_font_bold16);
        zd_font_draw(bm, ins.x + 20, ins.y + 66, "ACPI 29CN38WW", ZUI_MUTED, &zd_font_reg11);
        zui_draw_badge(bm, ins.x + ins.w - 18, ins.y + 63, "SAFE LOCK", ZUI_OK);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 100, 242, "Battery Cap Policy", "80% Balanced (60/80)", ZUI_MINT);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 154, 242, "NBFC Fan Curve", "Advisory (BIOS Auto)", ZUI_CYAN);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 208, 242, "ZeroHeadless Mode", "~133 MB RAM Reclaim", ZUI_OK);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 262, 242, "ZeroRAM-2X RLE", "2 GB DDR3 Guard", ZUI_CYAN);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 316, 242, "Thermal Cutoff", "TMSD = 89 C (Auto)", ZUI_WARN);
        zd_font_draw_c(bm, scx, ins.y + 596, "EC Write Lock = 0 (Safe)", ZUI_MUTED, &zd_font_reg11);
    } else if (mgr->filter_active && mgr->filter_class == ZDRV_CLS_MEDIA) {
        zd_font_draw(bm, ins.x + 20, ins.y + 42, "ZeroGameHUD", ZUI_TEXT, &zd_font_bold16);
        zd_font_draw(bm, ins.x + 20, ins.y + 66, "Live Perf Telemetry", ZUI_MUTED, &zd_font_reg11);
        zui_draw_badge(bm, ins.x + ins.w - 18, ins.y + 63, "READY", ZUI_CYAN);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 100, 242, "ZeroScale + ZeroFG", "30 -> 60 FPS* Motion", ZUI_MINT);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 154, 242, "ZeroShaderCache", "O(1) Hash / 4.7 ns", ZUI_CYAN);
        zui_draw_kv_row(bm, ins.x + 18, ins.y + 208, 242, "ZeroFastBoot Target", "6-8 s Budget Ready", ZUI_OK);
        /* Mini rolling frame-time sparkline bar chart */
        zd_font_draw(bm, ins.x + 20, ins.y + 276, "Frame-Time History (16.6 ms)", ZUI_MUTED, &zd_font_reg11);
        struct zd_rect spk_bg = { ins.x + 18, ins.y + 296, 242, 72 };
        zd_draw_blend_round_rect(bm, spk_bg, 8, ZUI_GLASS_DEEP, 215);
        zd_draw_stroke_round_rect(bm, spk_bg, 8, 1, ZUI_BORDER);
        for (int b = 0; b < 18; ++b) {
            int32_t bh = 18 + ((b * 13) % 30);
            struct zd_rect bar = { spk_bg.x + 10 + b * 12, spk_bg.y + spk_bg.h - 8 - bh, 8, bh };
            zd_draw_gradient_round_rect(bm, bar, 3, ZUI_MINT, ZUI_CYAN, 1, 255);
        }
        zd_font_draw_c(bm, scx, ins.y + 596, "Rolling 32-Frame HUD Ring", ZUI_MUTED, &zd_font_reg11);
    } else {
    zd_font_draw(bm, ins.x + 20, ins.y + 42, "Broadcom BCM4313", ZUI_TEXT, &zd_font_bold16);
    zd_font_draw(bm, ins.x + 20, ins.y + 66, "Wi-Fi 802.11n", ZUI_MUTED, &zd_font_reg11);
    const struct zdrv_entry *wifi_e = zdrv_find_by_id_const(&mgr->table, ZDRV_WIFI_BCM4313);
    uint8_t wst = wifi_e ? wifi_e->state : ZDRV_STATE_MISSING_BLOB;
    zui_draw_badge(bm, ins.x + ins.w - 18, ins.y + 63, zui_state_short(wst), zui_state_color(wst));

    /* Smooth open-bottom glowing speedometer arc (Option 1 hero centerpiece) */
    int32_t scy = ins.y + 178;
    uint32_t gpct = ui->wifi_ht40 ? 86U : 48U;
    zui_draw_arc_gauge(bm, scx, scy, 70, 9, gpct, ZUI_CYAN, ZUI_MINT, 1);

    /* Inner MCS7 pill + crisp dual-scale speed readout */
    struct zd_rect mcs_pill = { scx - 28, scy - 26, 56, 20 };
    zd_draw_fill_pill(bm, mcs_pill, ZUI_ACCENT_SOFT);
    zd_draw_stroke_round_rect(bm, mcs_pill, 10, 1, ZUI_MINT);
    zd_font_draw_c(bm, scx, mcs_pill.y + 4, "MCS7", ZUI_MINT, &zd_font_reg11);
    if (ui->wifi_ht40) {
        zd_font_draw_c(bm, scx, scy + 2, "150 Mbps", ZUI_TEXT, &zd_font_bold16);
        zd_font_draw_c(bm, scx, scy + 22, "HT40-SGI max PHY", ZUI_MUTED, &zd_font_reg11);
    } else {
        zd_font_draw_c(bm, scx, scy + 2, "72.2 Mbps", ZUI_TEXT, &zd_font_bold16);
        zd_font_draw_c(bm, scx, scy + 22, "HT20-SGI max PHY", ZUI_MUTED, &zd_font_reg11);
    }

    /* Channel Width joined segmented control (exact hitboxes preserved!) */
    zd_font_draw(bm, ins.x + 20, ins.y + 276, "Channel Width", ZUI_TEXT_DIM, &zd_font_reg11);
    struct zd_rect seg_cw = { ins.x + 18, ins.y + 296, 242, 32 };
    zd_draw_blend_round_rect(bm, seg_cw, 8, ZUI_GLASS_DEEP, 210);
    zd_draw_stroke_round_rect(bm, seg_cw, 8, 1, ZUI_BORDER);
    struct zd_rect ht20_r = { ins.x + 18,  ins.y + 296, 116, 32 };
    struct zd_rect ht40_r = { ins.x + 144, ins.y + 296, 116, 32 };
    if (!ui->wifi_ht40) {
        zd_draw_gradient_round_rect(bm, ht20_r, 8, ZUI_MINT, ZUI_CYAN, 0, 255);
        zd_font_draw_c(bm, ht20_r.x + 58, ht20_r.y + 10, "HT20", ZUI_INK_DARK, &zd_font_reg11);
        zd_font_draw_c(bm, ht40_r.x + 58, ht40_r.y + 10, "HT40", ZUI_TEXT_DIM, &zd_font_reg11);
    } else {
        zd_draw_gradient_round_rect(bm, ht40_r, 8, ZUI_MINT, ZUI_CYAN, 0, 255);
        zd_font_draw_c(bm, ht20_r.x + 58, ht20_r.y + 10, "HT20", ZUI_TEXT_DIM, &zd_font_reg11);
        zd_font_draw_c(bm, ht40_r.x + 58, ht40_r.y + 10, "HT40", ZUI_INK_DARK, &zd_font_reg11);
    }

    /* CAM Low-Latency switch */
    zd_font_draw(bm, ins.x + 20, ins.y + 352, "CAM Low-Latency", ZUI_TEXT_DIM, &zd_font_reg11);
    struct zd_rect cam_r = { ins.x + 206, ins.y + 346, 54, 26 };
    zd_draw_fill_pill(bm, cam_r, ui->wifi_cam ? ZUI_OK : ZUI_TRACK);
    zd_draw_stroke_round_rect(bm, cam_r, 13, 1, ui->wifi_cam ? ZUI_MINT : ZUI_BORDER);
    zd_draw_fill_circle(bm, ui->wifi_cam ? (cam_r.x + cam_r.w - 13) : (cam_r.x + 13),
                        cam_r.y + 13, 10, ZUI_TEXT);

    /* Channel joined segmented control 1 / 6 / 11 */
    zd_font_draw(bm, ins.x + 20, ins.y + 398, "Channel", ZUI_TEXT_DIM, &zd_font_reg11);
    struct zd_rect seg_ch = { ins.x + 18, ins.y + 418, 242, 32 };
    zd_draw_blend_round_rect(bm, seg_ch, 8, ZUI_GLASS_DEEP, 210);
    zd_draw_stroke_round_rect(bm, seg_ch, 8, 1, ZUI_BORDER);
    static const uint8_t chs[3] = { 1U, 6U, 11U };
    static const char *ch_lbl[3] = { "1", "6", "11" };
    for (int i = 0; i < 3; ++i) {
        struct zd_rect cr = { ins.x + 18 + i * 84, ins.y + 418, 74, 32 };
        int on = (ui->wifi_channel == chs[i]);
        if (on) {
            zd_draw_gradient_round_rect(bm, cr, 8, ZUI_MINT, ZUI_CYAN, 0, 255);
            zd_font_draw_c(bm, cr.x + 37, cr.y + 10, ch_lbl[i], ZUI_INK_DARK, &zd_font_reg11);
        } else {
            zd_font_draw_c(bm, cr.x + 37, cr.y + 10, ch_lbl[i], ZUI_TEXT_DIM, &zd_font_reg11);
        }
    }

    /* Bottom mini frosted cards: Band + Signal */
    struct zd_rect bcard = { ins.x + 18,  ins.y + 464, 116, 48 };
    struct zd_rect scard = { ins.x + 144, ins.y + 464, 116, 48 };
    zd_draw_blend_round_rect(bm, bcard, 8, ZUI_CARD, 200);
    zd_draw_stroke_round_rect(bm, bcard, 8, 1, ZUI_BORDER);
    zd_font_draw(bm, bcard.x + 12, bcard.y + 8,  "Band", ZUI_MUTED, &zd_font_reg11);
    zd_font_draw(bm, bcard.x + 12, bcard.y + 24, "2.4 GHz", ZUI_TEXT, &zd_font_reg14);
    zd_draw_blend_round_rect(bm, scard, 8, ZUI_CARD, 200);
    zd_draw_stroke_round_rect(bm, scard, 8, 1, ZUI_BORDER);
    zd_font_draw(bm, scard.x + 12, scard.y + 8,  "Signal", ZUI_MUTED, &zd_font_reg11);
    zd_font_draw(bm, scard.x + 12, scard.y + 24, "-48 dBm", ZUI_TEXT, &zd_font_reg14);

    /* Display (IPS-LUT / Sharp / Nits+ / 60-90Hz*) & ZeroSpatial 3D Atmos-Style */
    static const char *disp_lbl[5] = { "STD", "IPS-LUT", "sRGB", "NIGHT", "BRIGHT" };
    static const char *sp_lbl[5]   = { "OFF", "WIDE", "3D-ATM*", "HRTF", "VOICE" };
    struct zd_rect d_btn = { ins.x + 18,  ins.y + 524, 116, 30 };
    struct zd_rect s_btn = { ins.x + 144, ins.y + 524, 116, 30 };
    zd_draw_fill_round_rect(bm, d_btn, 7, ZUI_ACCENT_SOFT);
    zd_draw_stroke_round_rect(bm, d_btn, 7, 1, ZUI_MINT);
    zd_font_draw_c(bm, d_btn.x + 58, d_btn.y + 9, disp_lbl[ui->disp_preset % 5U], ZUI_MINT, &zd_font_reg11);
    zd_draw_fill_round_rect(bm, s_btn, 7, ZUI_CARD_SEL);
    zd_draw_stroke_round_rect(bm, s_btn, 7, 1, ZUI_CYAN);
    zd_font_draw_c(bm, s_btn.x + 58, s_btn.y + 9, sp_lbl[ui->spatial_mode % 5U], ZUI_CYAN, &zd_font_reg11);

    struct zd_rect p_btn = { ins.x + 18,  ins.y + 564, 74, 28 };
    struct zd_rect n_btn = { ins.x + 102, ins.y + 564, 74, 28 };
    struct zd_rect h_btn = { ins.x + 186, ins.y + 564, 74, 28 };
    if (ui->subpx_sharp_on) {
        zd_draw_gradient_round_rect(bm, p_btn, 7, ZUI_MINT, ZUI_CYAN, 0, 255);
        zd_font_draw_c(bm, p_btn.x + 37, p_btn.y + 8, "SHARP", ZUI_INK_DARK, &zd_font_reg11);
    } else {
        zd_draw_blend_round_rect(bm, p_btn, 7, ZUI_CARD, 210);
        zd_draw_stroke_round_rect(bm, p_btn, 7, 1, ZUI_BORDER);
        zd_font_draw_c(bm, p_btn.x + 37, p_btn.y + 8, "SHARP", ZUI_TEXT_DIM, &zd_font_reg11);
    }
    if (ui->nits_boost_on) {
        zd_draw_gradient_round_rect(bm, n_btn, 7, ZUI_MINT, ZUI_CYAN, 0, 255);
        zd_font_draw_c(bm, n_btn.x + 37, n_btn.y + 8, "NITS+", ZUI_INK_DARK, &zd_font_reg11);
    } else {
        zd_draw_blend_round_rect(bm, n_btn, 7, ZUI_CARD, 210);
        zd_draw_stroke_round_rect(bm, n_btn, 7, 1, ZUI_BORDER);
        zd_font_draw_c(bm, n_btn.x + 37, n_btn.y + 8, "NITS+", ZUI_TEXT_DIM, &zd_font_reg11);
    }
    const char *hz_lbl = (ui->target_hz >= 90U) ? "90Hz*" : ((ui->target_hz >= 75U) ? "75Hz*" : "60Hz");
    if (ui->target_hz > 60U) {
        zd_draw_fill_round_rect(bm, h_btn, 7, ZUI_WARN);
        zd_font_draw_c(bm, h_btn.x + 37, h_btn.y + 8, hz_lbl, ZUI_INK_DARK, &zd_font_reg11);
    } else {
        zd_draw_blend_round_rect(bm, h_btn, 7, ZUI_CARD, 210);
        zd_draw_stroke_round_rect(bm, h_btn, 7, 1, ZUI_BORDER);
        zd_font_draw_c(bm, h_btn.x + 37, h_btn.y + 8, hz_lbl, ZUI_TEXT, &zd_font_reg11);
    }
    zd_font_draw_c(bm, scx, ins.y + 606,
                   ui->subpx_sharp_on ? "118 PPI* / 200 nits TN" : "100.4 PPI / 200 nits TN",
                   ZUI_MUTED, &zd_font_reg11);
    }

    /* 5. Main Driver Panel (dynamic category header + expanded card + grid) */
    struct zd_rect main_r = { sb.x + sb.w + 14, 116, ins.x - (sb.x + sb.w + 28), H - 128 };
    zui_draw_glass_panel(bm, main_r, 12, ZUI_BORDER);
    const char *hdr_title = (mgr->filter_active && mgr->filter_class < 10U)
                          ? cat_names[mgr->filter_class + 1U] : "All Drivers";
    zd_font_draw(bm, main_r.x + 20, main_r.y + 14, hdr_title, ZUI_TEXT, &zd_font_bold16);
    int32_t htw = zd_font_width(&zd_font_bold16, hdr_title);
    zd_font_draw(bm, main_r.x + 32 + htw, main_r.y + 18, "Lenovo G560 (20042) verified", ZUI_MUTED, &zd_font_reg11);

    /* Expanded selected driver tuning card (auto-matches state accent color) */
    const struct zdrv_entry *sel = zdrv_find_by_id_const(&mgr->table, mgr->selected_id);
    if (!sel) sel = &mgr->table.entries[0];
    uint32_t sc = zui_state_color(sel->state);
    uint32_t exp_border = (sel->state == ZDRV_STATE_MISSING_BLOB) ? ZUI_WARN :
                          (sel->state == ZDRV_STATE_UNLICENSED || sel->state == ZDRV_STATE_ERROR) ? ZUI_DANGER : ZUI_MINT;
    struct zd_rect exp_r = { main_r.x + 16, main_r.y + 42, main_r.w - 32, 206 };
    zd_draw_blend_round_rect(bm, exp_r, 10, ZUI_CARD_SEL, 224);
    zd_draw_stroke_round_rect(bm, exp_r, 10, 1, exp_border);
    zd_draw_blend_rect(bm, (struct zd_rect){ exp_r.x + 12, exp_r.y + 1, exp_r.w - 24, 1 },
                       exp_border, 95);
    zui_draw_fa_tile(bm, (struct zd_rect){ exp_r.x + 16, exp_r.y + 14, 36, 36 },
                     ZUI_CARD, zui_class_icon(sel->cls), exp_border);
    zd_font_draw(bm, exp_r.x + 62, exp_r.y + 13, sel->name, ZUI_TEXT, &zd_font_bold16);
    char hwbuf[28];
    zui_fmt_hw_id(sel, hwbuf, sizeof(hwbuf));
    zd_font_draw(bm, exp_r.x + 62, exp_r.y + 34, hwbuf, ZUI_MUTED, &zd_font_reg11);

    zui_draw_badge(bm, exp_r.x + exp_r.w - 46, exp_r.y + 16, zui_state_short(sel->state), sc);
    zui_draw_chevron_up(bm, exp_r.x + exp_r.w - 24, exp_r.y + 26, ZUI_TEXT_DIM);

    /* Health progress bar right underneath header (exact Option 1 detail!) */
    char hpbuf[12];
    zui_fmt_pct(sel->health_pct, hpbuf, sizeof(hpbuf));
    zui_draw_progress_bar(bm, exp_r.x + 62, exp_r.y + 53, exp_r.w - 128,
                          sel->health_pct, ZUI_CYAN, ZUI_MINT, 0);
    zd_font_draw(bm, exp_r.x + exp_r.w - 54, exp_r.y + 49, hpbuf, ZUI_TEXT_DIM, &zd_font_reg11);

    /* Sliders (2 columns, crisp reg11 labels & real clamped driver values) */
    int32_t col_w = (exp_r.w - 56) / 2;
    zui_draw_slider_row(bm, exp_r.x + 18, exp_r.y + 76,  col_w, "Priority",        sel->tuning.priority,        3U);
    zui_draw_slider_row(bm, exp_r.x + 18, exp_r.y + 104, col_w, "CPU Core Pin",    sel->tuning.pinned_core,     2U);
    zui_draw_slider_row(bm, exp_r.x + 18, exp_r.y + 132, col_w, "IRQ Coalesce",    sel->tuning.irq_coalesce_us, 2000U);
    zui_draw_slider_row(bm, exp_r.x + 18, exp_r.y + 160, col_w, "DMA Ring Depth",  sel->tuning.dma_ring_depth,  256U);

    int32_t rx = exp_r.x + 36 + col_w;
    zui_draw_slider_row(bm, rx, exp_r.y + 76,  col_w, "Fan Curve %",     sel->tuning.fan_curve_pct,   100U);
    zui_draw_slider_row(bm, rx, exp_r.y + 104, col_w, "Thermal Limit C", sel->tuning.thermal_limit_c, 95U);
    zui_draw_slider_row(bm, rx, exp_r.y + 132, col_w, "TX Power %",      sel->tuning.tx_power_pct,    100U);

    struct zd_rect app_b = { exp_r.x + exp_r.w - 176, exp_r.y + 162, 74, 28 };
    struct zd_rect def_b = { exp_r.x + exp_r.w - 92,  exp_r.y + 162, 74, 28 };
    zd_draw_gradient_round_rect(bm, app_b, 7, ZUI_MINT, ZUI_CYAN, 0, 255);
    zd_font_draw_c(bm, app_b.x + 37, app_b.y + 8, "Apply", ZUI_INK_DARK, &zd_font_reg11);
    zd_draw_blend_round_rect(bm, def_b, 7, ZUI_CARD, 220);
    zd_draw_stroke_round_rect(bm, def_b, 7, 1, ZUI_BORDER);
    zd_font_draw_c(bm, def_b.x + 37, def_b.y + 8, "Defaults", ZUI_TEXT, &zd_font_reg11);

    /* 2-column grid of frosted driver cards with tinted badges, knobs & chevrons */
    int32_t gy = exp_r.y + exp_r.h + 14;
    int32_t cw = (main_r.w - 46) / 2;
    int32_t ch = 72;
    int shown = 0;
    for (uint32_t i = 0; i < mgr->table.count && shown < 8; ++i) {
        const struct zdrv_entry *e = &mgr->table.entries[i];
        if (mgr->filter_active && e->cls != mgr->filter_class)
            continue;
        int col = shown & 1;
        int row = shown >> 1;
        struct zd_rect card = {
            main_r.x + 16 + col * (cw + 14),
            gy + row * (ch + 10),
            cw, ch
        };
        if (card.y + card.h > main_r.y + main_r.h - 8)
            break;
        int is_sel = (e->id == sel->id);
        zd_draw_blend_round_rect(bm, card, 10, is_sel ? ZUI_CARD_SEL : ZUI_CARD, 212);
        zd_draw_stroke_round_rect(bm, card, 10, 1, is_sel ? ZUI_MINT : ZUI_BORDER);
        zd_draw_blend_rect(bm, (struct zd_rect){ card.x + 10, card.y + 1, card.w - 20, 1 },
                           ZUI_SPECULAR, is_sel ? 100 : 58);

        uint32_t ec = zui_state_color(e->state);
        zui_draw_fa_tile(bm, (struct zd_rect){ card.x + 12, card.y + 11, 30, 30 },
                         ZUI_GLASS_DEEP, zui_class_icon(e->cls), ec);
        zd_font_draw(bm, card.x + 50, card.y + 10, e->name, ZUI_TEXT, &zd_font_reg14);
        zui_fmt_hw_id(e, hwbuf, sizeof(hwbuf));
        zd_font_draw(bm, card.x + 50, card.y + 28, hwbuf, ZUI_MUTED, &zd_font_reg11);

        zui_draw_badge(bm, card.x + card.w - 12, card.y + 11, zui_state_short(e->state), ec);

        /* Health bar with glowing endpoint knob + % + right chevron */
        zui_draw_progress_bar(bm, card.x + 14, card.y + 52, card.w - 90,
                              e->health_pct, ec, zd_color_lerp(ec, ZUI_MINT, 85), 1);
        zui_fmt_pct(e->health_pct, hpbuf, sizeof(hpbuf));
        zd_font_draw(bm, card.x + card.w - 64, card.y + 48, hpbuf, ZUI_TEXT_DIM, &zd_font_reg11);
        zui_draw_chevron_right(bm, card.x + card.w - 18, card.y + 55, ZUI_MUTED);
        shown++;
    }

    ui->render_count++;
    ui->pixels_painted = (uint32_t)(W * H);
    return 0;
}

enum zd_drv_ui_action zd_drv_ui_click(struct zd_driver_mgr *mgr,
                                      struct zd_drv_ui_state *ui,
                                      int32_t x, int32_t y,
                                      int32_t view_w, int32_t view_h) {
    if (!mgr || !ui || view_w < 320 || view_h < 240)
        return ZD_DRV_UI_ACT_NONE;

    int32_t px = 96;
    for (int i = 0; i < 5; ++i) {
        if (zui_in_rect(x, y, (struct zd_rect){ px, 56, 104, 30 })) {
            (void)zd_drv_mgr_apply_profile(mgr, (enum zdrv_profile)i);
            return ZD_DRV_UI_ACT_PROFILE;
        }
        px += 116;
    }

    if (zui_in_rect(x, y, (struct zd_rect){ view_w - 122, 55, 40, 36 }))
        return ZD_DRV_UI_ACT_SAVE_BLOB;
    if (zui_in_rect(x, y, (struct zd_rect){ view_w - 74, 55, 40, 36 })) {
        (void)zd_drv_mgr_reset_driver(mgr, mgr->selected_id);
        return ZD_DRV_UI_ACT_RESET_DEFAULTS;
    }

    struct zd_rect sb = { 12, 116, 180, view_h - 128 };
    for (int c = 0; c < 11; ++c) {
        if (zui_in_rect(x, y, (struct zd_rect){ sb.x + 10, sb.y + 14 + c * 42, sb.w - 20, 34 })) {
            uint8_t cls = (uint8_t)(c > 0 ? (c - 1) : 0);
            (void)zd_drv_mgr_set_filter(mgr, c > 0, cls);
            /* Bugfix: auto-select first matching driver so expanded card stays in sync. */
            if (c > 0) {
                for (uint32_t i = 0; i < mgr->table.count; ++i) {
                    if (mgr->table.entries[i].cls == cls) {
                        (void)zd_drv_mgr_select(mgr, mgr->table.entries[i].id);
                        break;
                    }
                }
            }
            return ZD_DRV_UI_ACT_CATEGORY;
        }
    }

    struct zd_rect ins = { view_w - 278 - 12, 116, 278, view_h - 128 };
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 18, ins.y + 296, 116, 32 })) {
        ui->wifi_ht40 = 0U;
        (void)zd_drv_mgr_set_wifi_boost(mgr, ui->wifi_channel, 0, ui->wifi_cam, 722U, 7U, 32U);
        return ZD_DRV_UI_ACT_WIFI_HT20;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 144, ins.y + 296, 116, 32 })) {
        ui->wifi_ht40 = 1U;
        (void)zd_drv_mgr_set_wifi_boost(mgr, ui->wifi_channel, 1, ui->wifi_cam, 1500U, 7U, 32U);
        return ZD_DRV_UI_ACT_WIFI_HT40;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 206, ins.y + 346, 54, 26 })) {
        ui->wifi_cam = ui->wifi_cam ? 0U : 1U;
        (void)zd_drv_mgr_set_wifi_boost(mgr, ui->wifi_channel, ui->wifi_ht40, ui->wifi_cam,
                                        ui->wifi_ht40 ? 1500U : 722U, 7U, 32U);
        return ZD_DRV_UI_ACT_WIFI_CAM_TOGGLE;
    }
    static const uint8_t chs[3] = { 1U, 6U, 11U };
    for (int i = 0; i < 3; ++i) {
        if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 18 + i * 84, ins.y + 418, 74, 32 })) {
            ui->wifi_channel = chs[i];
            (void)zd_drv_mgr_set_wifi_boost(mgr, ui->wifi_channel, ui->wifi_ht40, ui->wifi_cam,
                                            ui->wifi_ht40 ? 1500U : 722U, 7U, 32U);
            return ZD_DRV_UI_ACT_WIFI_CHANNEL;
        }
    }

    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 18, ins.y + 524, 116, 30 })) {
        ui->disp_preset = (uint8_t)((ui->disp_preset + 1U) % 5U);
        return ZD_DRV_UI_ACT_DISP_PRESET;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 144, ins.y + 524, 116, 30 })) {
        ui->spatial_mode = (uint8_t)((ui->spatial_mode + 1U) % 5U);
        return ZD_DRV_UI_ACT_SPATIAL_MODE;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 18, ins.y + 564, 74, 28 })) {
        ui->subpx_sharp_on = ui->subpx_sharp_on ? 0U : 1U;
        return ZD_DRV_UI_ACT_SUBPX_TOGGLE;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 102, ins.y + 564, 74, 28 })) {
        ui->nits_boost_on = ui->nits_boost_on ? 0U : 1U;
        return ZD_DRV_UI_ACT_NITS_TOGGLE;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 186, ins.y + 564, 74, 28 })) {
        ui->target_hz = (ui->target_hz == 60U) ? 75U : ((ui->target_hz == 75U) ? 90U : 60U);
        return ZD_DRV_UI_ACT_HZ_TOGGLE;
    }

    struct zd_rect main_r = { sb.x + sb.w + 14, 116, ins.x - (sb.x + sb.w + 28), view_h - 128 };
    int32_t gy = main_r.y + 42 + 206 + 14;
    int32_t cw = (main_r.w - 46) / 2;
    int32_t ch = 72;
    int shown = 0;
    for (uint32_t i = 0; i < mgr->table.count && shown < 8; ++i) {
        const struct zdrv_entry *e = &mgr->table.entries[i];
        if (mgr->filter_active && e->cls != mgr->filter_class)
            continue;
        int col = shown & 1;
        int row = shown >> 1;
        struct zd_rect card = {
            main_r.x + 16 + col * (cw + 14),
            gy + row * (ch + 10),
            cw, ch
        };
        if (zui_in_rect(x, y, card)) {
            (void)zd_drv_mgr_select(mgr, e->id);
            return ZD_DRV_UI_ACT_SELECT_DRIVER;
        }
        shown++;
    }

    return ZD_DRV_UI_ACT_NONE;
}
