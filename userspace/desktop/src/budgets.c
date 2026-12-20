/* Bounded desktop resource budgets.  See budgets.h. */
#include <zeroos/desktop/budgets.h>

static int kind_valid(enum zd_budget_kind kind) {
    return (int)kind >= 0 && (int)kind < (int)ZD_BUDGET_KINDS;
}

void zd_budgets_init(struct zd_budgets *budgets) {
    uint32_t i;

    if (!budgets)
        return;
    for (i = 0; i < ZD_BUDGET_MAX_ENTRIES; ++i) {
        budgets->entries[i].in_use = 0;
        budgets->entries[i].kind = 0;
        budgets->entries[i].key = 0;
        budgets->entries[i].bytes = 0;
        budgets->entries[i].stamp = 0;
        budgets->entries[i].generation = 0;
    }
    for (i = 0; i < ZD_BUDGET_KINDS; ++i) {
        budgets->kinds[i].budget_bytes = 0;
        budgets->kinds[i].used_bytes = 0;
        budgets->kinds[i].max_entries = 0;
        budgets->kinds[i].entry_count = 0;
        budgets->kinds[i].evictions = 0;
        budgets->kinds[i].refusals = 0;
    }
    budgets->kinds[ZD_BUDGET_THUMBNAIL].budget_bytes =
        ZD_BUDGET_DEFAULT_THUMBNAIL_BYTES;
    budgets->kinds[ZD_BUDGET_THUMBNAIL].max_entries = ZD_BUDGET_DEFAULT_ENTRIES;
    budgets->kinds[ZD_BUDGET_ICON].budget_bytes = ZD_BUDGET_DEFAULT_ICON_BYTES;
    budgets->kinds[ZD_BUDGET_ICON].max_entries = ZD_BUDGET_DEFAULT_ENTRIES;
    budgets->kinds[ZD_BUDGET_GLYPH].budget_bytes = ZD_BUDGET_DEFAULT_GLYPH_BYTES;
    budgets->kinds[ZD_BUDGET_GLYPH].max_entries = ZD_BUDGET_DEFAULT_ENTRIES;
    budgets->tick = 0;
    budgets->budget_per_tick = ZD_BUDGET_DEFAULT_PER_TICK;
    budgets->generation = 1;
    budgets->stamp_seq = 0;
    budgets->stats.hits = budgets->stats.misses = 0;
    budgets->stats.inserts = budgets->stats.evictions = 0;
    budgets->stats.refusals = budgets->stats.rate_limited = 0;
    budgets->stats.generated_this_tick = 0;
}

int zd_budget_set_limits(struct zd_budgets *budgets, enum zd_budget_kind kind,
                         uint64_t budget_bytes, uint32_t max_entries) {
    if (!budgets || !kind_valid(kind))
        return -22;
    if (max_entries == 0 || max_entries > ZD_BUDGET_MAX_ENTRIES)
        return -22;
    budgets->kinds[(uint32_t)kind].budget_bytes = budget_bytes;
    budgets->kinds[(uint32_t)kind].max_entries = max_entries;
    /* Shrink to fit immediately: evict until within the new limits. */
    while (budgets->kinds[(uint32_t)kind].used_bytes > budget_bytes ||
           budgets->kinds[(uint32_t)kind].entry_count > max_entries) {
        uint32_t i, victim = ZD_BUDGET_MAX_ENTRIES;
        for (i = 0; i < ZD_BUDGET_MAX_ENTRIES; ++i) {
            if (!budgets->entries[i].in_use ||
                budgets->entries[i].kind != (uint32_t)kind)
                continue;
            if (victim == ZD_BUDGET_MAX_ENTRIES ||
                budgets->entries[i].stamp < budgets->entries[victim].stamp)
                victim = i;
        }
        if (victim == ZD_BUDGET_MAX_ENTRIES)
            break;
        budgets->kinds[(uint32_t)kind].used_bytes -=
            budgets->entries[victim].bytes;
        --budgets->kinds[(uint32_t)kind].entry_count;
        ++budgets->kinds[(uint32_t)kind].evictions;
        ++budgets->stats.evictions;
        budgets->entries[victim].in_use = 0;
    }
    return 0;
}

void zd_budgets_advance_tick(struct zd_budgets *budgets) {
    if (!budgets)
        return;
    ++budgets->tick;
    budgets->stats.generated_this_tick = 0;
}

static struct zd_budget_entry *find_entry(struct zd_budgets *budgets,
                                          enum zd_budget_kind kind,
                                          uint32_t key) {
    uint32_t i;
    for (i = 0; i < ZD_BUDGET_MAX_ENTRIES; ++i)
        if (budgets->entries[i].in_use &&
            budgets->entries[i].kind == (uint32_t)kind &&
            budgets->entries[i].key == key)
            return &budgets->entries[i];
    return 0;
}

int zd_budget_lookup(struct zd_budgets *budgets, enum zd_budget_kind kind,
                     uint32_t key, uint64_t *bytes_out) {
    struct zd_budget_entry *entry;

    if (!budgets || !kind_valid(kind))
        return 0;
    entry = find_entry(budgets, kind, key);
    if (!entry) {
        ++budgets->stats.misses;
        return 0;
    }
    /* Refresh LRU position with a strictly increasing stamp. */
    entry->stamp = ++budgets->stamp_seq;
    ++budgets->stats.hits;
    if (bytes_out)
        *bytes_out = entry->bytes;
    return 1;
}

int zd_budget_reserve_generation(struct zd_budgets *budgets,
                                 enum zd_budget_kind kind, uint32_t key,
                                 uint64_t bytes, uint32_t *generation_out) {
    uint32_t k;

    if (!budgets || !kind_valid(kind) || key == 0 || bytes == 0)
        return -22;
    k = (uint32_t)kind;
    /* A resource larger than the whole budget for its kind can never be
     * cached: refuse it up front rather than evicting everything. */
    if (bytes > budgets->kinds[k].budget_bytes) {
        ++budgets->kinds[k].refusals;
        ++budgets->stats.refusals;
        return -28;
    }
    if (budgets->stats.generated_this_tick >= budgets->budget_per_tick) {
        ++budgets->stats.rate_limited;
        return -11; /* -EAGAIN: defer generation to a later tick */
    }
    ++budgets->stats.generated_this_tick;
    if (generation_out)
        *generation_out = budgets->generation++;
    return 0;
}

int zd_budget_commit(struct zd_budgets *budgets, enum zd_budget_kind kind,
                     uint32_t key, uint64_t bytes, uint32_t generation) {
    uint32_t k, i;
    struct zd_budget_entry *entry;

    if (!budgets || !kind_valid(kind) || key == 0 || bytes == 0 ||
        generation == 0)
        return -22;
    k = (uint32_t)kind;
    if (bytes > budgets->kinds[k].budget_bytes) {
        ++budgets->kinds[k].refusals;
        ++budgets->stats.refusals;
        return -28;
    }
    /* Replace an existing entry for the same key in place. */
    entry = find_entry(budgets, kind, key);
    if (entry) {
        budgets->kinds[k].used_bytes -= entry->bytes;
        entry->bytes = bytes;
        entry->generation = generation;
        budgets->kinds[k].used_bytes += bytes;
        entry->stamp = ++budgets->stamp_seq;
        ++budgets->stats.inserts;
        return 0;
    }
    /* Make room: evict LRU entries of this kind until it fits. */
    while (budgets->kinds[k].used_bytes + bytes >
               budgets->kinds[k].budget_bytes ||
           budgets->kinds[k].entry_count >= budgets->kinds[k].max_entries) {
        uint32_t victim = ZD_BUDGET_MAX_ENTRIES;
        for (i = 0; i < ZD_BUDGET_MAX_ENTRIES; ++i) {
            if (!budgets->entries[i].in_use ||
                budgets->entries[i].kind != k)
                continue;
            if (victim == ZD_BUDGET_MAX_ENTRIES ||
                budgets->entries[i].stamp < budgets->entries[victim].stamp)
                victim = i;
        }
        if (victim == ZD_BUDGET_MAX_ENTRIES)
            return -28;
        budgets->kinds[k].used_bytes -= budgets->entries[victim].bytes;
        --budgets->kinds[k].entry_count;
        ++budgets->kinds[k].evictions;
        ++budgets->stats.evictions;
        budgets->entries[victim].in_use = 0;
    }
    for (i = 0; i < ZD_BUDGET_MAX_ENTRIES; ++i) {
        if (!budgets->entries[i].in_use) {
            budgets->entries[i].in_use = 1;
            budgets->entries[i].kind = k;
            budgets->entries[i].key = key;
            budgets->entries[i].bytes = bytes;
            budgets->entries[i].generation = generation;
            budgets->entries[i].stamp = ++budgets->stamp_seq;
            budgets->kinds[k].used_bytes += bytes;
            ++budgets->kinds[k].entry_count;
            ++budgets->stats.inserts;
            return 0;
        }
    }
    return -28;
}

int zd_budget_invalidate(struct zd_budgets *budgets, enum zd_budget_kind kind,
                         uint32_t key) {
    struct zd_budget_entry *entry;

    if (!budgets || !kind_valid(kind))
        return 0;
    entry = find_entry(budgets, kind, key);
    if (!entry)
        return 0;
    budgets->kinds[(uint32_t)kind].used_bytes -= entry->bytes;
    --budgets->kinds[(uint32_t)kind].entry_count;
    entry->in_use = 0;
    return 1;
}

uint32_t zd_budget_clear_kind(struct zd_budgets *budgets,
                              enum zd_budget_kind kind) {
    uint32_t i, removed = 0;

    if (!budgets || !kind_valid(kind))
        return 0;
    for (i = 0; i < ZD_BUDGET_MAX_ENTRIES; ++i) {
        if (budgets->entries[i].in_use &&
            budgets->entries[i].kind == (uint32_t)kind) {
            budgets->entries[i].in_use = 0;
            ++removed;
        }
    }
    budgets->kinds[(uint32_t)kind].used_bytes = 0;
    budgets->kinds[(uint32_t)kind].entry_count = 0;
    return removed;
}

uint64_t zd_budget_used(const struct zd_budgets *budgets,
                        enum zd_budget_kind kind) {
    if (!budgets || !kind_valid(kind))
        return 0;
    return budgets->kinds[(uint32_t)kind].used_bytes;
}
