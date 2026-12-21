#ifndef ZEROOS_DESKTOP_WEBDOM_H
#define ZEROOS_DESKTOP_WEBDOM_H

/* Document tree for the browser content side (webdom).
 *
 * STATUS: PARTIAL.  Verified on the host only, by unit tests (test_webdom.c).
 *
 * A lenient HTML subset parser over fixed storage: no heap.  Supported:
 *   - elements with lowercase names (letters, digits, '-'), nested up to
 *     WD_DEPTH levels;
 *   - attributes with double-quoted, single-quoted or bare values;
 *   - void elements (br, img, hr, meta, link, input, wbr, area, base, col,
 *     embed, source, track, param) and self-closing syntax;
 *   - comments, doctype and processing instructions, skipped;
 *   - script and style, whose content is raw text up to their end tag;
 *   - entities &amp; &lt; &gt; &quot; &apos; &#39; in text and attributes;
 *     any other '&' is kept literally.
 * Not supported: implied end tags (for example <p> closed by a block), the
 * HTML5 insertion modes, and any tree repair beyond ignoring an end tag that
 * matches no open element.  Those cases produce a plain nested tree, not the
 * HTML5 one.
 *
 * Nodes are stored in document order, so index 0 is the document root and a
 * scan by index is a document-order walk. */

#include <zeroos/desktop/common.h>

#define WD_NODES 256
#define WD_TEXT_MAX 8192
#define WD_TAG_MAX 16
#define WD_ATTRS 6
#define WD_ATTR_NAME_MAX 16
#define WD_DEPTH 32
#define WD_NONE (-1)

enum wd_kind {
    WD_ELEMENT = 1,
    WD_TEXT = 2
};

struct wd_attr {
    char name[WD_ATTR_NAME_MAX];
    uint32_t val_off;       /* into doc->text; the value is NUL-terminated there */
    uint32_t val_len;
};

struct wd_node {
    uint8_t kind;           /* enum wd_kind */
    uint8_t nattrs;
    char tag[WD_TAG_MAX];   /* elements: lowercase name; text: empty */
    int32_t parent;
    int32_t first_child;
    int32_t last_child;
    int32_t next;           /* next sibling */
    uint32_t text_off;      /* text nodes: into doc->text */
    uint32_t text_len;
    struct wd_attr attrs[WD_ATTRS];
};

/* Caller-owned (about 60 KB); keep it off small stacks. */
struct wd_doc {
    struct wd_node nodes[WD_NODES];
    uint32_t count;
    char text[WD_TEXT_MAX];
    uint32_t text_used;
};

/* Resets the document to an empty root element named "#document". */
void wd_init(struct wd_doc *d);

/* Parses src (len bytes) into d, replacing its contents.  Returns 0, or
 * -ZD_EINVAL for a NULL argument, -ZD_ENOSPC when the node pool is full,
 * -ZD_EOVERFLOW for a text, tag, attribute or nesting limit.  On error the
 * document is left partial and must not be used. */
int wd_parse(struct wd_doc *d, const char *src, uint32_t len);

/* First element (in document order) with this tag, or WD_NONE. */
int32_t wd_find_tag(const struct wd_doc *d, const char *tag);

/* First element with id attribute equal to id, or WD_NONE. */
int32_t wd_find_id(const struct wd_doc *d, const char *id);

/* Attribute value (NUL-terminated, lives in doc->text), or NULL when absent. */
const char *wd_attr(const struct wd_doc *d, int32_t node, const char *name);

/* Writes the concatenated text of node and its descendants into out, NUL
 * terminated.  Returns the length, or -ZD_EOVERFLOW if it does not fit. */
int wd_text_content(const struct wd_doc *d, int32_t node, char *out, uint32_t cap);

/* 1 for void elements (no end tag, no children). */
int wd_is_void(const char *tag);

#endif
