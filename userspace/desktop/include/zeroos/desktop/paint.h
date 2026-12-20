/* ZEROOS shell component painters — the visual vocabulary of the approved
 * mockups (design/ui PNG suite) expressed as reusable code: flowing
 * wallpaper, frosted glass panels, window chrome, ZERO Bar, Dynamic
 * Capsule, pills, chips, toggles and sliders.  Composites sit on draw.h +
 * theme.h.  Freestanding: no libc.
 */
#ifndef ZEROOS_DESKTOP_PAINT_H
#define ZEROOS_DESKTOP_PAINT_H

#include <zeroos/desktop/draw.h>
#include <zeroos/desktop/font_atlas.h>
#include <zeroos/desktop/theme.h>

/* Flowing gradient wallpaper (light scheme vivid; dark scheme dimmed). */
void zd_paint_wallpaper(struct zd_bitmap *bm, const struct zd_theme *t,
                        uint32_t seed);

/* Animated wallpapers: 5 procedural styles (0 aurora drift, 1 wave
 * lines, 2 geo grid, 3 mesh drift, 4 starfield). Integer-only, zero
 * file I/O, zero allocation, clip-rect aware. See docs/optimisation.md
 * for the zero-load motion contract. */
uint32_t zd_wallpaper_styles(void);
uint32_t zd_wallpaper_phase(uint64_t now_ns);
void zd_wallpaper_paint_rect(struct zd_bitmap *bm, const struct zd_theme *t,
                             uint32_t style, uint32_t phase, uint32_t seed,
                             struct zd_rect r);
void zd_wallpaper_paint(struct zd_bitmap *bm, const struct zd_theme *t,
                        uint32_t style, uint32_t phase, uint32_t seed);

/* Frosted glass panel with hairline border. */
void zd_paint_glass(struct zd_bitmap *bm, struct zd_rect r,
                    const struct zd_theme *t, int32_t radius);

/* Glass card with drop shadow (widgets, panels). */
void zd_paint_card(struct zd_bitmap *bm, struct zd_rect r,
                   const struct zd_theme *t);

/* Window chrome: shadow, surface, title bar (traffic dots + icon + title +
 * minimize/maximize/close marks). */
void zd_paint_window(struct zd_bitmap *bm, struct zd_rect r,
                     const struct zd_theme *t, const char *title,
                     enum zd_draw_icon icon, uint32_t icon_bg);

/* Pill button: gradient (accent -> accent_alt) or quiet surface variant. */
void zd_paint_pill_button(struct zd_bitmap *bm, struct zd_rect r,
                          const struct zd_theme *t, const char *label,
                          int gradient);

/* Category chip: active = gradient pill, inactive = glass pill. */
void zd_paint_chip(struct zd_bitmap *bm, struct zd_rect r,
                   const struct zd_theme *t, const char *label, int active);

/* Toggle switch: on uses `color` fill, off uses muted surface. */
void zd_paint_toggle(struct zd_bitmap *bm, int32_t x, int32_t y,
                     const struct zd_theme *t, int on, uint32_t color);

/* Slider: value256 = 0..255 fill along the track. */
void zd_paint_slider(struct zd_bitmap *bm, struct zd_rect r,
                     const struct zd_theme *t, int value256, uint32_t color);

/* Universal search pill with magnifier glyph and placeholder text. */
void zd_paint_search_pill(struct zd_bitmap *bm, struct zd_rect r,
                          const struct zd_theme *t, const char *text);

/* Dynamic Capsule — music event state: black pill, album chip, equalizer. */
void zd_paint_capsule_music(struct zd_bitmap *bm, struct zd_rect r,
                            const struct zd_theme *t);

/* Dynamic Capsule — progress event state (downloads/tasks). */
void zd_paint_capsule_progress(struct zd_bitmap *bm, struct zd_rect r,
                               const struct zd_theme *t, int value256);

/* ZERO Bar: floating bottom bar — start tile, search pill, pinned app
 * tiles, Dynamic Capsule, status icons and clock.  Compresses on narrow
 * displays (adaptive shell, DESIGN_UI_UX.md 4.1). */
void zd_paint_bar(struct zd_bitmap *bm, int32_t width,
                  const struct zd_theme *t, const char *clock_text);

/* ZERO Bar strip variant for the boot desktop: full-width flat glass
 * strip with build identity label, status and clock.  panel_h is the full
 * panel height (the strip sits at its bottom) so the painter works under
 * clip-windowed strip painting where bm->height is not the panel height. */
void zd_paint_bar_strip(struct zd_bitmap *bm, const struct zd_theme *t,
                        const char *label, const char *clock_text,
                        int32_t panel_h);

/* Data-viz helpers (desktop widgets). */
void zd_paint_sparkline(struct zd_bitmap *bm, struct zd_rect r,
                        uint32_t color, uint32_t seed);

/* Showcase content painters (boot desktop / renders): widgets and demo
 * windows with full content. */
void zd_paint_widget_weather(struct zd_bitmap *bm, struct zd_rect r,
                             const struct zd_theme *t);
void zd_paint_widget_system(struct zd_bitmap *bm, struct zd_rect r,
                            const struct zd_theme *t);
void zd_paint_window_terminal(struct zd_bitmap *bm, struct zd_rect r,
                              const struct zd_theme *t);
void zd_paint_window_files(struct zd_bitmap *bm, struct zd_rect r,
                           const struct zd_theme *t);

/* Premium primitives (mockup-grade visuals). */
void zd_paint_app_tile(struct zd_bitmap *bm, struct zd_rect r,
                       uint32_t top, uint32_t bottom);
void zd_paint_app_tile_icon(struct zd_bitmap *bm, struct zd_rect r,
                            uint32_t top, uint32_t bottom,
                            enum zd_draw_icon icon);
void zd_paint_app_tile_brand(struct zd_bitmap *bm, struct zd_rect r,
                             uint32_t top, uint32_t bottom,
                             enum zd_brand_icon icon, uint32_t fg);
void zd_draw_folder3d(struct zd_bitmap *bm, struct zd_rect r,
                      uint32_t base);
void zd_paint_ring(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                   int32_t radius, int32_t thick, int32_t pct256,
                   uint32_t color, uint32_t track);
void zd_paint_sun_cloud(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                        int32_t size);
void zd_paint_hero_waves(struct zd_bitmap *bm, struct zd_rect r,
                         uint32_t c1, uint32_t c2, uint32_t c3);

#endif /* ZEROOS_DESKTOP_PAINT_H */
