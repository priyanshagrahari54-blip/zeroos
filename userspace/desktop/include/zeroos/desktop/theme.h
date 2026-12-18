/* ZEROOS visual design tokens — "Clean Custom Premium" language.
 *
 * Source of truth: design/ui/README.md and the approved mockups in
 * design/ui (PNG suite; light/dark pair, Material-You style accents).
 * This module owns palette, surface hierarchy, geometry and effect
 * tokens plus the XRGB color math every painter shares.  Freestanding:
 * no libc.
 */
#ifndef ZEROOS_DESKTOP_THEME_H
#define ZEROOS_DESKTOP_THEME_H

#include <stdint.h>

#define ZD_XRGB(r, g, b) \
    ((uint32_t)(((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b)))
#define ZD_XRGB_R(c) ((uint8_t)(((c) >> 16) & 0xFF))
#define ZD_XRGB_G(c) ((uint8_t)(((c) >> 8) & 0xFF))
#define ZD_XRGB_B(c) ((uint8_t)((c) & 0xFF))

/* Approved palette (design/ui/README.md). */
#define ZD_COLOR_ELECTRIC_BLUE ZD_XRGB(0x3B, 0x82, 0xF6)
#define ZD_COLOR_VIOLET        ZD_XRGB(0x8B, 0x5C, 0xF6)
#define ZD_COLOR_CORAL         ZD_XRGB(0xEF, 0x44, 0x44)
#define ZD_COLOR_MINT          ZD_XRGB(0x10, 0xB9, 0x81)
#define ZD_COLOR_SKY           ZD_XRGB(0x60, 0xA5, 0xFA)
#define ZD_COLOR_CAPSULE       ZD_XRGB(0x0B, 0x0B, 0x12)
#define ZD_COLOR_WHITE         ZD_XRGB(0xFF, 0xFF, 0xFF)

enum zd_theme_scheme {
    ZD_THEME_LIGHT = 0,
    ZD_THEME_DARK = 1
};

struct zd_theme {
    enum zd_theme_scheme scheme;

    /* Surface hierarchy (ZERO Material: solid -> soft -> glass -> hero). */
    uint32_t bg;               /* desktop base (pre-wallpaper) */
    uint32_t surface;          /* cards, panels */
    uint32_t surface_elevated; /* popovers, flyouts */
    uint32_t surface_glass;    /* frosted glass tint */
    uint32_t hairline;         /* 1px borders */

    /* Text hierarchy. */
    uint32_t text_primary;
    uint32_t text_secondary;
    uint32_t text_muted;

    /* Brand / status. */
    uint32_t accent;      /* electric blue */
    uint32_t accent_alt;  /* violet */
    uint32_t success;
    uint32_t warning;
    uint32_t error;

    /* Effects. */
    uint8_t glass_alpha;  /* coverage of surface_glass over content */
    uint8_t shadow_alpha; /* drop shadow strength */

    /* Geometry (logical px; see DESIGN_UI_UX.md sec.3). */
    int32_t radius_micro;   /* 6  */
    int32_t radius_control; /* 10 */
    int32_t radius_card;    /* 14 */
    int32_t radius_window;  /* 18 */
    int32_t radius_hero;    /* 24 */

    int32_t space1, space2, space3, space4, space5, space6; /* 4 8 12 16 24 32 */

    /* Component metrics. */
    int32_t bar_height;      /* ZERO Bar strip (window.c reserves 40) */
    int32_t capsule_h_idle;  /* collapsed Dynamic Capsule */
    int32_t capsule_h_event; /* expanded event state */
    int32_t icon_size;       /* squircle app icon */
};

/* Fill a theme struct in place; scheme selects light or dark tokens. */
int zd_theme_init(struct zd_theme *t, enum zd_theme_scheme scheme);
struct zd_theme zd_theme_make(enum zd_theme_scheme scheme);

/* Color math on XRGB8888. */
uint32_t zd_color_blend(uint32_t dst, uint32_t src, uint8_t alpha);
uint32_t zd_color_lerp(uint32_t a, uint32_t b, uint8_t t);
uint32_t zd_color_dim(uint32_t c, uint8_t t); /* toward black */

#endif /* ZEROOS_DESKTOP_THEME_H */
