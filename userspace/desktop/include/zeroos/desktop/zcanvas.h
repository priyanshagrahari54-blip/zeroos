/* zcanvas — software canvas + WebGL-style 3D rasterizer for ZeroBrowser.
 *
 * Two contexts, both rendered by the CPU into fixed pixel buffers:
 *   "2d"    fillStyle/fillRect/strokeRect/clearRect/fillText/drawImage-less
 *   "webgl" clearColor/clear + model/view/proj matrices + drawArrays
 *           (triangles, per-vertex colour, z-buffer) — a real (small) 3D
 *           pipeline: matrices, perspective, depth test.
 *
 * House rules: no heap, fixed pools (ZCANVAS_MAX canvases), freestanding
 * C11, bounds-checked, G560-friendly defaults (320x200 each). */
#ifndef ZEROOS_DESKTOP_ZCANVAS_H
#define ZEROOS_DESKTOP_ZCANVAS_H

#include <stdint.h>
#include <zeroos/desktop/common.h>

#define ZCANVAS_MAX 4
#define ZCANVAS_W   320
#define ZCANVAS_H   200

struct zcanvas {
    uint8_t used;
    uint8_t is_gl;
    uint16_t w, h;
    int32_t owner_node; /* DOM node index that owns this canvas, -1 = none */
    uint32_t px[ZCANVAS_W * ZCANVAS_H];  /* 0x00RRGGBB */
    float depth[ZCANVAS_W * ZCANVAS_H];  /* gl z-buffer (view z, smaller = nearer) */
    /* 2d state */
    uint32_t fill_style;
    uint32_t stroke_style;
    int32_t line_width;
    int32_t text_scale;
    uint32_t text_color;
    /* webgl state */
    uint32_t clear_color;
    float model[16], view[16], proj[16];
    uint8_t matrix_set;
};

void zcanvas_init_all(void);
int zcanvas_create(int is_gl, int32_t w, int32_t h); /* id or <0 */
struct zcanvas *zcanvas_get(int id);
/* bind/unbind a canvas to the DOM <canvas> node that owns it */
void zcanvas_set_owner(int id, int32_t node);
int zcanvas_by_node(int32_t node); /* id or -1 */
uint32_t zcanvas_take_dirty(void);  /* any canvas changed pixels */

/* ---- 2d ---- */
void zcanvas_fill_rect(struct zcanvas *c, int32_t x, int32_t y,
                       int32_t w, int32_t h, uint32_t color);
void zcanvas_stroke_rect(struct zcanvas *c, int32_t x, int32_t y,
                         int32_t w, int32_t h, uint32_t color, int32_t lw);
void zcanvas_clear_rect(struct zcanvas *c, int32_t x, int32_t y,
                        int32_t w, int32_t h);
void zcanvas_fill_text(struct zcanvas *c, int32_t x, int32_t y,
                       const char *s, uint32_t color, int32_t scale);
void zcanvas_set_pixel(struct zcanvas *c, int32_t x, int32_t y, uint32_t color);

/* ---- webgl-style 3d ---- */
void zcanvas_gl_clear(struct zcanvas *c);
/* which: 0=model, 1=view, 2=proj; 16 floats (column-major, OpenGL style) */
void zcanvas_gl_matrix(struct zcanvas *c, int which, const float *m16);
/* pos: xyz per vertex (3*n floats), col: rgb per vertex (3*n floats);
 * n must be a multiple of 3 (triangle list).  Rasterizes with z-buffer. */
void zcanvas_gl_draw_tris(struct zcanvas *c, const float *pos,
                          const float *col, uint32_t nverts);

#endif /* ZEROOS_DESKTOP_ZCANVAS_H */
