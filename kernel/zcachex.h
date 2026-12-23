#ifndef ZEROOS_ZCACHEX_H
#define ZEROOS_ZCACHEX_H

#include "types.h"

/*
 * Z-CacheX — Pinned Hot-Metadata & Auto-Evicting Warm Cache Index.
 *
 * Tracks up to 128 hot entries (ZJFS metadata blocks, glyph atlases, app launch
 * headers). Supports the locked G560 warm-cache policy (140-220 MB idle desktop
 * with automatic discardable shrink when heavy 1080p ZVAE / app pressure hits!).
 */

#define ZCACHEX_MAX_ENTRIES 128U

struct zcachex_entry {
    uint64_t key_hash;
    uint32_t bytes;
    uint32_t last_use_tick;
    uint8_t valid;
    uint8_t pinned; /* 1 = protected hot metadata, 0 = discardable under pressure */
    uint8_t reserved[2];
};

struct zcachex_table {
    uint32_t budget_bytes;
    uint32_t used_bytes;
    uint32_t active_count;
    uint32_t reserved;
    uint64_t hits;
    uint64_t misses;
    uint64_t evictions;
    struct zcachex_entry entries[ZCACHEX_MAX_ENTRIES];
};

void zcachex_init(struct zcachex_table *tab, uint32_t budget_bytes);
int zcachex_insert(struct zcachex_table *tab, uint64_t key_hash,
                   uint32_t bytes, int pinned, uint32_t now_tick);
int zcachex_touch(struct zcachex_table *tab, uint64_t key_hash,
                  uint32_t now_tick, uint32_t *bytes_out);
/* Evicts oldest discardable entries until used_bytes <= target_bytes. */
uint32_t zcachex_shrink_to(struct zcachex_table *tab, uint32_t target_bytes);

#endif
