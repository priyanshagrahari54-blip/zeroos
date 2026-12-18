/* HTML engine for the Stage 7 browser: a single-pass tokenizer, a
 * fixed-capacity DOM built in document order, entity decoding, and a
 * deterministic block layout pass the compositor can paint.
 *
 * Hostile input is the design point: depth, node, attribute and text
 * budgets are hard limits (parse fails with -ZD_ENOSPC and the stats
 * say which budget ran out), malformed-but-bounded markup (unclosed
 * tags, unterminated comments, dangling entities) is recovered and
 * counted, and nothing ever walks off the caller's buffer.  Fixed
 * capacity, zero heap, host-tested. */
#ifndef ZEROOS_DESKTOP_HTML_H
#define ZEROOS_DESKTOP_HTML_H

#include <zeroos/desktop/common.h>

#define ZD_HTML_MAX_NODES 256u
#define ZD_HTML_MAX_DEPTH 32u
#define ZD_HTML_MAX_TEXT 4096u
#define ZD_HTML_MAX_ATTRS 8u
#define ZD_HTML_NAME 16u
#define ZD_HTML_ATTR_NAME 24u
#define ZD_HTML_ATTR_VALUE 64u
#define ZD_HTML_NONE 0xFFFFFFFFu

enum zd_html_node_type {
    ZD_HTML_DOCUMENT = 0,
    ZD_HTML_ELEMENT = 1,
    ZD_HTML_TEXT = 2,
    ZD_HTML_COMMENT = 3
};

struct zd_html_attr {
    char name[ZD_HTML_ATTR_NAME];
    char value[ZD_HTML_ATTR_VALUE];
};

struct zd_html_node {
    uint8_t type;              /* enum zd_html_node_type */
    uint8_t void_element;      /* never has children (br, img, ...) */
    uint16_t attr_count;
    uint32_t parent;           /* ZD_HTML_NONE for the document root */
    uint32_t first_child;
    uint32_t next_sibling;
    uint32_t text_off;         /* TEXT: offset into doc->text */
    uint32_t text_len;
    char name[ZD_HTML_NAME];   /* ELEMENT: lowercased tag name */
    struct zd_html_attr attrs[ZD_HTML_MAX_ATTRS];
};

struct zd_html_stats {
    uint32_t elements;
    uint32_t text_nodes;
    uint32_t comments;
    uint32_t entities_decoded;
    uint32_t attrs_dropped;    /* per-element attribute budget hit */
    uint32_t unclosed_at_eof;  /* open tags implicitly closed */
    uint32_t malformed;        /* recovered syntax problems */
    uint32_t node_rejects;     /* node budget exhausted */
    uint32_t depth_rejects;    /* depth budget exceeded */
    uint32_t text_rejects;     /* text arena exhausted */
};

struct zd_html_doc {
    struct zd_html_node nodes[ZD_HTML_MAX_NODES];
    uint32_t node_count;
    uint32_t root;             /* ZD_HTML_DOCUMENT node */
    char text[ZD_HTML_MAX_TEXT];
    uint32_t text_used;
    struct zd_html_stats stats;
};

/* Parse `len` bytes of HTML.  Returns 0 for a document (including one
 * recovered from malformed markup), -ZD_ENOSPC when a hard budget was
 * exceeded (stats name the budget), -ZD_EINVAL on bad args. */
int zd_html_parse(struct zd_html_doc *doc, const char *html,
                  uint32_t len);

/* Concatenate all visible text into out (NUL-terminated when cap>0);
 * returns the number of bytes written, clipped to cap-1. */
uint32_t zd_html_text(const struct zd_html_doc *doc, char *out,
                      uint32_t cap);

/* --- deterministic block layout --------------------------------------
 * Blocks (html, body, div, p, headings, lists, sectioning elements)
 * stack vertically in document order; inline runs and images flow on
 * the current line; <br> breaks; style="display:none" hides a subtree.
 * Nesting indent for <li> is 16px.  Boxes are emitted in document
 * (paint) order.  Returns 0, -ZD_ENOSPC when the box budget ran out
 * (stats say so), -ZD_EINVAL on bad args. */
#define ZD_HTML_MAX_BOXES 128u

struct zd_html_box {
    uint32_t node;             /* element the box belongs to */
    struct zd_rect rect;       /* x,y,w,h in layout coordinates */
    uint8_t hidden;            /* 1 when the subtree was skipped */
};

struct zd_html_layout_out {
    struct zd_html_box boxes[ZD_HTML_MAX_BOXES];
    uint32_t box_count;
    int32_t content_height;    /* total flow height */
    uint32_t box_rejects;      /* box budget exhausted */
    uint32_t hidden_subtrees;
};

int zd_html_layout(const struct zd_html_doc *doc, int32_t width,
                   uint32_t line_height,
                   struct zd_html_layout_out *out);

#endif
