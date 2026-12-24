#include <zeroos/desktop/driver_mgr_ui.h>
#include <zeroos/desktop/draw.h>

/* Option 1 approved palette (dark glassmorphic slate-charcoal + cyan/emerald). */
#define ZUI_BG_TOP        0x0F171EU
#define ZUI_BG_BOT        0x18232CU
#define ZUI_GLASS         0x1D2830U
#define ZUI_CARD          0x222F38U
#define ZUI_CARD_SEL      0x1E3336U
#define ZUI_BORDER        0x344854U
#define ZUI_ACCENT        0x52F2C6U
#define ZUI_ACCENT_DARK   0x123C34U
#define ZUI_CYAN          0x38D9F5U
#define ZUI_TEXT          0xEAF4F7U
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

static void zui_fmt_hex4(uint16_t v, char *buf) {
    static const char hx[] = "0123456789ABCDEF";
    buf[0] = hx[(v >> 12) & 0xFU];
    buf[1] = hx[(v >> 8) & 0xFU];
    buf[2] = hx[(v >> 4) & 0xFU];
    buf[3] = hx[v & 0xFU];
    buf[4] = 0;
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

static void zui_draw_slider_row(struct zd_bitmap *bm, int32_t x, int32_t y,
                                int32_t w, const char *label, uint32_t val,
                                uint32_t max_val) {
    char vbuf[16];
    zd_draw_text(bm, x, y, label, ZUI_MUTED, 1);
    int32_t bx = x + 130;
    int32_t bw = w - 178;
    if (bw < 32) bw = 32;
    zd_draw_fill_pill(bm, (struct zd_rect){ bx, y + 2, bw, 6 }, 0x152028U);
    uint32_t fill = (max_val > 0U) ? (uint32_t)((val * (uint32_t)bw) / max_val) : 0U;
    if (fill > (uint32_t)bw) fill = (uint32_t)bw;
    if (fill >= 4U)
        zd_draw_gradient_pill(bm, (struct zd_rect){ bx, y + 2, (int32_t)fill, 6 },
                              ZUI_CYAN, ZUI_ACCENT, 0);
    zd_draw_fill_circle(bm, bx + (int32_t)fill, y + 5, 5, ZUI_TEXT);
    zui_fmt_u32(val, vbuf, sizeof(vbuf));
    zd_draw_text(bm, x + w - 38, y, vbuf, ZUI_TEXT, 1);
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

    /* 1. Glassmorphic backdrop with subtle emerald glow */
    zd_draw_gradient_round_rect(bm, full, 0, ZUI_BG_TOP, ZUI_BG_BOT, 1, 255);
    zd_draw_radial_glow(bm, W / 3, 72, 220, ZUI_ACCENT, 26);

    /* 2. Top bar (Profile pills + Perf Score ring + Save/Reset) */
    zd_draw_blend_round_rect(bm, (struct zd_rect){ 12, 10, W - 24, 92 }, 12, ZUI_GLASS, 220);
    zd_draw_stroke_round_rect(bm, (struct zd_rect){ 12, 10, W - 24, 92 }, 12, 1, ZUI_BORDER);
    zd_icon_draw(bm, 36, 30, 16, ZD_ICON_CHIP, ZUI_ACCENT);
    zd_draw_text(bm, 54, 22, "ZeroOS Driver Manager Pro", ZUI_TEXT, 2);

    static const char *prof_names[5] = { "ECO", "BALANCED", "TURBO", "MEDIA", "GAMING" };
    int32_t px = 96;
    for (int i = 0; i < 5; ++i) {
        struct zd_rect pill = { px, 56, 104, 30 };
        int sel = (mgr->table.active_profile == (uint8_t)i);
        if (sel) {
            zd_draw_radial_glow(bm, pill.x + pill.w / 2, pill.y + pill.h / 2, 46, ZUI_ACCENT, 48);
            zd_draw_gradient_pill(bm, pill, ZUI_ACCENT, ZUI_CYAN, 0);
            zd_draw_text(bm, pill.x + 22, pill.y + 11, prof_names[i], ZUI_BG_TOP, 1);
        } else {
            zd_draw_fill_pill(bm, pill, ZUI_CARD);
            zd_draw_stroke_round_rect(bm, pill, 15, 1, ZUI_BORDER);
            zd_draw_text(bm, pill.x + 22, pill.y + 11, prof_names[i], ZUI_MUTED, 1);
        }
        px += 116;
    }

    /* Perf score ring */
    int32_t gx = W - 290;
    zd_draw_ring(bm, gx, 64, 28, 5, 0x203038U);
    zd_draw_ring(bm, gx, 64, 28, 4, ZUI_ACCENT);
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

    /* 3. Left sidebar (All + 10 driver categories) */
    int32_t sb_w = 176;
    struct zd_rect sb = { 12, 116, sb_w, H - 128 };
    zd_draw_blend_round_rect(bm, sb, 12, ZUI_GLASS, 220);
    zd_draw_stroke_round_rect(bm, sb, 12, 1, ZUI_BORDER);
    static const char *cat_names[11] = {
        "All", "Display", "Audio", "Network", "Bluetooth", "USB",
        "Input", "Storage", "Thermal", "Media", "DRM"
    };
    for (int c = 0; c < 11; ++c) {
        struct zd_rect item = { sb.x + 10, sb.y + 14 + c * 42, sb.w - 20, 34 };
        int active = (!mgr->filter_active && c == 0) ||
                     (mgr->filter_active && (c - 1) == (int)mgr->filter_class);
        if (active) {
            zd_draw_fill_round_rect(bm, item, 8, ZUI_CARD_SEL);
            zd_draw_fill_round_rect(bm, (struct zd_rect){ item.x, item.y + 6, 4, 22 }, 2, ZUI_ACCENT);
            zd_draw_text(bm, item.x + 20, item.y + 13, cat_names[c], ZUI_TEXT, 1);
        } else {
            zd_draw_text(bm, item.x + 20, item.y + 13, cat_names[c], ZUI_MUTED, 1);
        }
    }

    /* 4. Right Inspector (Broadcom BCM4313 802.11n speed panel) */
    int32_t ins_w = 278;
    struct zd_rect ins = { W - ins_w - 12, 116, ins_w, H - 128 };
    zd_draw_blend_round_rect(bm, ins, 12, ZUI_GLASS, 220);
    zd_draw_stroke_round_rect(bm, ins, 12, 1, ZUI_BORDER);
    zd_draw_text(bm, ins.x + 18, ins.y + 16, "Inspector", ZUI_MUTED, 1);
    zd_draw_text(bm, ins.x + 18, ins.y + 38, "Broadcom BCM4313", ZUI_TEXT, 2);
    const struct zdrv_entry *wifi = zdrv_find_by_id_const(&mgr->table, ZDRV_WIFI_BCM4313);
    if (wifi) {
        uint32_t wc = zui_state_color(wifi->state);
        zd_draw_fill_pill(bm, (struct zd_rect){ ins.x + 18, ins.y + 64, 112, 22 }, 0x162228U);
        zd_draw_fill_circle(bm, ins.x + 30, ins.y + 75, 4, wc);
        zd_draw_text(bm, ins.x + 40, ins.y + 71, zdrv_state_label(wifi->state), wc, 1);
    }

    /* Wi-Fi PHY Speed Gauge */
    int32_t wcx = ins.x + ins.w / 2;
    int32_t wcy = ins.y + 178;
    zd_draw_radial_glow(bm, wcx, wcy, 88, ZUI_ACCENT, 28);
    zd_draw_ring(bm, wcx, wcy, 68, 9, 0x1B2B32U);
    zd_draw_ring(bm, wcx, wcy, 68, 7, ZUI_ACCENT);
    zd_draw_fill_pill(bm, (struct zd_rect){ wcx - 26, wcy - 26, 52, 20 }, ZUI_ACCENT_DARK);
    zd_draw_text(bm, wcx - 16, wcy - 20, "MCS7", ZUI_ACCENT, 1);
    zd_draw_text(bm, wcx - 32, wcy + 2, ui->wifi_ht40 ? "150 Mbps" : "72.2 Mbps", ZUI_TEXT, 1);

    /* Channel Width HT20 / HT40 */
    zd_draw_text(bm, ins.x + 18, ins.y + 278, "Channel Width", ZUI_MUTED, 1);
    struct zd_rect ht20_r = { ins.x + 18,  ins.y + 298, 116, 32 };
    struct zd_rect ht40_r = { ins.x + 144, ins.y + 298, 116, 32 };
    zd_draw_fill_round_rect(bm, ht20_r, 8, ui->wifi_ht40 ? ZUI_CARD : ZUI_ACCENT);
    zd_draw_text(bm, ht20_r.x + 38, ht20_r.y + 12, "HT20", ui->wifi_ht40 ? ZUI_MUTED : ZUI_BG_TOP, 1);
    zd_draw_fill_round_rect(bm, ht40_r, 8, ui->wifi_ht40 ? ZUI_ACCENT : ZUI_CARD);
    zd_draw_text(bm, ht40_r.x + 38, ht40_r.y + 12, "HT40", ui->wifi_ht40 ? ZUI_BG_TOP : ZUI_MUTED, 1);

    /* CAM Low-Latency switch */
    zd_draw_text(bm, ins.x + 18, ins.y + 356, "CAM Low-Latency", ZUI_MUTED, 1);
    struct zd_rect cam_r = { ins.x + 206, ins.y + 348, 54, 26 };
    zd_draw_fill_pill(bm, cam_r, ui->wifi_cam ? ZUI_OK : 0x2F3F48U);
    zd_draw_fill_circle(bm, ui->wifi_cam ? (cam_r.x + cam_r.w - 13) : (cam_r.x + 13), cam_r.y + 13, 10, ZUI_TEXT);

    /* Channel 1 / 6 / 11 */
    zd_draw_text(bm, ins.x + 18, ins.y + 402, "Channel", ZUI_MUTED, 1);
    static const uint8_t chs[3] = { 1U, 6U, 11U };
    static const char *ch_lbl[3] = { "1", "6", "11" };
    for (int i = 0; i < 3; ++i) {
        struct zd_rect cr = { ins.x + 18 + i * 84, ins.y + 422, 74, 32 };
        int on = (ui->wifi_channel == chs[i]);
        zd_draw_fill_round_rect(bm, cr, 8, on ? ZUI_ACCENT : ZUI_CARD);
        zd_draw_text(bm, cr.x + 30, cr.y + 12, ch_lbl[i], on ? ZUI_BG_TOP : ZUI_MUTED, 1);
    }

    /* Bottom mini cards: Band + Signal */
    struct zd_rect bcard = { ins.x + 18,  ins.y + 468, 116, 48 };
    struct zd_rect scard = { ins.x + 144, ins.y + 468, 116, 48 };
    zd_draw_fill_round_rect(bm, bcard, 8, ZUI_CARD);
    zd_draw_text(bm, bcard.x + 10, bcard.y + 8,  "Band", ZUI_MUTED, 1);
    zd_draw_text(bm, bcard.x + 10, bcard.y + 26, "2.4 GHz", ZUI_TEXT, 1);
    zd_draw_fill_round_rect(bm, scard, 8, ZUI_CARD);
    zd_draw_text(bm, scard.x + 10, scard.y + 8,  "Signal", ZUI_MUTED, 1);
    zd_draw_text(bm, scard.x + 10, scard.y + 26, "-48 dBm", ZUI_TEXT, 1);

    /* Display (IPS-LUT / Sharp / Nits / Hz) & ZeroSpatial 3D controls */
    static const char *disp_lbl[5] = { "STD", "IPS-LUT", "sRGB", "NIGHT", "BRIGHT" };
    static const char *sp_lbl[5]   = { "OFF", "WIDE", "3D-CIN", "HRTF", "VOICE" };
    struct zd_rect d_btn = { ins.x + 18,  ins.y + 528, 116, 30 };
    struct zd_rect s_btn = { ins.x + 144, ins.y + 528, 116, 30 };
    zd_draw_fill_round_rect(bm, d_btn, 7, ZUI_ACCENT_DARK);
    zd_draw_stroke_round_rect(bm, d_btn, 7, 1, ZUI_ACCENT);
    zd_draw_text(bm, d_btn.x + 10, d_btn.y + 11, disp_lbl[ui->disp_preset % 5U], ZUI_ACCENT, 1);
    zd_draw_fill_round_rect(bm, s_btn, 7, ZUI_CARD_SEL);
    zd_draw_stroke_round_rect(bm, s_btn, 7, 1, ZUI_CYAN);
    zd_draw_text(bm, s_btn.x + 10, s_btn.y + 11, sp_lbl[ui->spatial_mode % 5U], ZUI_CYAN, 1);

    struct zd_rect p_btn = { ins.x + 18,  ins.y + 568, 74, 28 };
    struct zd_rect n_btn = { ins.x + 102, ins.y + 568, 74, 28 };
    struct zd_rect h_btn = { ins.x + 186, ins.y + 568, 74, 28 };
    zd_draw_fill_round_rect(bm, p_btn, 6, ui->subpx_sharp_on ? ZUI_ACCENT : ZUI_CARD);
    zd_draw_text(bm, p_btn.x + 10, p_btn.y + 10, "SHARP", ui->subpx_sharp_on ? ZUI_BG_TOP : ZUI_MUTED, 1);
    zd_draw_fill_round_rect(bm, n_btn, 6, ui->nits_boost_on ? ZUI_ACCENT : ZUI_CARD);
    zd_draw_text(bm, n_btn.x + 12, n_btn.y + 10, "NITS+", ui->nits_boost_on ? ZUI_BG_TOP : ZUI_MUTED, 1);
    zd_draw_fill_round_rect(bm, h_btn, 6, ui->target_hz > 60U ? ZUI_WARN : ZUI_CARD);
    zd_draw_text(bm, h_btn.x + 12, h_btn.y + 10, ui->target_hz > 60U ? "70Hz*" : "60Hz", ui->target_hz > 60U ? ZUI_BG_TOP : ZUI_TEXT, 1);
    zd_draw_text(bm, ins.x + 18, ins.y + 608, "100.4 PPI | 200 nits TN", ZUI_MUTED, 1);

    /* 5. Main Driver Panel (expanded selected card + verified G560 list) */
    struct zd_rect main_r = { sb.x + sb.w + 14, 116, ins.x - (sb.x + sb.w + 28), H - 128 };
    zd_draw_blend_round_rect(bm, main_r, 12, ZUI_GLASS, 220);
    zd_draw_stroke_round_rect(bm, main_r, 12, 1, ZUI_BORDER);
    zd_draw_text(bm, main_r.x + 18, main_r.y + 16, "Verified Lenovo G560 (20042) Drivers", ZUI_TEXT, 1);

    /* Expanded selected driver tuning card */
    const struct zdrv_entry *sel = zdrv_find_by_id_const(&mgr->table, mgr->selected_id);
    if (!sel) sel = &mgr->table.entries[0];
    struct zd_rect exp_r = { main_r.x + 16, main_r.y + 42, main_r.w - 32, 206 };
    zd_draw_fill_round_rect(bm, exp_r, 10, ZUI_CARD_SEL);
    zd_draw_stroke_round_rect(bm, exp_r, 10, 1, ZUI_ACCENT);
    zd_draw_text(bm, exp_r.x + 18, exp_r.y + 14, sel->name, ZUI_TEXT, 2);

    char hv[5], hd[5];
    zui_fmt_hex4(sel->vendor_id, hv);
    zui_fmt_hex4(sel->device_id, hd);
    zd_draw_text(bm, exp_r.x + 18, exp_r.y + 38, sel->status_note, ZUI_MUTED, 1);

    uint32_t sc = zui_state_color(sel->state);
    zd_draw_fill_pill(bm, (struct zd_rect){ exp_r.x + exp_r.w - 134, exp_r.y + 14, 114, 22 }, 0x162228U);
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

    /* 2-column grid of remaining verified driver cards */
    int32_t gy = exp_r.y + exp_r.h + 14;
    int32_t cw = (main_r.w - 46) / 2;
    int32_t ch = 64;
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
        zd_draw_stroke_round_rect(bm, card, 10, 1, (e->id == sel->id) ? ZUI_ACCENT : ZUI_BORDER);
        zd_draw_text(bm, card.x + 14, card.y + 12, e->name, ZUI_TEXT, 1);
        uint32_t ec = zui_state_color(e->state);
        zd_draw_fill_circle(bm, card.x + card.w - 92, card.y + 16, 4, ec);
        zd_draw_text(bm, card.x + card.w - 82, card.y + 12, zdrv_state_label(e->state), ec, 1);

        /* Health bar */
        int32_t hb_w = card.w - 64;
        zd_draw_fill_pill(bm, (struct zd_rect){ card.x + 14, card.y + 40, hb_w, 6 }, 0x152028U);
        int32_t hfill = (int32_t)((e->health_pct * (uint32_t)hb_w) / 100U);
        if (hfill >= 4)
            zd_draw_fill_pill(bm, (struct zd_rect){ card.x + 14, card.y + 40, hfill, 6 }, ec);
        char hp[12];
        zui_fmt_u32(e->health_pct, hp, sizeof(hp));
        zd_draw_text(bm, card.x + card.w - 40, card.y + 39, hp, ZUI_MUTED, 1);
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

    /* Profile pills */
    int32_t px = 96;
    for (int i = 0; i < 5; ++i) {
        struct zd_rect pill = { px, 56, 104, 30 };
        if (zui_in_rect(x, y, pill)) {
            (void)zd_drv_mgr_apply_profile(mgr, (enum zdrv_profile)i);
            return ZD_DRV_UI_ACT_PROFILE;
        }
        px += 116;
    }

    /* Save / Reset buttons */
    if (zui_in_rect(x, y, (struct zd_rect){ view_w - 122, 48, 40, 36 }))
        return ZD_DRV_UI_ACT_SAVE_BLOB;
    if (zui_in_rect(x, y, (struct zd_rect){ view_w - 74, 48, 40, 36 })) {
        (void)zd_drv_mgr_reset_driver(mgr, mgr->selected_id);
        return ZD_DRV_UI_ACT_RESET_DEFAULTS;
    }

    /* Sidebar categories */
    struct zd_rect sb = { 12, 116, 176, view_h - 128 };
    for (int c = 0; c < 11; ++c) {
        struct zd_rect item = { sb.x + 10, sb.y + 14 + c * 42, sb.w - 20, 34 };
        if (zui_in_rect(x, y, item)) {
            (void)zd_drv_mgr_set_filter(mgr, c > 0, (uint8_t)(c > 0 ? (c - 1) : 0));
            return ZD_DRV_UI_ACT_CATEGORY;
        }
    }

    /* Right Inspector Wi-Fi controls */
    struct zd_rect ins = { view_w - 278 - 12, 116, 278, view_h - 128 };
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 18, ins.y + 298, 116, 32 })) {
        ui->wifi_ht40 = 0U;
        (void)zd_drv_mgr_set_wifi_boost(mgr, ui->wifi_channel, 0, ui->wifi_cam, 722U, 7U, 32U);
        return ZD_DRV_UI_ACT_WIFI_HT20;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 144, ins.y + 298, 116, 32 })) {
        ui->wifi_ht40 = 1U;
        (void)zd_drv_mgr_set_wifi_boost(mgr, ui->wifi_channel, 1, ui->wifi_cam, 1500U, 7U, 32U);
        return ZD_DRV_UI_ACT_WIFI_HT40;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 206, ins.y + 348, 54, 26 })) {
        ui->wifi_cam = ui->wifi_cam ? 0U : 1U;
        (void)zd_drv_mgr_set_wifi_boost(mgr, ui->wifi_channel, ui->wifi_ht40, ui->wifi_cam,
                                        ui->wifi_ht40 ? 1500U : 722U, 7U, 32U);
        return ZD_DRV_UI_ACT_WIFI_CAM_TOGGLE;
    }
    static const uint8_t chs[3] = { 1U, 6U, 11U };
    for (int i = 0; i < 3; ++i) {
        if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 18 + i * 84, ins.y + 422, 74, 32 })) {
            ui->wifi_channel = chs[i];
            (void)zd_drv_mgr_set_wifi_boost(mgr, ui->wifi_channel, ui->wifi_ht40, ui->wifi_cam,
                                            ui->wifi_ht40 ? 1500U : 722U, 7U, 32U);
            return ZD_DRV_UI_ACT_WIFI_CHANNEL;
        }
    }

    /* Display LUT / ZeroSpatial 3D / Sharp / Nits+ / Hz clicks */
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 18, ins.y + 528, 116, 30 })) {
        ui->disp_preset = (uint8_t)((ui->disp_preset + 1U) % 5U);
        return ZD_DRV_UI_ACT_DISP_PRESET;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 144, ins.y + 528, 116, 30 })) {
        ui->spatial_mode = (uint8_t)((ui->spatial_mode + 1U) % 5U);
        return ZD_DRV_UI_ACT_SPATIAL_MODE;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 18, ins.y + 568, 74, 28 })) {
        ui->subpx_sharp_on = ui->subpx_sharp_on ? 0U : 1U;
        return ZD_DRV_UI_ACT_SUBPX_TOGGLE;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 102, ins.y + 568, 74, 28 })) {
        ui->nits_boost_on = ui->nits_boost_on ? 0U : 1U;
        return ZD_DRV_UI_ACT_NITS_TOGGLE;
    }
    if (zui_in_rect(x, y, (struct zd_rect){ ins.x + 186, ins.y + 568, 74, 28 })) {
        ui->target_hz = (ui->target_hz > 60U) ? 60U : 70U;
        return ZD_DRV_UI_ACT_HZ_TOGGLE;
    }

    /* Driver grid card click selection */
    struct zd_rect main_r = { sb.x + sb.w + 14, 116, ins.x - (sb.x + sb.w + 28), view_h - 128 };
    int32_t gy = main_r.y + 42 + 206 + 14;
    int32_t cw = (main_r.w - 46) / 2;
    int32_t ch = 64;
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
