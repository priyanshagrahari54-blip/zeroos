/* ZBrowser HTML tokenizer + DOM (Stage 7 browser core).
 *
 * A bounded, resumable HTML subset parser producing a fixed-pool DOM:
 * no heap, no recursion, hard caps on nodes/text/attributes/depth.  The
 * tokenizer consumes the document in caller-chosen byte budgets, so the
 * engine parses incrementally without unbounded stalls.
 *
 * Security posture (fail closed, by design):
 *  - script/style content is captured as INERT text and never executed;
 *    ZBrowser has no script engine — XSS surface is gone, not mitigated;
 *  - event-handler attributes (on*) are dropped at parse time;
 *  - inline style attributes are kept for the zcss engine (which parses
 *    a safe property subset: colours, sizes, alignment, display)
 *  - javascript:, vbscript:, data: and file: URL values are dropped
 *    from href/src/action attributes;
 *  - nesting depth, tag length and attribute sizes are hard-capped.
 */
#ifndef ZEROOS_DESKTOP_WEBDOM_H
#define ZEROOS_DESKTOP_WEBDOM_H

#include <stdint.h>
#include <zeroos/desktop/common.h>

/* Real-page budget (tools/realweb fixtures): a stripped GitHub repo
 * page is ~1.3k elements / ~1.4k attrs / depth ~36; pools carry 2x that
 * so live pages lay out past the fold.  Fixed caps, no growth. */
#ifndef ZD_WEBDOM_NODES
#define ZD_WEBDOM_NODES      2048
#endif
#ifndef ZD_WEBDOM_TEXT_CAP
#define ZD_WEBDOM_TEXT_CAP   32768u
#endif
#ifndef ZD_WEBDOM_ATTRS
#define ZD_WEBDOM_ATTRS      1536
#endif
#define ZD_WEBDOM_ATTR_NAME  16
#define ZD_WEBDOM_ATTR_VALUE 96
#define ZD_WEBDOM_DEPTH      48
#define ZD_WEBDOM_TAG_NAME   12
#define ZD_WEBDOM_NIL        0xffffu

enum zd_webdom_kind {
    ZD_WEBDOM_ROOT = 0,
    ZD_WEBDOM_ELEMENT,
    ZD_WEBDOM_TEXT
};

enum zd_webdom_tag {
    ZD_TAG_UNKNOWN = 0,
    ZD_TAG_HTML, ZD_TAG_HEAD, ZD_TAG_BODY, ZD_TAG_TITLE,
    ZD_TAG_H1, ZD_TAG_H2, ZD_TAG_H3, ZD_TAG_H4, ZD_TAG_H5, ZD_TAG_H6,
    ZD_TAG_P, ZD_TAG_DIV, ZD_TAG_SPAN, ZD_TAG_A,
    ZD_TAG_UL, ZD_TAG_OL, ZD_TAG_LI,
    ZD_TAG_IMG, ZD_TAG_BR, ZD_TAG_HR,
    ZD_TAG_B, ZD_TAG_STRONG, ZD_TAG_I, ZD_TAG_EM, ZD_TAG_U, ZD_TAG_CODE,
    ZD_TAG_PRE, ZD_TAG_BLOCKQUOTE,
    ZD_TAG_NAV, ZD_TAG_HEADER, ZD_TAG_FOOTER,
    ZD_TAG_SECTION, ZD_TAG_ARTICLE, ZD_TAG_ASIDE,
    ZD_TAG_FORM, ZD_TAG_INPUT, ZD_TAG_BUTTON, ZD_TAG_LABEL,
    ZD_TAG_DL, ZD_TAG_DT, ZD_TAG_DD,
    ZD_TAG_SCRIPT, ZD_TAG_STYLE,
    ZD_TAG_META, ZD_TAG_LINK, ZD_TAG_CANVAS,
    ZD_TAG_VIDEO, ZD_TAG_AUDIO, ZD_TAG_COUNT
};

enum zd_webdom_flags {
    ZD_WEBDOM_F_INERT  = 1u << 0,  /* script/style body: never execute */
    ZD_WEBDOM_F_VOID   = 1u << 1,  /* no children (br/hr/img/...) */
    ZD_WEBDOM_F_BLOCK  = 1u << 2,  /* block-level for layout */
    ZD_WEBDOM_F_HEADING= 1u << 3
};

struct zd_webdom_attr {
    uint16_t next;
    char name[ZD_WEBDOM_ATTR_NAME];
    char value[ZD_WEBDOM_ATTR_VALUE];
};

struct zd_webdom_node {
    uint8_t kind;              /* enum zd_webdom_kind */
    uint8_t flags;             /* enum zd_webdom_flags */
    uint16_t tag;              /* enum zd_webdom_tag */
    uint16_t parent, first_child, last_child, next;
    uint32_t text_off;         /* TEXT: offset into the text arena */
    uint32_t text_len;
    uint16_t attr_first;
};

enum zd_webdom_parse_state {
    ZD_WEBDOM_PARSING = 0,
    ZD_WEBDOM_DONE = 1
};

struct zd_webdom {
    struct zd_webdom_node nodes[ZD_WEBDOM_NODES];
    struct zd_webdom_attr attrs[ZD_WEBDOM_ATTRS];
    char text[ZD_WEBDOM_TEXT_CAP];
    uint16_t stack[ZD_WEBDOM_DEPTH];
    uint8_t stack_len;
    uint32_t text_len;
    uint16_t node_count, attr_count;
    uint32_t pos;              /* bytes consumed from the document */
    uint8_t state;             /* enum zd_webdom_parse_state */
    uint8_t raw_tag;           /* in rawtext: which element, 0 = none */
    uint8_t ws_pending;        /* whitespace collapse state */
    struct {
        uint32_t nodes_used, text_used, attrs_used, dropped_attrs,
                 entities, truncated, depth_rejects;
    } stats;
};

void zd_webdom_init(struct zd_webdom *d);
void zd_webdom_reset(struct zd_webdom *d);

/* Consume up to `budget` bytes of `html` (full length `len`) starting
 * at the internal cursor.  Returns 1 when the document is complete,
 * 0 when another call is needed (budget exhausted), <0 on error.
 * `html` must stay stable across calls until parsing completes. */
int zd_webdom_parse(struct zd_webdom *d, const char *html, uint32_t len,
                    uint32_t budget);

uint32_t zd_webdom_progress(const struct zd_webdom *d);
const struct zd_webdom_node *zd_webdom_node(const struct zd_webdom *d,
                                           uint16_t index);
uint16_t zd_webdom_root(const struct zd_webdom *d);

/* Attribute lookup (case-insensitive name); 0 found, -ZD_ENOENT. */
int zd_webdom_attr_get(const struct zd_webdom *d, uint16_t node,
                       const char *name, const char **value_out);

/* TEXT node payload (len_out bytes into the arena), or "". */
const char *zd_webdom_text(const struct zd_webdom *d,
                           const struct zd_webdom_node *node,
                           uint32_t *len_out);

/* <title> text (best effort, truncated to cap). */
int zd_webdom_title(const struct zd_webdom *d, char *out, uint32_t cap);

/* Navigable links: <a href> and <img src> that survived URL policy. */
uint32_t zd_webdom_link_count(const struct zd_webdom *d);
uint16_t zd_webdom_link_at(const struct zd_webdom *d, uint32_t index);

/* Bytes of pool capacity currently consumed (nodes+text+attrs). */
uint32_t zd_webdom_memory_used(const struct zd_webdom *d);

#endif /* ZEROOS_DESKTOP_WEBDOM_H */
