/* ZEROOS software raster toolkit — the pixel layer under every shell and
 * app surface.  Draws into `struct zd_bitmap` (XRGB8888, row-major) which
 * is what the compositor presents.  The design language (radius scale,
 * pills, squircle tiles, hairline borders, soft shadows) is expressed
 * here so painters share one geometry.
 *
 * Freestanding: no libc, no floating point.  All coverage math is Q8
 * fixed-point so the same objects link into the Ring-3 session image
 * (-mgeneral-regs-only, -nostdlib: no SSE, no soft-float helpers).
 */
#ifndef ZEROOS_DESKTOP_DRAW_H
#define ZEROOS_DESKTOP_DRAW_H

#include <stdint.h>
#include <zeroos/desktop/compositor.h>
#include <zeroos/desktop/theme.h>

/* Icons are geometric vector marks drawn from primitives — no bitmaps. */
enum zd_draw_icon {
    ZD_ICON_HOME = 0,
    ZD_ICON_FOLDER,
    ZD_ICON_SEARCH,
    ZD_ICON_GEAR,
    ZD_ICON_WIFI,
    ZD_ICON_BATTERY,
    ZD_ICON_MUSIC,
    ZD_ICON_PLAY,
    ZD_ICON_DOWNLOAD,
    ZD_ICON_LOCK,
    ZD_ICON_SPARKLE,
    ZD_ICON_CHECK,
    /* extended set (Font Awesome atlas glyphs 12..) */
    ZD_ICON_CLOUD_SUN,
    ZD_ICON_CHIP,
    ZD_ICON_CHART,
    ZD_ICON_CALENDAR,
    ZD_ICON_ENVELOPE,
    ZD_ICON_IMAGE,
    ZD_ICON_TERMINAL,
    ZD_ICON_FOLDER_OPEN,
    ZD_ICON_COUNT
};

/* Basics. All primitives clip to the bitmap bounds and to the clip rect
 * set by zd_draw_clip() (damage-driven / strip painting). */
void zd_draw_clip(struct zd_bitmap *bm, struct zd_rect r);
void zd_draw_clip_off(void);
/* Effective paint area: bitmap bounds intersected with the active clip. */
struct zd_rect zd_draw_active_bounds(struct zd_bitmap *bm);
void zd_draw_clear(struct zd_bitmap *bm, uint32_t xrgb);
void zd_draw_pixel(struct zd_bitmap *bm, int32_t x, int32_t y, uint32_t xrgb);
void zd_draw_fill_rect(struct zd_bitmap *bm, struct zd_rect r, uint32_t xrgb);
void zd_draw_blend_rect(struct zd_bitmap *bm, struct zd_rect r,
                        uint32_t xrgb, uint8_t alpha);

/* Anti-aliased rounded rectangles (radius clamped to half the short side). */
void zd_draw_fill_round_rect(struct zd_bitmap *bm, struct zd_rect r,
                             int32_t radius, uint32_t xrgb);
void zd_draw_blend_round_rect(struct zd_bitmap *bm, struct zd_rect r,
                              int32_t radius, uint32_t xrgb, uint8_t alpha);
void zd_draw_gradient_round_rect(struct zd_bitmap *bm, struct zd_rect r,
                                 int32_t radius, uint32_t c0, uint32_t c1,
                                 int32_t vertical, uint8_t alpha);
void zd_draw_stroke_line(struct zd_bitmap *bm, int32_t x0, int32_t y0,
                         int32_t x1, int32_t y1, int32_t width,
                         uint32_t xrgb);
void zd_draw_stroke_round_rect(struct zd_bitmap *bm, struct zd_rect r,
                               int32_t radius, int32_t thickness,
                               uint32_t xrgb);

/* Pill = rounded rect with radius = height/2 (Dynamic Capsule, chips). */
void zd_draw_fill_pill(struct zd_bitmap *bm, struct zd_rect r, uint32_t xrgb);
void zd_draw_gradient_pill(struct zd_bitmap *bm, struct zd_rect r,
                           uint32_t c0, uint32_t c1, int32_t vertical);

/* Circles, rings, glows, shapes. */
void zd_draw_fill_circle(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                         int32_t radius, uint32_t xrgb);
void zd_draw_blend_circle(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                          int32_t radius, uint32_t xrgb, uint8_t alpha);
void zd_draw_ring(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                  int32_t radius, int32_t thickness, uint32_t xrgb);
void zd_draw_fill_triangle(struct zd_bitmap *bm,
                           int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                           int32_t x2, int32_t y2, uint32_t xrgb);
void zd_draw_radial_glow(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                         int32_t radius, uint32_t xrgb, uint8_t alpha);
void zd_draw_soft_shadow(struct zd_bitmap *bm, struct zd_rect r,
                         int32_t radius, int32_t blur, uint8_t alpha);

/* Text: 8x8 bitmap font, nearest-scaled x1..x4.  Returns width in px. */
int32_t zd_draw_text_width(const char *s, int32_t scale);
void zd_draw_text(struct zd_bitmap *bm, int32_t x, int32_t y, const char *s,
                  uint32_t xrgb, int32_t scale);
void zd_draw_text_blend(struct zd_bitmap *bm, int32_t x, int32_t y,
                        const char *s, uint32_t xrgb, int32_t scale,
                        uint8_t alpha);

/* Centered icon mark inside a size x size box at (cx, cy). */
void zd_draw_icon(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                  int32_t size, enum zd_draw_icon icon, uint32_t xrgb);

/* Squircle app tile: rounded square + centered icon (mockup icon system). */
void zd_draw_icon_tile(struct zd_bitmap *bm, struct zd_rect r,
                       uint32_t bg, enum zd_draw_icon icon, uint32_t fg);

/* Antialiased Font Awesome icon (font.c / generated atlas): centered on
 * (cx, cy); size >= 20 picks the 22px atlas, else 16px. */
void zd_icon_draw(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                  int32_t size, enum zd_draw_icon icon, uint32_t xrgb);

#endif /* ZEROOS_DESKTOP_DRAW_H */
