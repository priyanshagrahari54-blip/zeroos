#ifndef ZEROOS_DESKTOP_ZSPEEDIAL_H
#define ZEROOS_DESKTOP_ZSPEEDIAL_H

/* zspeedial — new-tab speed dial (Sprint 6).
 *
 * Tracks visited sites in a fixed slot table and ranks the top tiles by
 * frequency with recency tie-break — the classic speed-dial grid.  Zero
 * heap, caps everywhere, eviction replaces the coldest entry when full.
 */

#include <zeroos/desktop/common.h>

#define ZD_SPEEDIAL_TILES 24
#define ZD_SPEEDIAL_URL   96
#define ZD_SPEEDIAL_TITLE 48

struct zd_speedial_entry {
    uint8_t used;
    char url[ZD_SPEEDIAL_URL];
    char title[ZD_SPEEDIAL_TITLE];
    uint32_t visits;
    uint64_t last_ms;
};

struct zd_speedial {
    struct zd_speedial_entry entries[ZD_SPEEDIAL_TILES];
    uint32_t used;
};

void zd_speedial_init(struct zd_speedial *s);

/* Record a visit (or update title/recency of an existing url).  Returns
 * 0 stored/updated, 1 rejected (url oversize / table full of hotter
 * entries), -ZD_EINVAL on bad args. */
int zd_speedial_visit(struct zd_speedial *s, const char *url,
                      const char *title, uint64_t now_ms);

/* Rank the top `cap` entries: visits descending, recency breaking ties.
 * Writes entry indices into `idx_out`, returns how many. */
uint32_t zd_speedial_rank(const struct zd_speedial *s, uint32_t *idx_out,
                          uint32_t cap);

/* Lookup / manage. */
int zd_speedial_get(const struct zd_speedial *s, const char *url,
                    struct zd_speedial_entry *out);
int zd_speedial_remove(struct zd_speedial *s, const char *url);
void zd_speedial_clear(struct zd_speedial *s);

#endif
