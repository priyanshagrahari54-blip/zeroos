#ifndef ZEROOS_ZBOOTTRACE_H
#define ZEROOS_ZBOOTTRACE_H

#include "types.h"

/*
 * Z-BootTrace — Ultra-Lean LBA-Sorted Sequential Boot Prefetch Recorder.
 *
 * Designed for 5400-RPM SATA HDDs on 2 GB RAM:
 *  - Fixed static capacity (256 extents x 16 B = 4 KiB total, zero heap).
 *  - Coalesces adjacent/overlapping read extents during boot recording.
 *  - Sorts finalized extents in ascending LBA order so replay sweeps the
 *    HDD head sequentially instead of seeking randomly.
 *  - Invalidates cleanly whenever volume_generation changes (OS update).
 */

#define ZBOOTTRACE_MAGIC               0x5A42545241434531ULL /* "ZBTRACE1" */
#define ZBOOTTRACE_MAX_EXTENTS         256U
#define ZBOOTTRACE_MAX_EXTENT_SECTORS  1024U /* 512 KiB cap per extent (512B sect) */
#define ZBOOTTRACE_MAX_TOTAL_SECTORS   32768U /* 16 MiB total boot prefetch cap */

struct zboottrace_extent {
    uint64_t lba;
    uint32_t sectors;
    uint32_t reserved;
};

struct zboottrace_plan {
    uint64_t magic;
    uint32_t volume_generation;
    uint32_t count;
    uint32_t total_sectors;
    uint8_t finalized;
    uint8_t overflowed;
    uint8_t reserved[2];
    struct zboottrace_extent extents[ZBOOTTRACE_MAX_EXTENTS];
};

void zboottrace_init(struct zboottrace_plan *plan, uint32_t volume_generation);
int zboottrace_record(struct zboottrace_plan *plan, uint64_t lba, uint32_t sectors);
int zboottrace_finalize_sorted(struct zboottrace_plan *plan);
int zboottrace_valid_for_generation(const struct zboottrace_plan *plan,
                                    uint32_t volume_generation);

#endif
