#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "storage/block.h"
#include "storage/update_journal_block.h"
#include <zeroos/desktop/update_journal_store.h>

static uint8_t disk[8][512];
static int io_error, flush_error;
static unsigned writes, flushes;
int block_rw(struct block_device *dev,uint32_t op,uint64_t lba,
             void *buffer,uint64_t bytes,uint8_t prio) {
    (void)dev; assert(lba<8 && bytes==512 && prio==BLOCK_PRIO_FOREGROUND);
    assert(((uintptr_t)buffer & 3u)==0); /* actual block-layer constraint */
    if (io_error) return -SE_IO;
    if (op==BLOCK_OP_READ) memcpy(buffer,disk[lba],512);
    else { assert(op==BLOCK_OP_WRITE); memcpy(disk[lba],buffer,512); ++writes; }
    return 0;
}
int block_flush(struct block_device *dev,uint8_t prio) {
    (void)dev; assert(prio==BLOCK_PRIO_FOREGROUND); ++flushes;
    return flush_error ? -SE_IO : 0;
}
int main(void) {
    struct block_device root={0},part={0};
    struct update_journal_block block={0};
    struct zd_journal_sector_ops ops={0};
    uint8_t one[ZD_UPDATE_JOURNAL_SIZE],two[ZD_UPDATE_JOURNAL_SIZE],out[ZD_UPDATE_JOURNAL_SIZE];
    root.sector_size=512; root.in_use=1;
    part.parent=&root; part.sector_size=512; part.in_use=1; part.sectors=8;
    assert(update_journal_block_init(&block,&part,2,3)==0);
    assert(update_journal_block_bind(&block,&ops)==0);
    assert(ops.ctx==&block);
    assert(update_journal_block_init(&block,&part,2,2)==-SE_INVAL);
    assert(update_journal_block_init(&block,&part,2,8)==-SE_INVAL);
    assert(update_journal_block_init(&block,&root,2,3)==-SE_INVAL);
    assert(update_journal_block_read(&block,2,out)==-SE_INVAL);
    assert(update_journal_block_write(&block,0,0)==-SE_INVAL);
    {
        uint32_t input_words[129]={0}, output_words[129]={0};
        uint8_t *unaligned_in=(uint8_t *)input_words+1;
        uint8_t *unaligned_out=(uint8_t *)output_words+1;
        memset(unaligned_in,0x5a,512);
        assert(update_journal_block_write(&block,0,unaligned_in)==0);
        assert(update_journal_block_read(&block,0,unaligned_out)==0);
        assert(!memcmp(unaligned_in,unaligned_out,512));
        memset(disk,0,sizeof(disk));
        writes=0;
    }
    memset(one,1,sizeof(one)); memset(two,2,sizeof(two));
    assert(zd_journal_sector_store(&ops,one,sizeof(one))==0);
    assert(zd_journal_sector_store(&ops,two,sizeof(two))==0);
    assert(writes==2 && flushes==2);
    assert(zd_journal_sector_load(&ops,out)==0 && !memcmp(out,two,sizeof(two)));
    io_error=1; assert(zd_journal_sector_load(&ops,out)==-SE_IO); io_error=0;
    flush_error=1; assert(zd_journal_sector_store(&ops,one,sizeof(one))==-SE_IO);
    flush_error=0;
    part.flags=BLOCK_DEV_READ_ONLY;
    assert(update_journal_block_write(&block,0,one)==-SE_INVAL);
    puts("update journal block adapter tests: PASS");
    return 0;
}
