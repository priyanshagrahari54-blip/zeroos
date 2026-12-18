#include "update_slots_block.h"
#include "block.h"
#include "errno.h"

/* Both slot views must be disjoint partitions of one physical device; this
 * makes one flush order both writes and avoids using the whole system disk. */
static int slots_valid(const struct update_slots_block *s) {
    const struct block_device *a,*b,*root;
    uint64_t a_end,b_end;
    if (!s || !(a=s->slot[0]) || !(b=s->slot[1]) || a==b ||
        !a->parent || a->parent!=b->parent || !(root=a->parent) ||
        root->parent || !root->in_use || !a->in_use || !b->in_use ||
        root->sector_size!=UPDATE_SLOT_BLOCK_SECTOR_SIZE ||
        a->sector_size!=UPDATE_SLOT_BLOCK_SECTOR_SIZE ||
        b->sector_size!=UPDATE_SLOT_BLOCK_SECTOR_SIZE ||
        ((root->flags|a->flags|b->flags)&BLOCK_DEV_READ_ONLY) ||
        !s->sectors_per_slot || s->sectors_per_slot>a->sectors ||
        s->sectors_per_slot>b->sectors || a->start_lba>root->sectors ||
        b->start_lba>root->sectors || a->sectors>root->sectors-a->start_lba ||
        b->sectors>root->sectors-b->start_lba)
        return 0;
    a_end=a->start_lba+a->sectors;
    b_end=b->start_lba+b->sectors;
    return a_end<=b->start_lba || b_end<=a->start_lba;
}
int update_slots_block_init(struct update_slots_block *s,struct block_device *a,
                            struct block_device *b,uint32_t sectors) {
    struct update_slots_block candidate={{a,b},sectors};
    if (!s || !slots_valid(&candidate)) return -SE_INVAL;
    *s=candidate;
    return 0;
}
int update_slots_block_read(void *ctx,unsigned slot,uint32_t sector,uint8_t *out) {
    struct update_slots_block *s=ctx;
    uint32_t aligned[UPDATE_SLOT_BLOCK_SECTOR_SIZE/sizeof(uint32_t)];
    uint8_t *bytes=(uint8_t *)aligned;
    int rc;
    if (!slots_valid(s) || slot>1 || sector>=s->sectors_per_slot || !out)
        return -SE_INVAL;
    rc=block_rw(s->slot[slot],BLOCK_OP_READ,sector,aligned,
                UPDATE_SLOT_BLOCK_SECTOR_SIZE,BLOCK_PRIO_FOREGROUND);
    if (rc) return rc;
    for (uint32_t i=0;i<UPDATE_SLOT_BLOCK_SECTOR_SIZE;++i) out[i]=bytes[i];
    return 0;
}
int update_slots_block_write(void *ctx,unsigned slot,uint32_t sector,const uint8_t *in) {
    struct update_slots_block *s=ctx;
    uint32_t aligned[UPDATE_SLOT_BLOCK_SECTOR_SIZE/sizeof(uint32_t)];
    uint8_t *bytes=(uint8_t *)aligned;
    if (!slots_valid(s) || slot>1 || sector>=s->sectors_per_slot || !in)
        return -SE_INVAL;
    for (uint32_t i=0;i<UPDATE_SLOT_BLOCK_SECTOR_SIZE;++i) bytes[i]=in[i];
    return block_rw(s->slot[slot],BLOCK_OP_WRITE,sector,aligned,
                    UPDATE_SLOT_BLOCK_SECTOR_SIZE,BLOCK_PRIO_FOREGROUND);
}
int update_slots_block_flush(void *ctx) {
    struct update_slots_block *s=ctx;
    if (!slots_valid(s)) return -SE_INVAL;
    return block_flush(s->slot[0],BLOCK_PRIO_FOREGROUND);
}
