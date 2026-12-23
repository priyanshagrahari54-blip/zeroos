/* zreader — distraction-free reader mode (Sprint 6).
 *
 * Picks the article out of a parsed DOM (Readability-style density
 * scoring: skip nav/header/footer/aside/script/style, choose the text-
 * densest container) and produces a clean block list (title, headings,
 * paragraphs) that re-renders through the normal weblayout pipeline.
 *
 * Fixed caps, zero heap. All failures are error codes; nothing crashes.
 */
#ifndef ZEROOS_DESKTOP_ZREADER_H
#define ZEROOS_DESKTOP_ZREADER_H

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/webdom.h>

#define ZD_READER_BLOCKS     32
#define ZD_READER_BLOCK_CAP  512
#define ZD_READER_TITLE      96

struct zd_reader_block {
    uint8_t heading;                    /* 1 = heading line */
    char text[ZD_READER_BLOCK_CAP];
};

struct zd_reader_doc {
    char title[ZD_READER_TITLE];
    struct zd_reader_block blocks[ZD_READER_BLOCKS];
    uint32_t block_count;
    uint32_t words;                     /* extracted word count */
};

/* Extract the article from a parsed DOM into `out`.
 * Returns 0 on success, -ZD_EINVAL on bad args, -ZD_ENOENT when the DOM
 * holds no article text. Title falls back to the first heading, then
 * "Untitled". Tiny text crumbs (< 8 chars) are dropped. */
int zd_reader_extract(const struct zd_webdom *dom, struct zd_reader_doc *out);

/* Build a clean synthetic DOM (H1 title + one block element per reader
 * block) for zd_weblayout_run()/zd_weblayout_paint(). Text that does not
 * fit the DOM text arena is dropped block-wise. Returns 0 or negative
 * (-ZD_EINVAL / -ZD_EOVERFLOW when the node table fills). */
int zd_reader_to_dom(const struct zd_reader_doc *doc, struct zd_webdom *dom);

#endif
