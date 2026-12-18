#ifndef ZEROOS_UPDATE_SLOTS_BLOCK_H
#define ZEROOS_UPDATE_SLOTS_BLOCK_H
#include "../types.h"
struct block_device;

/* Bounded A/B slot I/O adapter. The provisioner must exclusively reserve the
 * two distinct non-overlapping partitions and hold their lifetimes; this API
 * does not discover partitions, grant permission, select a boot image, or
 * ensure they do not contain filesystems/other live data. Serialize callers. */
#define UPDATE_SLOT_BLOCK_SECTOR_SIZE 512u
struct update_slots_block {
    struct block_device *slot[2];
    uint32_t sectors_per_slot;
};
int update_slots_block_init(struct update_slots_block *slots,
                            struct block_device *a,struct block_device *b,
                            uint32_t sectors_per_slot);
int update_slots_block_read(void *ctx,unsigned slot,uint32_t sector,uint8_t *out);
int update_slots_block_write(void *ctx,unsigned slot,uint32_t sector,const uint8_t *in);
int update_slots_block_flush(void *ctx);
#endif
