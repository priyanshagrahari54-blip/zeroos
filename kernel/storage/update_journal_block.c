#include <zeroos/desktop/update_journal_store.h>
#include "update_journal_block.h"
#include "block.h"
#include "errno.h"

/* Validate on every call as well as initialization: reject unsuitable devices
 * or out-of-range sectors before issuing I/O. Block layer checks device state
 * and partition permissions again at request submission. */
static int journal_valid(const struct update_journal_block *j) {
    const struct block_device *part;
    if (!j || !(part=j->partition) || !part->parent || !part->in_use ||
        !part->parent->in_use ||
        part->sector_size!=UPDATE_JOURNAL_BLOCK_SECTOR_SIZE ||
        part->parent->sector_size!=UPDATE_JOURNAL_BLOCK_SECTOR_SIZE ||
        (part->flags & BLOCK_DEV_READ_ONLY) ||
        (part->parent->flags & BLOCK_DEV_READ_ONLY) ||
        j->lba[0]>=part->sectors || j->lba[1]>=part->sectors ||
        j->lba[0]==j->lba[1])
        return 0;
    return 1;
}
int update_journal_block_init(struct update_journal_block *j,
                              struct block_device *part,
                              uint64_t first,uint64_t second) {
    struct update_journal_block candidate={part,{first,second}};
    if (!j || !journal_valid(&candidate)) return -SE_INVAL;
    *j=candidate;
    return 0;
}
int update_journal_block_read(void *ctx,unsigned slot,uint8_t *sector) {
    struct update_journal_block *j=ctx;
    uint32_t aligned[UPDATE_JOURNAL_BLOCK_SECTOR_SIZE / sizeof(uint32_t)];
    uint8_t *bytes=(uint8_t *)aligned;
    int rc;
    if (!journal_valid(j) || slot>=2 || !sector) return -SE_INVAL;
    /* block_request_add_buffer requires four-byte alignment, while the
     * journal interface permits arbitrary byte-aligned sector buffers. */
    rc=block_rw(j->partition,BLOCK_OP_READ,j->lba[slot],aligned,
                UPDATE_JOURNAL_BLOCK_SECTOR_SIZE,BLOCK_PRIO_FOREGROUND);
    if (rc) return rc;
    for (uint32_t i=0;i<UPDATE_JOURNAL_BLOCK_SECTOR_SIZE;++i)
        sector[i]=bytes[i];
    return 0;
}
int update_journal_block_write(void *ctx,unsigned slot,const uint8_t *sector) {
    struct update_journal_block *j=ctx;
    uint32_t aligned[UPDATE_JOURNAL_BLOCK_SECTOR_SIZE / sizeof(uint32_t)];
    uint8_t *bytes=(uint8_t *)aligned;
    if (!journal_valid(j) || slot>=2 || !sector) return -SE_INVAL;
    for (uint32_t i=0;i<UPDATE_JOURNAL_BLOCK_SECTOR_SIZE;++i)
        bytes[i]=sector[i];
    return block_rw(j->partition,BLOCK_OP_WRITE,j->lba[slot],aligned,
                    UPDATE_JOURNAL_BLOCK_SECTOR_SIZE,BLOCK_PRIO_FOREGROUND);
}
int update_journal_block_flush(void *ctx) {
    struct update_journal_block *j=ctx;
    if (!journal_valid(j)) return -SE_INVAL;
    return block_flush(j->partition,BLOCK_PRIO_FOREGROUND);
}
int update_journal_block_bind(struct update_journal_block *j,
                              struct zd_journal_sector_ops *out) {
    if (!journal_valid(j) || !out) return -SE_INVAL;
    out->read=update_journal_block_read;
    out->write=update_journal_block_write;
    out->flush=update_journal_block_flush;
    out->ctx=j;
    return 0;
}
