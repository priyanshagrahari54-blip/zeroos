#ifndef ZEROOS_DESKTOP_WEBLAYOUT_H
#define ZEROOS_DESKTOP_WEBLAYOUT_H

/* Block and inline flow layout over a webdom document (weblayout).
 *
 * STATUS: PARTIAL.  Verified on the host only, by unit tests (test_weblayout.c).
 *
 * A deliberately simple model, so it can be checked by hand:
 *   - every character is WL_CHAR_W pixels wide and every text line is
 *     WL_LINE_H pixels tall (an image may make its line taller);
 *   - block elements start a new line and stack vertically; inline elements
 *     flow within the current line; <br> ends a line;
 *   - words wrap at spaces; a word longer than a line is split by character;
 *   - p, h1..h6, ul, ol, pre, blockquote and hr get WL_MARGIN pixels above
 *     and below; ul, ol and blockquote indent their content by WL_INDENT,
 *     unless the remaining width would fall below WL_VIEW_MIN;
 *   - img is a replaced box of its width and height attributes, or
 *     WL_REPLACED_W x WL_REPLACED_H when those are absent or invalid;
 *   - none, head, title, meta, link, script, style and template are not
 *     rendered.
 * Not supported: CSS, fonts, floats, positioning, tables, and white-space:pre
 * (pre is laid out like any block).  Pixel values are integers. */

#include <zeroos/desktop/webdom.h>

#define WL_BOXES 512
#define WL_VIEW_MIN 64
#define WL_VIEW_MAX 4096
#define WL_CHAR_W 8
#define WL_LINE_H 16
#define WL_MARGIN 8
#define WL_INDENT 16
#define WL_REPLACED_W 32
#define WL_REPLACED_H 16

enum wl_display {
    WL_DISPLAY_NONE = 0,
    WL_DISPLAY_BLOCK = 1,
    WL_DISPLAY_INLINE = 2,
    WL_DISPLAY_REPLACED = 3,
    WL_DISPLAY_BREAK = 4
};

enum wl_kind {
    WL_BOX_BLOCK = 1,
    WL_BOX_TEXT = 2,
    WL_BOX_REPLACED = 3
};

struct wl_box {
    uint8_t kind;           /* enum wl_kind */
    int32_t node;           /* webdom node that produced the box */
    uint32_t text_off;      /* text boxes: range in doc->text */
    uint32_t text_len;
    int32_t x, y, w, h;
};

/* Caller-owned (about 20 KB). */
struct wl_layout {
    struct wl_box boxes[WL_BOXES];   /* in pre-order (a block precedes its content) */
    uint32_t count;
    int32_t height;                  /* document height in pixels */
};

/* Display class of an element name. */
int wl_display_of(const char *tag);

/* Lays out d for a viewport of viewport_w pixels.  Returns 0, -ZD_EINVAL for
 * a viewport outside [WL_VIEW_MIN, WL_VIEW_MAX] or a NULL argument, or
 * -ZD_ENOSPC when more than WL_BOXES boxes are needed (out is then partial). */
int wl_layout_doc(const struct wd_doc *d, uint32_t viewport_w, struct wl_layout *out);

/* Index of the last text or replaced box containing the point, or -1. */
int32_t wl_hit_test(const struct wl_layout *l, int32_t x, int32_t y);

#endif
