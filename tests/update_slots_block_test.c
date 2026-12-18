#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "storage/block.h"
#include "storage/update_slots_block.h"

static uint8_t media[2][8][512];
static struct block_device *devices[2];
static int fail_io,fail_flush;
static unsigned writes,flushes;
int block_rw(struct block_device *d,uint32_t op,uint64_t sector,void *buffer,
             uint64_t len,uint8_t priority) {
    unsigned slot=d==devices[0] ? 0u : 1u;
    assert(d==devices[slot] && sector<8 && len==512);
    assert(priority==BLOCK_PRIO_FOREGROUND && ((uintptr_t)buffer&3u)==0);
    if (fail_io) return -SE_IO;
    if (op==BLOCK_OP_READ) memcpy(buffer,media[slot][sector],512);
    else { assert(op==BLOCK_OP_WRITE); memcpy(media[slot][sector],buffer,512); ++writes; }
    return 0;
}
int block_flush(struct block_device *d,uint8_t priority) {
    assert(d==devices[0] && priority==BLOCK_PRIO_FOREGROUND);
    ++flushes; return fail_flush ? -SE_IO : 0;
}
int main(void) {
    struct block_device root={0},other={0},a={0},b={0};
    struct update_slots_block slots={0};
    uint32_t in_words[129]={0},out_words[129]={0};
    uint8_t *in=(uint8_t *)in_words+1,*out=(uint8_t *)out_words+1;
    root.in_use=1; root.sector_size=512; root.sectors=128;
    other=root;
    a.in_use=b.in_use=1; a.parent=b.parent=&root; a.sector_size=b.sector_size=512;
    a.start_lba=10; b.start_lba=20; a.sectors=b.sectors=8;
    devices[0]=&a; devices[1]=&b;
    assert(update_slots_block_init(&slots,&a,&b,8)==0);
    assert(update_slots_block_init(&slots,&a,&a,8)==-SE_INVAL);
    assert(update_slots_block_init(&slots,&a,&b,9)==-SE_INVAL);
    b.start_lba=17; assert(update_slots_block_init(&slots,&a,&b,8)==-SE_INVAL);
    b.start_lba=20; b.parent=&other;
    assert(update_slots_block_init(&slots,&a,&b,8)==-SE_INVAL);
    b.parent=&root; b.start_lba=125;
    assert(update_slots_block_init(&slots,&a,&b,8)==-SE_INVAL);
    b.start_lba=20;
    memset(in,0xa7,512);
    assert(update_slots_block_write(&slots,1,7,in)==0);
    assert(update_slots_block_read(&slots,1,7,out)==0 && !memcmp(in,out,512));
    assert(writes==1);
    assert(update_slots_block_write(&slots,2,0,in)==-SE_INVAL);
    assert(update_slots_block_write(&slots,1,8,in)==-SE_INVAL);
    assert(update_slots_block_read(&slots,1,0,0)==-SE_INVAL);
    assert(update_slots_block_flush(&slots)==0 && flushes==1);
    fail_flush=1; assert(update_slots_block_flush(&slots)==-SE_IO); fail_flush=0;
    fail_io=1; memset(out,0x31,512);
    assert(update_slots_block_read(&slots,1,7,out)==-SE_IO && out[0]==0x31);
    assert(update_slots_block_write(&slots,1,0,in)==-SE_IO); fail_io=0;
    root.flags=BLOCK_DEV_READ_ONLY;
    assert(update_slots_block_write(&slots,1,0,in)==-SE_INVAL);
    puts("A/B slot block adapter tests: PASS");
    return 0;
}
