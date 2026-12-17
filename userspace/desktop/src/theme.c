/* ZEROOS design tokens.  See theme.h.  Freestanding: no libc. */
#include <zeroos/desktop/theme.h>

int zd_theme_init(struct zd_theme *t, enum zd_theme_scheme scheme) {
    if (!t || (scheme != ZD_THEME_LIGHT && scheme != ZD_THEME_DARK))
        return -22;

    t->scheme = scheme;

    /* Palette constants are scheme-independent. */
    t->accent = ZD_COLOR_ELECTRIC_BLUE;
    t->accent_alt = ZD_COLOR_VIOLET;
    t->success = ZD_COLOR_MINT;
    t->warning = ZD_XRGB(0xF5, 0x9E, 0x0B);
    t->error = ZD_COLOR_CORAL;

    if (scheme == ZD_THEME_LIGHT) {
        t->bg = ZD_XRGB(0xF4, 0xF5, 0xF9);
        t->surface = ZD_COLOR_WHITE;
        t->surface_elevated = ZD_COLOR_WHITE;
        t->surface_glass = ZD_XRGB(0xF8, 0xFA, 0xFC);
        t->hairline = ZD_XRGB(0xE2, 0xE8, 0xF0);
        t->text_primary = ZD_XRGB(0x0F, 0x17, 0x2A);
        t->text_secondary = ZD_XRGB(0x47, 0x55, 0x69);
        t->text_muted = ZD_XRGB(0x94, 0xA3, 0xB8);
        t->glass_alpha = 216;
        t->shadow_alpha = 42;
    } else {
        t->bg = ZD_XRGB(0x0B, 0x0E, 0x1A);
        t->surface = ZD_XRGB(0x15, 0x1B, 0x2E);
        t->surface_elevated = ZD_XRGB(0x1C, 0x24, 0x3C);
        t->surface_glass = ZD_XRGB(0x18, 0x20, 0x36);
        t->hairline = ZD_XRGB(0x2A, 0x34, 0x50);
        t->text_primary = ZD_XRGB(0xF8, 0xFA, 0xFC);
        t->text_secondary = ZD_XRGB(0xCB, 0xD5, 0xE1);
        t->text_muted = ZD_XRGB(0x64, 0x74, 0x8B);
        t->glass_alpha = 208;
        t->shadow_alpha = 90;
    }

    /* Geometry tokens — DESIGN_UI_UX.md sec.3 radius + spacing scale. */
    t->radius_micro = 6;
    t->radius_control = 10;
    t->radius_card = 14;
    t->radius_window = 18;
    t->radius_hero = 24;

    t->space1 = 4;
    t->space2 = 8;
    t->space3 = 12;
    t->space4 = 16;
    t->space5 = 24;
    t->space6 = 32;

    t->bar_height = 40; /* matches window.c shell strip */
    t->capsule_h_idle = 28;
    t->capsule_h_event = 44;
    t->icon_size = 48;
    return 0;
}

struct zd_theme zd_theme_make(enum zd_theme_scheme scheme) {
    struct zd_theme t;
    zd_theme_init(&t, scheme);
    return t;
}

uint32_t zd_color_blend(uint32_t dst, uint32_t src, uint8_t alpha) {
    uint32_t inv = 255u - alpha;
    uint32_t r = (ZD_XRGB_R(src) * alpha + ZD_XRGB_R(dst) * inv) / 255u;
    uint32_t g = (ZD_XRGB_G(src) * alpha + ZD_XRGB_G(dst) * inv) / 255u;
    uint32_t b = (ZD_XRGB_B(src) * alpha + ZD_XRGB_B(dst) * inv) / 255u;
    return ZD_XRGB(r, g, b);
}

uint32_t zd_color_lerp(uint32_t a, uint32_t b, uint8_t t) {
    uint32_t inv = 255u - t;
    uint32_t r = (ZD_XRGB_R(a) * inv + ZD_XRGB_R(b) * t) / 255u;
    uint32_t g = (ZD_XRGB_G(a) * inv + ZD_XRGB_G(b) * t) / 255u;
    uint32_t bl = (ZD_XRGB_B(a) * inv + ZD_XRGB_B(b) * t) / 255u;
    return ZD_XRGB(r, g, bl);
}

uint32_t zd_color_dim(uint32_t c, uint8_t t) {
    return zd_color_lerp(c, 0x000000u, t);
}
