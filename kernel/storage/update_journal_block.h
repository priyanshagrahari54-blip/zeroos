#ifndef ZEROOS_UPDATE_JOURNAL_BLOCK_H
#define ZEROOS_UPDATE_JOURNAL_BLOCK_H
#include "../types.h"
struct block_device;
struct zd_journal_sector_ops;

/* Adapter for the update journal's sector callbacks. The provisioner must
 * reserve these two sectors exclusively on a dedicated partition; this API
 * does not create a partition, acquire ownership, or check its GPT type.
 * The owner must keep the partition alive and serialize all operations. */
#define UPDATE_JOURNAL_BLOCK_SECTOR_SIZE 512u
struct update_journal_block {
    struct block_device *partition;
    uint64_t lba[2];
};
int update_journal_block_init(struct update_journal_block *journal,
                              struct block_device *partition,
                              uint64_t first, uint64_t second);
int update_journal_block_read(void *ctx, unsigned slot, uint8_t *sector);
int update_journal_block_write(void *ctx, unsigned slot, const uint8_t *sector);
int update_journal_block_flush(void *ctx);
/* Populate the shared journal sector interface after successful init. */
int update_journal_block_bind(struct update_journal_block *journal,
                              struct zd_journal_sector_ops *out);
#endif
