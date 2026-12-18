#ifndef ZEROOS_BLOCK_VALIDATION_H
#define ZEROOS_BLOCK_VALIDATION_H

#include "../types.h"

#define ZEROOS_BLOCK_MIN_SECTOR_SIZE 512U
#define ZEROOS_BLOCK_MAX_SECTOR_SIZE 4096U

static inline int zeroos_block_sector_size_valid(uint32_t sector_size) {
    return sector_size >= ZEROOS_BLOCK_MIN_SECTOR_SIZE &&
           sector_size <= ZEROOS_BLOCK_MAX_SECTOR_SIZE &&
           (sector_size & (sector_size - 1U)) == 0;
}

/* Validate using the full-width byte and sector counts; only narrow after
 * checking the device limit and uint32_t ABI range. */
static inline int zeroos_block_request_sector_count(uint64_t bytes,
                                                    uint32_t sector_size,
                                                    uint32_t max_sectors,
                                                    uint32_t *sectors_out) {
    uint64_t sectors;

    if (!sectors_out)
        return -1;
    *sectors_out = 0;
    if (!zeroos_block_sector_size_valid(sector_size) || bytes == 0 ||
        (bytes % sector_size) != 0)
        return -1;

    sectors = bytes / (uint64_t)sector_size;
    if (sectors == 0 || sectors > (uint64_t)max_sectors ||
        sectors > 0xffffffffULL)
        return -1;

    *sectors_out = (uint32_t)sectors;
    return 0;
}

#endif
