#ifndef ZEROOS_DESKTOP_BUDGETS_H
#define ZEROOS_DESKTOP_BUDGETS_H

/* Bounded desktop resource budgets (Section R of
 * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md).
 *
 * One small, host-testable LRU cache core for the desktop's derived
 * resources — thumbnails, icons and glyphs — plus the generation budget
 * that stops a thumbnail/icon/glyph producer from running away in one tick:
 *
 *   - every kind has its own entry cap and byte budget;
 *   - entries are evicted LRU when the budget would be exceeded, never
 *     silently over budget (an entry larger than the whole budget for its
 *     kind is refused with -28 and counted);
 *   - a producer may generate at most `budget_per_tick` entries per tick;
 *     excess requests are counted and refused (-11 = -EAGAIN) so the shell
 *     can defer them to the next tick instead of blocking the frame;
 *   - a cache lookup reports hit/miss so the shell never regenerates a
 *     resource that is still cached.
 *
 * Documented in docs/ZEROOS_MASTER/DESKTOP_RELIABILITY.md. Freestanding, no
 * libc, fixed capacity. */

#include <stdint.h>

#define ZD_BUDGET_MAX_ENTRIES 64U
#define ZD_BUDGET_KINDS 3U
#define ZD_BUDGET_DEFAULT_THUMBNAIL_BYTES (4ULL * 1024ULL * 1024ULL)
#define ZD_BUDGET_DEFAULT_ICON_BYTES (1ULL * 1024ULL * 1024ULL)
#define ZD_BUDGET_DEFAULT_GLYPH_BYTES (256ULL * 1024ULL)
#define ZD_BUDGET_DEFAULT_ENTRIES 16U
#define ZD_BUDGET_DEFAULT_PER_TICK 4U

enum zd_budget_kind {
    ZD_BUDGET_THUMBNAIL = 0,
    ZD_BUDGET_ICON = 1,
    ZD_BUDGET_GLYPH = 2
};

struct zd_budget_entry {
    uint32_t in_use;
    uint32_t kind;
    uint32_t key;
    uint64_t bytes;
    uint64_t stamp; /* LRU tick */
    uint32_t generation;
};

struct zd_budget_kind_state {
    uint64_t budget_bytes;
    uint64_t used_bytes;
    uint32_t max_entries;
    uint32_t entry_count;
    uint64_t evictions;
    uint64_t refusals;
};

struct zd_budget_stats {
    uint64_t hits, misses, inserts, evictions, refusals, rate_limited;
    uint64_t generated_this_tick;
};

struct zd_budgets {
    struct zd_budget_entry entries[ZD_BUDGET_MAX_ENTRIES];
    struct zd_budget_kind_state kinds[ZD_BUDGET_KINDS];
    uint64_t tick;
    uint32_t budget_per_tick;
    uint32_t generation;
    uint64_t stamp_seq;
    struct zd_budget_stats stats;
};

void zd_budgets_init(struct zd_budgets *budgets);
/* Configure one kind's ceilings (0 budget = kind disabled, refuses all). */
int zd_budget_set_limits(struct zd_budgets *budgets, enum zd_budget_kind kind,
                         uint64_t budget_bytes, uint32_t max_entries);
/* Advance the tick clock and reset the per-tick generation budget. */
void zd_budgets_advance_tick(struct zd_budgets *budgets);
/* Look up a derived resource. Returns 1 on a hit (bytes_out/stamp refreshed),
 * 0 on a miss. */
int zd_budget_lookup(struct zd_budgets *budgets, enum zd_budget_kind kind,
                     uint32_t key, uint64_t *bytes_out);
/* Reserve a slot to generate a resource. Returns 0 when generation is
 * allowed (counting it against this tick's budget), -11 (-EAGAIN) when the
 * per-tick budget is exhausted, -28 (-ENOSPC) when the resource cannot fit
 * the kind's budget at all, -22 for bad arguments. */
int zd_budget_reserve_generation(struct zd_budgets *budgets,
                                 enum zd_budget_kind kind, uint32_t key,
                                 uint64_t bytes, uint32_t *generation_out);
/* Publish a reserved generation; evicts LRU entries of the same kind until
 * the new entry fits. */
int zd_budget_commit(struct zd_budgets *budgets, enum zd_budget_kind kind,
                     uint32_t key, uint64_t bytes, uint32_t generation);
/* Invalidate one entry (e.g. source file changed). Returns 1 when removed. */
int zd_budget_invalidate(struct zd_budgets *budgets, enum zd_budget_kind kind,
                         uint32_t key);
/* Drop every entry of one kind (existing cache for that kind). Returns count. */
uint32_t zd_budget_clear_kind(struct zd_budgets *budgets,
                              enum zd_budget_kind kind);
uint64_t zd_budget_used(const struct zd_budgets *budgets,
                        enum zd_budget_kind kind);

#endif
