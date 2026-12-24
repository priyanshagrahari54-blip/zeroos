#include <zeroos/desktop/driver_mgr_ui.h>
#include <zeroos/desktop/draw.h>

/* Option 1 approved palette (dark glassmorphic slate-charcoal + cyan/emerald). */
#define ZUI_BG_TOP        0x0C1319U
#define ZUI_BG_BOT        0x152029U
#define ZUI_GLASS         0x1B262EU
#define ZUI_CARD          0x212E37U
#define ZUI_CARD_SEL      0x1A3234U
#define ZUI_BORDER        0x344B57U
#define ZUI_BORDER_SOFT   0x283943U
#define ZUI_ACCENT        0x52F2C6U
#define ZUI_ACCENT_DARK   0x123C34U
#define ZUI_CYAN          0x38D9F5U
#define ZUI_TEXT          0xEDF6F9U
#define ZUI_MUTED         0x8DA3B0U
#define ZUI_OK            0x2ECC71U
#define ZUI_INFO          0x3498DBU
#define ZUI_WARN          0xF39C12U
#define ZUI_DANGER        0xE74C3CU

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

static void zui_fmt_hw_id(const struct zdrv_entry *e, char *buf, uint32_t cap) {
    static const char hx[] = "0123456789ABCDEF";
    const char *pfx = (e->cls == ZDRV_CLS_AUDIO) ? "HDA " :
                      (e->cls == ZDRV_CLS_THERMAL) ? "ACPI " :
                      (e->cls == ZDRV_CLS_BLUETOOTH) ? "USB " : "PCI ";
    uint32_t i = 0;
    while (pfx[i] && i + 1U < cap) { buf[i] = pfx[i]; ++i; }
    if (e->vendor_id == 0U && e->device_id == 0U) {
        const char *auto_s = (e->cls == ZDRV_CLS_DRM) ? "W3C-EME" : "AUTO";
        for (uint32_t j = 0; auto_s[j] && i + 1U < cap; ++j) buf[i++] = auto_s[j];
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

/* Pure-integer antialiased squircle tile using full Font Awesome atlas. */
static void zui_draw_fa_tile(struct zd_bitmap *bm, struct zd_rect r,
                             uint32_t bg, enum zd_draw_icon icon, uint32_t fg) {
    int32_t radius = (r.w * 26) / 100;
    zd_draw_gradient_round_rect(bm, r, radius,
                                zd_color_lerp(bg, 0xFFFFFFU, 22), bg, 1, 255);
    zd_draw_stroke_round_rect(bm, r, radius, 1, ZUI_BORDER_SOFT);
    int32_t sz = (r.w >= 34) ? 20 : 16;
    zd_icon_draw(bm, r.x + r.w / 2, r.y + r.h / 2, sz, icon, fg);
}

/* Pure-integer open-bottom arc gauge (zero triangle cutout seam!).
 * 73 precomputed unit-circle points spanning 135 deg -> 405 deg (270 deg sweep)
 * in Q8 fixed-point (-256..256), clockwise on screen (+y down). */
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
        zd_draw_ring(bm, cx, cy, r, thick, 0x1E2F38U);
        zd_draw_ring(bm, cx, cy, r, thick - 1, zd_color_lerp(c0, c1, (uint8_t)(pct * 2U)));
        return;
    }

    /* Full 270 deg track first, then glowing filled percentage sweep */
    for (int i = 0; i < 73; ++i) {
        int32_t px = cx + (arc_cos[i] * r) / 256;
        int32_t py = cy + (arc_sin[i] * r) / 256;
        zd_draw_fill_circle(bm, px, py, dot_r, 0x1E2F38U);
    }
    int32_t max_i = (int32_t)((pct * 72U) / 100U);
    if (max_i > 72) max_i = 72;
    for (int i = 0; i <= max_i; ++i) {
        int32_t px = cx + (arc_cos[i] * r) / 256;
        int32_t py = cy + (arc_sin[i] * r) / 256;
        uint32_t col = zd_color_lerp(c0, c1, (uint8_t)((i * 255) / 72));
        zd_draw_fill_circle(bm, px, py, dot_r, col);
    }
}

static void zui_draw_slider_row(struct zd_bitmap *bm, int32_t x, int32_t y,
                                int32_t w, const char *label, uint32_t val,
                                uint32_t max_val) {
    char vbuf[16];
    zd_draw_text(bm, x, y, label, ZUI_MUTED, 1);
    int32_t bx = x + 132;
    int32_t bw = w - 180;
    if (bw < 32) bw = 32;
    zd_draw_fill_pill(bm, (struct zd_rect){ bx, y + 2, bw, 6 }, 0x141F27U);
    uint32_t fill = (max_val > 0U) ? (uint32_t)((val * (uint32_t)bw) / max_val) : 0U;
    if (fill > (uint32_t)bw) fill = (uint32_t)bw;
    if (fill >= 4U)
        zd_draw_gradient_pill(bm, (struct zd_rect){ bx, y + 2, (int32_t)fill, 6 },
                              ZUI_CYAN, ZUI_ACCENT, 0);
    zd_draw_fill_circle(bm, bx + (int32_t)fill, y + 5, 6, ZUI_BG_TOP);
    zd_draw_fill_circle(bm, bx + (int32_t)fill, y + 5, 4, ZUI_TEXT);
    zui_fmt_u32(val, vbuf, sizeof(vbuf));
    zd_draw_text(bm, x + w - 36, y, vbuf, ZUI_TEXT, 1);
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

    /* 1. Glassmorphic backdrop with multi-point emerald/cyan ambient light */
    zd_draw_gradient_round_rect(bm, full, 0, ZUI_BG_TOP, ZUI_BG_BOT, 1, 255);
    zd_draw_radial_glow(bm, W / 3, 68, 250, ZUI_ACCENT, 28);
    zd_draw_radial_glow(bm, W - 160, 290, 210, ZUI_CYAN, 18);

    /* 2. Top bar (Profile pills + glowing Perf Score ring + Save/Reset) */
    struct zd_rect top_r = { 12, 10, W - 24, 92 };
    zd_draw_soft_shadow(bm, top_r, 12, 6, 40);
    zd_draw_blend_round_rect(bm, top_r, 12, ZUI_GLASS, 228);
    zd_draw_stroke_round_rect(bm, top_r, 12, 1, ZUI_BORDER);
    zd_icon_draw(bm, 34, 30, 16, ZD_ICON_CHIP, ZUI_ACCENT);
    zd_draw_text(bm, 52, 22, "ZeroOS Driver Manager Pro", ZUI_TEXT, 2);

    static const char *prof_names[5] = { "ECO", "BALANCED", "TURBO", "MEDIA", "GAMING" };
    int32_t px = 96;
    for (int i = 0; i < 5; ++i) {
        struct zd_rect pill = { px, 56, 104, 30 };
        int sel = (mgr->table.active_profile == (uint8_t)i);
        if (sel) {
            zd_draw_radial_glow(bm, pill.x + pill.w / 2, pill.y + pill.h / 2, 54, ZUI_ACCENT, 58);
            zd_draw_gradient_pill(bm, pill, ZUI_ACCENT, ZUI_CYAN, 0);
            zd_draw_text(bm, pill.x + 22, pill.y + 11, prof_names[i], ZUI_BG_TOP, 1);
        } else {
            zd_draw_fill_pill(bm, pill, ZUI_CARD);
            zd_draw_stroke_round_rect(bm, pill, 15, 1, ZUI_BORDER_SOFT);
            zd_draw_text(bm, pill.x + 22, pill.y + 11, prof_names[i], ZUI_MUTED, 1);
        }
        px += 116;
    }

    /* Perf Score glowing ring */
    int32_t gx = W - 294;
    zd_draw_radial_glow(bm, gx, 64, 42, ZUI_ACCENT, 40);
    zui_draw_arc_gauge(bm, gx, 64, 28, 5, mgr->perf_score_pct, ZUI_CYAN, ZUI_ACCENT, 0);
    char sbuf[16];
    zui_fmt_u32(mgr->perf_score_pct, sbuf, sizeof(sbuf));
    zd_draw_text(bm, gx - 10, 60, sbuf, ZUI_TEXT, 1);
    zd_draw_text(bm, gx + 40, 60, "Perf Score", ZUI_MUTED, 1);

    /* Save / Reset icon buttons */
    struct zd_rect btn_save = { W - 122, 48, 40, 36 };
    struct zd_rect btn_rst  = { W - 74,  48, 40, 36 };
    zd_draw_fill_round_rect(bm, btn_save, 8, ZUI_CARD);
    zd_draw_stroke_round_rect(bm, btn_save, 8, 1, ZUI_BORDER);
    zd_icon_draw(bm, btn_save.x + 20, btn_save.y + 18, 16, ZD_ICON_DOWNLOAD, ZUI_TEXT);
    zd_draw_fill_round_rect(bm, btn_rst, 8, ZUI_CARD);
    zd_draw_stroke_round_rect(bm, btn_rst, 8, 1, ZUI_BORDER);
    zd_icon_draw(bm, btn_rst.x + 20, btn_rst.y + 18, 16, ZD_ICON_GEAR, ZUI_TEXT);

    /* 3. Left sidebar (All + 10 driver categories with crisp vector icons) */
    int32_t sb_w = 180;
    struct zd_rect sb = { 12, 116, sb_w, H - 128 };
    zd_draw_soft_shadow(bm, sb, 12, 5, 36);
    zd_draw_blend_round_rect(bm, sb, 12, ZUI_GLASS, 228);
    zd_draw_stroke_round_rect(bm, sb, 12, 1, ZUI_BORDER);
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
            zd_draw_fill_round_rect(bm, item, 8, ZUI_CARD_SEL);
            zd_draw_stroke_round_rect(bm, item, 8, 1, ZUI_BORDER_SOFT);
            zd_draw_fill_round_rect(bm, (struct zd_rect){ item.x + 2, item.y + 6, 4, 22 }, 2, ZUI_ACCENT);
            zd_icon_draw(bm, item.x + 22, item.y + 17, 16, ic, ZUI_ACCENT);
            zd_draw_text(bm, item.x + 40, item.y + 13, cat_names[c], ZUI_TEXT, 1);
        } else {
            zd_icon_draw(bm, item.x + 22, item.y + 17, 16, ic, ZUI_MUTED);
            zd_draw_text(bm, item.x + 40, item.y + 13, cat_names[c], ZUI_MUTED, 1);
        }
    }

    /* 4. Right Inspector (Wi-Fi 802.11n + Display/Spatial Pro controls) */
    int32_t ins_w = 278;
    struct zd_rect ins = { W - ins_w - 12, 116, ins_w, H - 128 };
    zd_draw_soft_shadow(bm, ins, 12, 5, 36);
    zd_draw_blend_round_rect(bm, ins, 12, ZUI_GLASS, 228);
    zd_draw_stroke_round_rect(bm, ins, 12, 1, ZUI_BORDER);
    zd_draw_text(bm, ins.x + 18, ins.y + 16, "Inspector", ZUI_MUTED, 1);
    zd_draw_text(bm, ins.x + 18, ins.y + 38, "Broadcom BCM4313", ZUI_TEXT, 2);
    const struct zdrv_entry *wifi = zdrv_find_by_id_const(&mgr->table, ZDRV_WIFI_BCM4313);
    if (wifi) {
        uint32_t wc = zui_state_color(wifi->state);
        zd_draw_fill_pill(bm, (struct zd_rect){ ins.x + 18, ins.y + 64, 118, 22 }, 0x152127U);
        zd_draw_fill_circle(bm, ins.x + 30, ins.y + 75, 4, wc);
        zd_draw_text(bm, ins.x + 40, ins.y + 71, zdrv_state_label(wifi->state), wc, 1);
    }

    /* Open-arc glowing Wi-Fi PHY Speed Gauge */
    int32_t wcx = ins.x + ins.w / 2;
    int32_t wcy = ins.y + 174;
    zd_draw_radial_glow(bm, wcx, wcy, 92, ZUI_ACCENT, 34);
    zui_draw_arc_gauge(bm, wcx, wcy, 68, 9, ui->wifi_ht40 ? 95U : 65U,
                       ZUI_CYAN, ZUI_ACCENT, 1);
    zd_draw_fill_pill(bm, (struct zd_rect){ wcx - 26, wcy - 28, 52, 20 }, ZUI_ACCENT_DARK);
    zd_draw_stroke_round_rect(bm, (struct zd_rect){ wcx - 26, wcy - 28, 52, 20 }, 10, 1, ZUI_ACCENT);
    zd_draw_text(bm, wcx - 16, wcy - 22, "MCS7", ZUI_ACCENT, 1);
    zd_draw_text(bm, wcx - 32, wcy + 2, ui->wifi_ht40 ? "150 Mbps" : "72.2 Mbps", ZUI_TEXT, 1);

    /* Channel Width HT20 / HT40 */
    zd_draw_text(bm, ins.x + 18, ins.y + 276, "Channel Width", ZUI_MUTED, 1);
    struct zd_rect ht20_r = { ins.x + 18,  ins.y + 296, 116, 32 };
    struct zd_rect ht40_r = { ins.x + 144, ins.y + 296, 116, 32 };
    zd_draw_fill_round_rect(bm, ht20_r, 8, ui->wifi_ht40 ? ZUI_CARD : ZUI_ACCENT);
    zd_draw_text(bm, ht20_r.x + 38, ht20_r.y + 12, "HT20", ui->wifi_ht40 ? ZUI_MUTED : ZUI_BG_TOP, 1);
    zd_draw_fill_round_rect(bm, ht40_r, 8, ui->wifi_ht40 ? ZUI_ACCENT : ZUI_CARD);
    zd_draw_text(bm, ht40_r.x + 38, ht40_r.y + 12, "HT40", ui->wifi_ht40 ? ZUI_BG_TOP : ZUI_MUTED, 1);

    /* CAM Low-Latency switch */
    zd_draw_text(bm, ins.x + 18, ins.y + 354, "CAM Low-Latency", ZUI_MUTED, 1);
    struct zd_rect cam_r = { ins.x + 206, ins.y + 346, 54, 26 };
    zd_draw_fill_pill(bm, cam_r, ui->wifi_cam ? ZUI_OK : 0x2F3F48U);
    zd_draw_fill_circle(bm, ui->wifi_cam ? (cam_r.x + cam_r.w - 13) : (cam_r.x + 13), cam_r.y + 13, 10, ZUI_TEXT);

    /* Channel 1 / 6 / 11 */
    zd_draw_text(bm, ins.x + 18, ins.y + 398, "Channel", ZUI_MUTED, 1);
    static const uint8_t chs[3] = { 1U, 6U, 11U };
    static const char *ch_lbl[3] = { "1", "6", "11" };
    for (int i = 0; i < 3; ++i) {
        struct zd_rect cr = { ins.x + 18 + i * 84, ins.y + 418, 74, 32 };
        int on = (ui->wifi_channel == chs[i]);
        zd_draw_fill_round_rect(bm, cr, 8, on ? ZUI_ACCENT : ZUI_CARD);
        zd_draw_text(bm, cr.x + 30, cr.y + 12, ch_lbl[i], on ? ZUI_BG_TOP : ZUI_MUTED, 1);
    }

    /* Bottom mini cards: Band + Signal */
    struct zd_rect bcard = { ins.x + 18,  ins.y + 464, 116, 48 };
    struct zd_rect scard = { ins.x + 144, ins.y + 464, 116, 48 };
    zd_draw_fill_round_rect(bm, bcard, 8, ZUI_CARD);
    zd_draw_stroke_round_rect(bm, bcard, 8, 1, ZUI_BORDER_SOFT);
    zd_draw_text(bm, bcard.x + 10, bcard.y + 8,  "Band", ZUI_MUTED, 1);
    zd_draw_text(bm, bcard.x + 10, bcard.y + 26, "2.4 GHz", ZUI_TEXT, 1);
    zd_draw_fill_round_rect(bm, scard, 8, ZUI_CARD);
    zd_draw_stroke_round_rect(bm, scard, 8, 1, ZUI_BORDER_SOFT);
    zd_draw_text(bm, scard.x + 10, scard.y + 8,  "Signal", ZUI_MUTED, 1);
    zd_draw_text(bm, scard.x + 10, scard.y + 26, "-48 dBm", ZUI_TEXT, 1);

    /* Display (IPS-LUT / Sharp / Nits+ / 60-90Hz) & ZeroSpatial 3D Atmos-Style */
    static const char *disp_lbl[5] = { "STD", "IPS-LUT", "sRGB", "NIGHT", "BRIGHT" };
    static const char *sp_lbl[5]   = { "OFF", "WIDE", "3D-ATM*", "HRTF", "VOICE" };
    struct zd_rect d_btn = { ins.x + 18,  ins.y + 524, 116, 30 };
    struct zd_rect s_btn = { ins.x + 144, ins.y + 524, 116, 30 };
    zd_draw_fill_round_rect(bm, d_btn, 7, ZUI_ACCENT_DARK);
    zd_draw_stroke_round_rect(bm, d_btn, 7, 1, ZUI_ACCENT);
    zd_draw_text(bm, d_btn.x + 14, d_btn.y + 11, disp_lbl[ui->disp_preset % 5U], ZUI_ACCENT, 1);
    zd_draw_fill_round_rect(bm, s_btn, 7, ZUI_CARD_SEL);
    zd_draw_stroke_round_rect(bm, s_btn, 7, 1, ZUI_CYAN);
    zd_draw_text(bm, s_btn.x + 12, s_btn.y + 11, sp_lbl[ui->spatial_mode % 5U], ZUI_CYAN, 1);

    struct zd_rect p_btn = { ins.x + 18,  ins.y + 564, 74, 28 };
    struct zd_rect n_btn = { ins.x + 102, ins.y + 564, 74, 28 };
    struct zd_rect h_btn = { ins.x + 186, ins.y + 564, 74, 28 };
    zd_draw_fill_round_rect(bm, p_btn, 6, ui->subpx_sharp_on ? ZUI_ACCENT : ZUI_CARD);
    zd_draw_text(bm, p_btn.x + 10, p_btn.y + 10, "SHARP", ui->subpx_sharp_on ? ZUI_BG_TOP : ZUI_MUTED, 1);
    zd_draw_fill_round_rect(bm, n_btn, 6, ui->nits_boost_on ? ZUI_ACCENT : ZUI_CARD);
    zd_draw_text(bm, n_btn.x + 12, n_btn.y + 10, "NITS+", ui->nits_boost_on ? ZUI_BG_TOP : ZUI_MUTED, 1);
    const char *hz_lbl = (ui->target_hz >= 90U) ? "90Hz*" : ((ui->target_hz >= 75U) ? "75Hz*" : "60Hz");
    zd_draw_fill_round_rect(bm, h_btn, 6, ui->target_hz > 60U ? ZUI_WARN : ZUI_CARD);
    zd_draw_text(bm, h_btn.x + 12, h_btn.y + 10, hz_lbl, ui->target_hz > 60U ? ZUI_BG_TOP : ZUI_TEXT, 1);
    zd_draw_text(bm, ins.x + 18, ins.y + 604,
                 ui->subpx_sharp_on ? "118 PPI* / 200 nits TN" : "100.4 PPI / 200 nits TN",
                 ZUI_MUTED, 1);

    /* 5. Main Driver Panel (expanded selected card + verified G560 grid) */
    struct zd_rect main_r = { sb.x + sb.w + 14, 116, ins.x - (sb.x + sb.w + 28), H - 128 };
    zd_draw_soft_shadow(bm, main_r, 12, 5, 36);
    zd_draw_blend_round_rect(bm, main_r, 12, ZUI_GLASS, 228);
    zd_draw_stroke_round_rect(bm, main_r, 12, 1, ZUI_BORDER);
    zd_draw_text(bm, main_r.x + 18, main_r.y + 16, "Verified Lenovo G560 (20042) Drivers", ZUI_TEXT, 1);

    /* Expanded selected driver tuning card */
    const struct zdrv_entry *sel = zdrv_find_by_id_const(&mgr->table, mgr->selected_id);
    if (!sel) sel = &mgr->table.entries[0];
    struct zd_rect exp_r = { main_r.x + 16, main_r.y + 42, main_r.w - 32, 206 };
    zd_draw_fill_round_rect(bm, exp_r, 10, ZUI_CARD_SEL);
    zd_draw_stroke_round_rect(bm, exp_r, 10, 1, ZUI_ACCENT);
    zui_draw_fa_tile(bm, (struct zd_rect){ exp_r.x + 16, exp_r.y + 14, 36, 36 },
                     ZUI_CARD, zui_class_icon(sel->cls), ZUI_ACCENT);
    zd_draw_text(bm, exp_r.x + 60, exp_r.y + 14, sel->name, ZUI_TEXT, 2);
    char hwbuf[24];
    zui_fmt_hw_id(sel, hwbuf, sizeof(hwbuf));
    zd_draw_text(bm, exp_r.x + 60, exp_r.y + 38, hwbuf, ZUI_MUTED, 1);

    uint32_t sc = zui_state_color(sel->state);
    zd_draw_fill_pill(bm, (struct zd_rect){ exp_r.x + exp_r.w - 134, exp_r.y + 14, 114, 22 }, 0x152127U);
    zd_draw_fill_circle(bm, exp_r.x + exp_r.w - 122, exp_r.y + 25, 4, sc);
    zd_draw_text(bm, exp_r.x + exp_r.w - 110, exp_r.y + 21, zdrv_state_label(sel->state), sc, 1);

    /* Sliders (2 columns, clamped real driver tuning values) */
    int32_t col_w = (exp_r.w - 56) / 2;
    zui_draw_slider_row(bm, exp_r.x + 18, exp_r.y + 68,  col_w, "Priority",        sel->tuning.priority,        3U);
    zui_draw_slider_row(bm, exp_r.x + 18, exp_r.y + 98,  col_w, "CPU Core Pin",    sel->tuning.pinned_core,     2U);
    zui_draw_slider_row(bm, exp_r.x + 18, exp_r.y + 128, col_w, "IRQ Coalesce",    sel->tuning.irq_coalesce_us, 2000U);
    zui_draw_slider_row(bm, exp_r.x + 18, exp_r.y + 158, col_w, "DMA Ring Depth",  sel->tuning.dma_ring_depth,  256U);

    int32_t rx = exp_r.x + 36 + col_w;
    zui_draw_slider_row(bm, rx, exp_r.y + 68,  col_w, "Fan Curve %",     sel->tuning.fan_curve_pct,   100U);
    zui_draw_slider_row(bm, rx, exp_r.y + 98,  col_w, "Thermal Limit C", sel->tuning.thermal_limit_c, 95U);
    zui_draw_slider_row(bm, rx, exp_r.y + 128, col_w, "TX Power %",      sel->tuning.tx_power_pct,    100U);

    struct zd_rect app_b = { exp_r.x + exp_r.w - 178, exp_r.y + 162, 74, 28 };
    struct zd_rect def_b = { exp_r.x + exp_r.w - 94,  exp_r.y + 162, 74, 28 };
    zd_draw_fill_round_rect(bm, app_b, 6, ZUI_ACCENT);
    zd_draw_text(bm, app_b.x + 18, app_b.y + 10, "Apply", ZUI_BG_TOP, 1);
    zd_draw_fill_round_rect(bm, def_b, 6, ZUI_CARD);
    zd_draw_stroke_round_rect(bm, def_b, 6, 1, ZUI_BORDER);
    zd_draw_text(bm, def_b.x + 8, def_b.y + 10, "Defaults", ZUI_TEXT, 1);

    /* 2-column grid of verified driver cards with icons + real PCI IDs */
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
        zd_draw_fill_round_rect(bm, card, 10, (e->id == sel->id) ? ZUI_CARD_SEL : ZUI_CARD);
        zd_draw_stroke_round_rect(bm, card, 10, 1, (e->id == sel->id) ? ZUI_ACCENT : ZUI_BORDER_SOFT);
        zui_draw_fa_tile(bm, (struct zd_rect){ card.x + 10, card.y + 10, 30, 30 },
                         0x162229U, zui_class_icon(e->cls), zui_state_color(e->state));
        zd_draw_text(bm, card.x + 46, card.y + 10, e->name, ZUI_TEXT, 1);
        zui_fmt_hw_id(e, hwbuf, sizeof(hwbuf));
        zd_draw_text(bm, card.x + 46, card.y + 26, hwbuf, ZUI_MUTED, 1);

        uint32_t ec = zui_state_color(e->state);
        zd_draw_fill_circle(bm, card.x + card.w - 92, card.y + 15, 4, ec);
        zd_draw_text(bm, card.x + card.w - 82, card.y + 11, zdrv_state_label(e->state), ec, 1);

        /* Health bar */
        int32_t hb_w = card.w - 64;
        zd_draw_fill_pill(bm, (struct zd_rect){ card.x + 12, card.y + 50, hb_w, 6 }, 0x152028U);
        int32_t hfill = (int32_t)((e->health_pct * (uint32_t)hb_w) / 100U);
        if (hfill >= 4)
            zd_draw_fill_pill(bm, (struct zd_rect){ card.x + 12, card.y + 50, hfill, 6 }, ec);
        char hp[12];
        zui_fmt_u32(e->health_pct, hp, sizeof(hp));
        zd_draw_text(bm, card.x + card.w - 40, card.y + 49, hp, ZUI_MUTED, 1);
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

    if (zui_in_rect(x, y, (struct zd_rect){ view_w - 122, 48, 40, 36 }))
        return ZD_DRV_UI_ACT_SAVE_BLOB;
    if (zui_in_rect(x, y, (struct zd_rect){ view_w - 74, 48, 40, 36 })) {
        (void)zd_drv_mgr_reset_driver(mgr, mgr->selected_id);
        return ZD_DRV_UI_ACT_RESET_DEFAULTS;
    }

    struct zd_rect sb = { 12, 116, 180, view_h - 128 };
    for (int c = 0; c < 11; ++c) {
        if (zui_in_rect(x, y, (struct zd_rect){ sb.x + 10, sb.y + 14 + c * 42, sb.w - 20, 34 })) {
            (void)zd_drv_mgr_set_filter(mgr, c > 0, (uint8_t)(c > 0 ? (c - 1) : 0));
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
        struct zd_rect card = {
            main_r.x + 16 + (shown & 1) * (cw + 14),
            gy + (shown >> 1) * (ch + 10),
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
