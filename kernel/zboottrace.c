#include "zboottrace.h"

void zboottrace_init(struct zboottrace_plan *plan, uint32_t volume_generation) {
    if (!plan)
        return;
    plan->magic = ZBOOTTRACE_MAGIC;
    plan->volume_generation = volume_generation;
    plan->count = 0U;
    plan->total_sectors = 0U;
    plan->finalized = 0U;
    plan->overflowed = 0U;
    plan->reserved[0] = 0U;
    plan->reserved[1] = 0U;
    for (uint32_t i = 0; i < ZBOOTTRACE_MAX_EXTENTS; ++i) {
        plan->extents[i].lba = 0ULL;
        plan->extents[i].sectors = 0U;
        plan->extents[i].reserved = 0U;
    }
}

int zboottrace_record(struct zboottrace_plan *plan, uint64_t lba, uint32_t sectors) {
    if (!plan || plan->magic != ZBOOTTRACE_MAGIC || plan->finalized)
        return -1;
    if (sectors == 0U)
        return 0;
    if (sectors > ZBOOTTRACE_MAX_EXTENT_SECTORS)
        sectors = ZBOOTTRACE_MAX_EXTENT_SECTORS;
    if (plan->total_sectors >= ZBOOTTRACE_MAX_TOTAL_SECTORS)
        return 0;
    if (sectors > ZBOOTTRACE_MAX_TOTAL_SECTORS - plan->total_sectors)
        sectors = ZBOOTTRACE_MAX_TOTAL_SECTORS - plan->total_sectors;

    /* Overflow-safe end check. */
    if (lba > (0xFFFFFFFFFFFFFFFFULL - (uint64_t)sectors))
        return -1;
    uint64_t end = lba + sectors;

    /* Fast path: coalesce with any adjacent or overlapping existing extent. */
    for (uint32_t i = 0; i < plan->count; ++i) {
        struct zboottrace_extent *e = &plan->extents[i];
        uint64_t e_end = e->lba + e->sectors;
        if (lba <= e_end && end >= e->lba) {
            uint64_t new_lba = lba < e->lba ? lba : e->lba;
            uint64_t new_end = end > e_end ? end : e_end;
            uint64_t merged = new_end - new_lba;
            if (merged <= ZBOOTTRACE_MAX_EXTENT_SECTORS) {
                uint32_t added = (uint32_t)(merged - e->sectors);
                if (added <= ZBOOTTRACE_MAX_TOTAL_SECTORS - plan->total_sectors) {
                    e->lba = new_lba;
                    e->sectors = (uint32_t)merged;
                    plan->total_sectors += added;
                    return 0;
                }
            }
        }
    }

    if (plan->count >= ZBOOTTRACE_MAX_EXTENTS) {
        plan->overflowed = 1U;
        return 0;
    }
    plan->extents[plan->count].lba = lba;
    plan->extents[plan->count].sectors = sectors;
    plan->extents[plan->count].reserved = 0U;
    plan->count++;
    plan->total_sectors += sectors;
    return 0;
}

int zboottrace_finalize_sorted(struct zboottrace_plan *plan) {
    if (!plan || plan->magic != ZBOOTTRACE_MAGIC)
        return -1;
    /* In-place insertion sort: zero recursion, optimal for <=256 extents. */
    for (uint32_t i = 1; i < plan->count; ++i) {
        struct zboottrace_extent key = plan->extents[i];
        uint32_t j = i;
        while (j > 0 && plan->extents[j - 1U].lba > key.lba) {
            plan->extents[j] = plan->extents[j - 1U];
            j--;
        }
        plan->extents[j] = key;
    }
    plan->finalized = 1U;
    return 0;
}

int zboottrace_valid_for_generation(const struct zboottrace_plan *plan,
                                    uint32_t volume_generation) {
    if (!plan || plan->magic != ZBOOTTRACE_MAGIC || !plan->finalized)
        return 0;
    return plan->volume_generation == volume_generation;
}
