#include "zcachex.h"

void zcachex_init(struct zcachex_table *tab, uint32_t budget_bytes) {
    if (!tab)
        return;
    tab->budget_bytes = budget_bytes;
    tab->used_bytes = 0U;
    tab->active_count = 0U;
    tab->reserved = 0U;
    tab->hits = 0ULL;
    tab->misses = 0ULL;
    tab->evictions = 0ULL;
    for (uint32_t i = 0U; i < ZCACHEX_MAX_ENTRIES; ++i) {
        tab->entries[i].key_hash = 0ULL;
        tab->entries[i].bytes = 0U;
        tab->entries[i].last_use_tick = 0U;
        tab->entries[i].valid = 0U;
        tab->entries[i].pinned = 0U;
        tab->entries[i].reserved[0] = tab->entries[i].reserved[1] = 0U;
    }
}

static int evict_one_lru(struct zcachex_table *tab) {
    int victim = -1;
    uint32_t oldest = 0xFFFFFFFFU;
    for (uint32_t i = 0U; i < ZCACHEX_MAX_ENTRIES; ++i) {
        if (tab->entries[i].valid && !tab->entries[i].pinned) {
            if (victim < 0 || tab->entries[i].last_use_tick < oldest) {
                oldest = tab->entries[i].last_use_tick;
                victim = (int)i;
            }
        }
    }
    if (victim < 0)
        return -1;
    tab->used_bytes -= tab->entries[victim].bytes;
    tab->active_count--;
    tab->entries[victim].valid = 0U;
    tab->entries[victim].bytes = 0U;
    tab->evictions++;
    return 0;
}

uint32_t zcachex_shrink_to(struct zcachex_table *tab, uint32_t target_bytes) {
    if (!tab)
        return 0U;
    uint32_t evicted = 0U;
    while (tab->used_bytes > target_bytes) {
        if (evict_one_lru(tab) != 0)
            break;
        evicted++;
    }
    return evicted;
}

int zcachex_insert(struct zcachex_table *tab, uint64_t key_hash,
                   uint32_t bytes, int pinned, uint32_t now_tick) {
    if (!tab || bytes == 0U || bytes > tab->budget_bytes)
        return -1;
    /* Replace existing entry with same key if present. */
    for (uint32_t i = 0U; i < ZCACHEX_MAX_ENTRIES; ++i) {
        if (tab->entries[i].valid && tab->entries[i].key_hash == key_hash) {
            tab->used_bytes -= tab->entries[i].bytes;
            while (tab->used_bytes + bytes > tab->budget_bytes) {
                if (evict_one_lru(tab) != 0) {
                    tab->used_bytes += tab->entries[i].bytes;
                    return -1;
                }
            }
            tab->entries[i].bytes = bytes;
            tab->entries[i].pinned = pinned ? 1U : 0U;
            tab->entries[i].last_use_tick = now_tick;
            tab->used_bytes += bytes;
            return 0;
        }
    }

    while (tab->used_bytes + bytes > tab->budget_bytes) {
        if (evict_one_lru(tab) != 0)
            return -1;
    }

    int slot = -1;
    for (uint32_t i = 0U; i < ZCACHEX_MAX_ENTRIES; ++i) {
        if (!tab->entries[i].valid) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) {
        if (evict_one_lru(tab) != 0)
            return -1;
        for (uint32_t i = 0U; i < ZCACHEX_MAX_ENTRIES; ++i) {
            if (!tab->entries[i].valid) {
                slot = (int)i;
                break;
            }
        }
    }
    if (slot < 0)
        return -1;

    tab->entries[slot].key_hash = key_hash;
    tab->entries[slot].bytes = bytes;
    tab->entries[slot].last_use_tick = now_tick;
    tab->entries[slot].valid = 1U;
    tab->entries[slot].pinned = pinned ? 1U : 0U;
    tab->used_bytes += bytes;
    tab->active_count++;
    return 0;
}

int zcachex_touch(struct zcachex_table *tab, uint64_t key_hash,
                  uint32_t now_tick, uint32_t *bytes_out) {
    if (!tab)
        return -1;
    for (uint32_t i = 0U; i < ZCACHEX_MAX_ENTRIES; ++i) {
        if (tab->entries[i].valid && tab->entries[i].key_hash == key_hash) {
            tab->entries[i].last_use_tick = now_tick;
            tab->hits++;
            if (bytes_out)
                *bytes_out = tab->entries[i].bytes;
            return 0;
        }
    }
    tab->misses++;
    return -1;
}
