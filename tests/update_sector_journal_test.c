#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <zeroos/desktop/update_journal_store.h>

struct disk {
    uint8_t bytes[2][ZD_JOURNAL_SECTOR_SIZE];
    int read_error,write_error,flush_error,tear,corrupt_readback;
    unsigned reads,writes,flushes;
};
static int rd(void *ctx,unsigned slot,uint8_t *out) {
    struct disk *d=ctx;
    ++d->reads;
    if (d->read_error) return d->read_error;
    assert(slot<2);
    memcpy(out,d->bytes[slot],ZD_JOURNAL_SECTOR_SIZE);
    if (d->corrupt_readback && d->reads>=3) out[20]^=1;
    return 0;
}
static int wr(void *ctx,unsigned slot,const uint8_t *in) {
    struct disk *d=ctx;
    ++d->writes;
    if (d->write_error) return -5;
    assert(slot<2);
    if (d->tear) {
        memcpy(d->bytes[slot],in,40);
        return -5;
    }
    memcpy(d->bytes[slot],in,ZD_JOURNAL_SECTOR_SIZE);
    return 0;
}
static int flush(void *ctx) {
    struct disk *d=ctx;
    ++d->flushes;
    return d->flush_error ? -5 : 0;
}
int main(void) {
    struct disk d={0}, saved;
    struct zd_journal_sector_ops ops={rd,wr,flush,&d};
    uint8_t a[ZD_UPDATE_JOURNAL_SIZE],b[ZD_UPDATE_JOURNAL_SIZE],out[ZD_UPDATE_JOURNAL_SIZE];
    memset(a,0x31,sizeof(a)); memset(b,0x42,sizeof(b));
    assert(zd_journal_sector_load(&ops,out)==-2);
    assert(zd_journal_sector_store(&ops,a,sizeof(a)-1)==-22);
    assert(zd_journal_sector_store(&ops,a,sizeof(a))==0);
    assert(zd_journal_sector_load(&ops,out)==0 && !memcmp(out,a,sizeof(a)));
    saved=d;
    assert(zd_journal_sector_store(&ops,b,sizeof(b))==0);
    assert(zd_journal_sector_load(&ops,out)==0 && !memcmp(out,b,sizeof(b)));
    assert(d.flushes==2);
    /* Restoring a valid but stale sector must not be silently accepted.
     * This detects an inconsistent pair, not coordinated replay of both. */
    assert(zd_journal_sector_store(&ops,a,sizeof(a))==0);
    assert(zd_journal_sector_store(&ops,b,sizeof(b))==0);
    memcpy(d.bytes[0],saved.bytes[0],ZD_JOURNAL_SECTOR_SIZE);
    assert(zd_journal_sector_load(&ops,out)==-3);
    assert(zd_journal_sector_load_redundant(&ops,out)==-3);
    assert(zd_journal_sector_store(&ops,a,sizeof(a))==-3);
    assert(zd_journal_sector_store_redundant(&ops,a,sizeof(a))==-3);
    /* A torn write fails closed instead of incorrectly trusting the older
     * record, since the damaged copy might have been acknowledged earlier. */
    d=saved; d.tear=1;
    assert(zd_journal_sector_store(&ops,b,sizeof(b))==-5);
    d.tear=0;
    assert(zd_journal_sector_load(&ops,out)==-3);
    assert(zd_journal_sector_store(&ops,b,sizeof(b))==-3);
    /* Both read failures and failed writes must propagate. */
    d=saved; d.read_error=-5;
    assert(zd_journal_sector_load(&ops,out)==-5);
    assert(zd_journal_sector_store(&ops,b,sizeof(b))==-5);
    /* ENOENT from a read is an I/O failure, never permission to initialize. */
    d=saved; d.read_error=-2;
    {
        unsigned before=d.writes;
        assert(zd_journal_sector_load(&ops,out)==-5);
        assert(zd_journal_sector_store(&ops,b,sizeof(b))==-5);
        assert(d.writes==before);
    }
    d=saved; d.write_error=1;
    assert(zd_journal_sector_store(&ops,b,sizeof(b))==-5);
    d.write_error=0;
    assert(zd_journal_sector_load(&ops,out)==0 && !memcmp(out,a,sizeof(a)));
    /* A flush failure is indeterminate: caller has to reload. */
    d=saved; d.flush_error=1;
    assert(zd_journal_sector_store(&ops,b,sizeof(b))==-5);
    d.flush_error=0;
    assert(zd_journal_sector_load(&ops,out)==0 && !memcmp(out,b,sizeof(b)));
    d=saved; d.reads=0; d.corrupt_readback=1;
    assert(zd_journal_sector_store(&ops,b,sizeof(b))==-5);
    /* Every bit corruption in an otherwise valid sector is rejected. */
    for (unsigned i=0;i<ZD_JOURNAL_SECTOR_SIZE;++i) {
        d=saved; d.bytes[0][i]^=1;
        assert(zd_journal_sector_load(&ops,out)==-3);
    }
    /* Exercise the real update checkpoint encoder and reboot recovery using
     * the sector adapter, not only opaque test records. */
    {
        struct zd_update before,after;
        struct zd_update_ops update_ops={0};
        memset(&d,0,sizeof(d));
        update_ops.ctx=&ops;
        update_ops.journal_store=zd_journal_sector_update_store;
        zd_update_init(&before,&update_ops);
        assert(zd_update_begin(&before,"test-version")==0);
        assert(zd_update_event(&before,ZD_UPD_EV_DOWNLOAD_OK)==0);
        assert(zd_journal_sector_load(&ops,out)==0);
        zd_update_init(&after,&update_ops);
        assert(zd_update_journal_recover(&after,out,sizeof(out))==0);
        assert(after.state==ZD_UPD_FAILED);
        assert(!strcmp(after.version,"test-version"));
        assert(zd_journal_sector_load(&ops,out)==0);
        zd_update_init(&after,&update_ops);
        assert(zd_update_journal_recover(&after,out,sizeof(out))==0);
        assert(after.state==ZD_UPD_FAILED);
    }
    puts("update sector journal tests: PASS");
    return 0;
}
