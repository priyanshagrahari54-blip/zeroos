/* Host fault-injection for the real A/B backend with simulated sector media
 * and selector. This does not test a firmware/GRUB selector or physical disk. */
#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <zeroos/desktop/update_ab_store.h>
#include <zeroos/desktop/update_ab_service.h>
#include "storage/block.h"
#include "storage/update_slots_block.h"
#include "test_harness.h"
#include "update_test_crypto.h"
int zd_test_failures,zd_test_checks;
const char *zd_test_current;
struct pair { uint8_t data[2][512]; };
struct disk {
    struct pair meta,checkpoint;
    struct block_device root,a,b;
    struct update_slots_block block;
    uint8_t slots[2][8][512];
    unsigned boot,writes,flushes;
    int fail_write,fail_flush,fail_read,fail_selector,corrupt_read,selector_lies;
};
static int pread_cb(void *ctx,unsigned slot,uint8_t *out) {
    struct pair *p=ctx; assert(slot<2); memcpy(out,p->data[slot],512); return 0;
}
static int pwrite_cb(void *ctx,unsigned slot,const uint8_t *in) {
    struct pair *p=ctx; assert(slot<2); memcpy(p->data[slot],in,512); return 0;
}
static int pflush(void *ctx) { (void)ctx; return 0; }
/* The real kernel adapter runs against a mocked block device. */
int block_rw(struct block_device *dev,uint32_t op,uint64_t sector,void *buffer,
             uint64_t bytes,uint8_t priority) {
    struct disk *d=(struct disk *)dev->parent->driver_data;
    unsigned slot=dev==&d->a ? 0u : 1u;
    assert(dev==(slot ? &d->b : &d->a) && sector<8 && bytes==512);
    assert(priority==BLOCK_PRIO_FOREGROUND && ((uintptr_t)buffer&3u)==0);
    if (op==BLOCK_OP_READ) {
        if (d->fail_read) return -5;
        memcpy(buffer,d->slots[slot][sector],512);
        if (d->corrupt_read) ((uint8_t *)buffer)[0]^=1;
    } else {
        assert(op==BLOCK_OP_WRITE);
        if (d->fail_write) return -5;
        memcpy(d->slots[slot][sector],buffer,512); ++d->writes;
    }
    return 0;
}
int block_flush(struct block_device *dev,uint8_t priority) {
    struct disk *d=(struct disk *)dev->parent->driver_data;
    assert(dev==&d->a && priority==BLOCK_PRIO_FOREGROUND);
    ++d->flushes; return d->fail_flush ? -5 : 0;
}
static int read_slot(void *ctx,unsigned slot,uint32_t sector,uint8_t *out) {
    struct disk *d=ctx; return update_slots_block_read(&d->block,slot,sector,out);
}
static int write_slot(void *ctx,unsigned slot,uint32_t sector,const uint8_t *in) {
    struct disk *d=ctx; return update_slots_block_write(&d->block,slot,sector,in);
}
static int flush_slots(void *ctx) {
    struct disk *d=ctx; return update_slots_block_flush(&d->block);
}
static int get_boot(void *ctx,unsigned *out) { *out=((struct disk *)ctx)->boot; return 0; }
static int select_boot(void *ctx,unsigned slot) {
    struct disk *d=ctx; if (d->fail_selector) return -5;
    assert(slot<2); if (!d->selector_lies) d->boot=slot; return 0;
}
static struct zd_ab_storage_ops io_for(struct disk *d) {
    struct zd_ab_storage_ops io={0};
    io.read_slot=read_slot; io.write_slot=write_slot; io.flush_slots=flush_slots;
    io.get_boot=get_boot; io.select_boot=select_boot; io.ctx=d;
    io.metadata=(struct zd_journal_sector_ops){pread_cb,pwrite_cb,pflush,&d->meta};
    io.checkpoint=(struct zd_journal_sector_ops){pread_cb,pwrite_cb,pflush,&d->checkpoint};
    return io;
}
static void bind(struct disk *d,struct zd_ab_storage *ab,
                 struct zd_snapshots *sn,struct zd_update *u,
                 struct zd_update_slot_ops *slots) {
    struct zd_ab_storage_ops io=io_for(d);
    struct zd_snapshot_ops snap={0};
    struct zd_update_ops update;
    d->root.in_use=1; d->root.sector_size=512; d->root.sectors=32;
    d->root.driver_data=d;
    d->a.in_use=d->b.in_use=1; d->a.parent=d->b.parent=&d->root;
    d->a.sector_size=d->b.sector_size=512;
    d->a.sectors=d->b.sectors=8; d->a.start_lba=1; d->b.start_lba=9;
    assert(update_slots_block_init(&d->block,&d->a,&d->b,8)==0);
    assert(zd_ab_storage_bind(ab,&io,8,slots)==0);
    snap.update=*slots;
    zd_snapshots_init(sn,&snap);
    assert(zd_snapshots_bind_update(sn,&update)==0);
    zd_update_init(u,&update);
}
static void verify(struct zd_update *u) {
    uint8_t signature[64];
    assert(zd_update_set_trust_key(u,(uint8_t[32]){0})<0);
    assert(zd_test_update_set_key(u)==0);
    assert(zd_update_begin(u,"7.7.7")==0);
    assert(zd_update_event(u,ZD_UPD_EV_DOWNLOAD_OK)==0);
    assert(zd_test_update_sign("7.7.7",zd_test_update_payload,
           sizeof(zd_test_update_payload),signature)==0);
    assert(zd_update_verify_signed_payload(u,"7.7.7",zd_test_update_payload,
           sizeof(zd_test_update_payload),signature)==0);
    assert(zd_update_event(u,ZD_UPD_EV_VERIFY_OK)==0);
}
static void recover(struct disk *d,struct zd_ab_storage *ab,
                    struct zd_snapshots *sn,struct zd_update *u,
                    struct zd_update_slot_ops *ops) {
    uint8_t record[ZD_UPDATE_JOURNAL_SIZE];
    bind(d,ab,sn,u,ops);
    assert(zd_journal_sector_load(&ab->io.checkpoint,record)==0);
    assert(zd_update_journal_recover(u,record,sizeof(record))==0);
}
int main(void) {
    (void)zd_test_update_verify_ok;
    struct disk d={0}; struct zd_ab_storage ab; struct zd_snapshots sn;
    struct zd_update u; struct zd_update_slot_ops ops;
    char active[32],inactive[32];
    {
        struct zd_ab_storage_ops invalid=io_for(&d);
        invalid.checkpoint=invalid.metadata;
        assert(zd_ab_storage_bind(&ab,&invalid,8,&ops)==-22);
    }
    bind(&d,&ab,&sn,&u,&ops);
    assert(ops.resolve_slots(ops.ctx,active,sizeof(active),inactive,sizeof(inactive))==0);
    assert(!strcmp(active,"slot-a") && !strcmp(inactive,"slot-b"));
    verify(&u);
    assert(zd_update_event(&u,ZD_UPD_EV_STAGE_OK)==0);
    assert(d.boot==0 && d.writes==1 && d.flushes==1);
    assert(!memcmp(d.slots[1][0],zd_test_update_payload,sizeof(zd_test_update_payload)));
    for (unsigned i=sizeof(zd_test_update_payload);i<512;++i) assert(d.slots[1][0][i]==0);
    assert(zd_update_event(&u,ZD_UPD_EV_PREFLIGHT_OK)==0);
    assert(zd_update_event(&u,ZD_UPD_EV_ACTIVATE_OK)==0 && d.boot==1);
    assert(zd_update_event(&u,ZD_UPD_EV_HEALTH_OK)==0);
    assert(zd_update_event(&u,ZD_UPD_EV_COMMIT_OK)==0 && d.boot==1);
    assert(ops.resolve_slots(ops.ctx,active,sizeof(active),inactive,sizeof(inactive))==0);
    assert(!strcmp(active,"slot-b") && !strcmp(inactive,"slot-a"));

    /* Reset after selector change but before the HEALTH checkpoint: recover
     * from durable ACTIVATING using only new volatile manager objects. */
    memset(&d,0,sizeof(d)); bind(&d,&ab,&sn,&u,&ops); verify(&u);
    assert(zd_update_event(&u,ZD_UPD_EV_STAGE_OK)==0);
    assert(zd_update_event(&u,ZD_UPD_EV_PREFLIGHT_OK)==0);
    assert(ops.activate(ops.ctx,"slot-b")==0 && d.boot==1);
    recover(&d,&ab,&sn,&u,&ops);
    assert(u.state==ZD_UPD_FAILED && d.boot==0);
    assert(ops.resolve_slots(ops.ctx,active,sizeof(active),inactive,sizeof(inactive))==0);

    /* A stage write failure leaves durable WRITING intent; fresh recovery
     * aborts it while keeping the original boot selection. */
    memset(&d,0,sizeof(d)); bind(&d,&ab,&sn,&u,&ops); verify(&u);
    d.fail_write=1;
    assert(ops.stage(ops.ctx,"slot-a","slot-b",zd_test_update_payload,
                     sizeof(zd_test_update_payload))==-5);
    d.fail_write=0;
    recover(&d,&ab,&sn,&u,&ops);
    assert(u.state==ZD_UPD_FAILED && d.boot==0);
    assert(ops.resolve_slots(ops.ctx,active,sizeof(active),inactive,sizeof(inactive))==0);

    /* Flush and readback errors must also preserve recovery intent. */
    for (unsigned fault=0;fault<2;++fault) {
        memset(&d,0,sizeof(d)); bind(&d,&ab,&sn,&u,&ops); verify(&u);
        if (fault==0) d.fail_flush=1; else d.fail_read=1;
        assert(ops.stage(ops.ctx,"slot-a","slot-b",zd_test_update_payload,
                         sizeof(zd_test_update_payload))==-5);
        d.fail_flush=d.fail_read=0;
        recover(&d,&ab,&sn,&u,&ops);
        assert(u.state==ZD_UPD_FAILED && d.boot==0);
    }

    /* A corrupted readback cannot reach READY or change the boot selector. */
    memset(&d,0,sizeof(d)); bind(&d,&ab,&sn,&u,&ops); verify(&u);
    d.corrupt_read=1;
    assert(ops.stage(ops.ctx,"slot-a","slot-b",zd_test_update_payload,
                     sizeof(zd_test_update_payload))==-5);
    assert(d.boot==0);
    d.corrupt_read=0;
    recover(&d,&ab,&sn,&u,&ops);
    assert(u.state==ZD_UPD_FAILED && d.boot==0);

    /* A callback which reports success without changing selection is detected. */
    memset(&d,0,sizeof(d)); bind(&d,&ab,&sn,&u,&ops); verify(&u);
    assert(zd_update_event(&u,ZD_UPD_EV_STAGE_OK)==0);
    assert(zd_update_event(&u,ZD_UPD_EV_PREFLIGHT_OK)==0);
    d.selector_lies=1;
    assert(ops.activate(ops.ctx,"slot-b")==-5 && d.boot==0);
    d.selector_lies=0;
    recover(&d,&ab,&sn,&u,&ops);
    assert(u.state==ZD_UPD_FAILED && d.boot==0);

    /* A failed selector cannot claim rollback success or clear metadata. */
    memset(&d,0,sizeof(d)); bind(&d,&ab,&sn,&u,&ops); verify(&u);
    assert(zd_update_event(&u,ZD_UPD_EV_STAGE_OK)==0);
    assert(zd_update_event(&u,ZD_UPD_EV_PREFLIGHT_OK)==0);
    assert(ops.activate(ops.ctx,"slot-b")==0 && d.boot==1);
    d.fail_selector=1;
    assert(ops.rollback(ops.ctx)==-5 && d.boot==1);
    d.fail_selector=0;
    recover(&d,&ab,&sn,&u,&ops);
    assert(u.state==ZD_UPD_FAILED && d.boot==0);
    /* Startup gate refuses missing/corrupt journals unless blank media was
     * explicitly provisioned, and performs recovery before exposing work. */
    {
        struct zd_ab_service service={0},reboot={0};
        struct zd_ab_storage_ops io;
        uint8_t pub[32],priv[64],sig[64];
        memset(&d,0,sizeof(d));
        bind(&d,&ab,&sn,&u,&ops); /* prepares the mock kernel block views */
        io=io_for(&d);
        ed25519_create_keypair(pub,priv,zd_test_update_seed);
        assert(zd_ab_service_open(&service,&io,8,pub,0)==-2);
        assert(zd_ab_service_begin(&service,"new")==-16);
        assert(zd_ab_service_open(&service,&io,8,pub,1)==0);
        assert(zd_ab_service_begin(&service,"7.7.7")==0);
        assert(zd_ab_service_event(&service,ZD_UPD_EV_DOWNLOAD_OK)==0);
        assert(zd_test_update_sign("7.7.7",zd_test_update_payload,
               sizeof(zd_test_update_payload),sig)==0);
        assert(zd_ab_service_verify(&service,"7.7.7",zd_test_update_payload,
               sizeof(zd_test_update_payload),sig)==0);
        assert(zd_ab_service_event(&service,ZD_UPD_EV_VERIFY_OK)==0);
        assert(zd_ab_service_event(&service,ZD_UPD_EV_STAGE_OK)==0);
        assert(zd_ab_service_event(&service,ZD_UPD_EV_PREFLIGHT_OK)==0);
        /* Simulate selector flip immediately before checkpointing HEALTH. */
        assert(ops.activate(ops.ctx,"slot-b")==0 && d.boot==1);
        d.fail_selector=1;
        assert(zd_ab_service_open(&reboot,&io,8,pub,0)==-5);
        assert(zd_ab_service_begin(&reboot,"must-not-start")==-16);
        d.fail_selector=0;
        assert(zd_ab_service_open(&reboot,&io,8,pub,0)==0);
        assert(zd_ab_service_state(&reboot)==ZD_UPD_FAILED && d.boot==0);
        assert(zd_ab_service_begin(&reboot,"next")==0);
        assert(zd_ab_service_open(&reboot,0,8,pub,0)==-22);
        assert(zd_ab_service_event(&reboot,ZD_UPD_EV_DOWNLOAD_OK)==-16);
        /* A damaged checkpoint cannot be mistaken for a clean install. */
        d.checkpoint.data[0][20]^=1;
        assert(zd_ab_service_open(&service,&io,8,pub,1)==-3);
        assert(zd_ab_service_begin(&service,"blocked")==-16);
    }
    puts("A/B storage integration and fault tests: PASS");
    return 0;
}
