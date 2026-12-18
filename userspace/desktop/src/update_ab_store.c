#include <zeroos/desktop/update_ab_store.h>

#define AB_NONE 0u
#define AB_WRITING 1u
#define AB_READY 2u
#define AB_COMMITTED 3u
static const uint8_t magic[8]={'Z','A','B','T','X','N','0','1'};
struct transaction { uint8_t state,previous,candidate; };
static int ab_result(int rc) { return rc>0 ? -5 : rc; }
static int slot_id(const char *name) {
    const char *a="slot-a", *b="slot-b";
    unsigned i=0;
    if (!name) return -1;
    while (i<7 && name[i] && name[i]==a[i]) ++i;
    if (i==6 && name[i]==0) return 0;
    i=0; while (i<7 && name[i] && name[i]==b[i]) ++i;
    return i==6 && name[i]==0 ? 1 : -1;
}
static int write_name(char *out,uint32_t cap,unsigned slot) {
    const char *name=slot ? "slot-b" : "slot-a";
    if (!out || cap<7 || slot>1) return -22;
    for (unsigned i=0;i<7;++i) out[i]=name[i];
    return 0;
}
static int ab_load(struct zd_ab_storage *b,struct transaction *t) {
    uint8_t record[ZD_UPDATE_JOURNAL_SIZE];
    int rc=zd_journal_sector_load(&b->io.metadata,record);
    if (rc==-2) { t->state=AB_NONE; t->previous=0; t->candidate=0; return 0; }
    if (rc) return rc;
    for (unsigned i=0;i<sizeof(magic);++i) if (record[i]!=magic[i]) return -3;
    if (record[8]>AB_COMMITTED || record[9]>1 || record[10]>1) return -3;
    for (unsigned i=11;i<sizeof(record);++i) if (record[i]) return -3;
    if (record[8]==AB_NONE) {
        if (record[9] || record[10]) return -3;
    } else if (record[9]==record[10]) return -3;
    t->state=record[8]; t->previous=record[9]; t->candidate=record[10];
    return 0;
}
static int ab_save(struct zd_ab_storage *b,uint8_t state,uint8_t prev,uint8_t candidate) {
    uint8_t record[ZD_UPDATE_JOURNAL_SIZE]={0};
    for (unsigned i=0;i<sizeof(magic);++i) record[i]=magic[i];
    record[8]=state; record[9]=prev; record[10]=candidate;
    return zd_journal_sector_store(&b->io.metadata,record,sizeof(record));
}
static int ab_boot(struct zd_ab_storage *b,unsigned *slot) {
    int rc=ab_result(b->io.get_boot(b->io.ctx,slot));
    return rc ? rc : (*slot>1 ? -3 : 0);
}
static int ab_select(struct zd_ab_storage *b,unsigned slot) {
    unsigned observed;
    int rc=ab_result(b->io.select_boot(b->io.ctx,slot));
    if (rc) return rc;
    rc=ab_boot(b,&observed);
    if (rc) return rc;
    return observed==slot ? 0 : -5;
}
static int ab_resolve(void *ctx,char *active,uint32_t acap,char *inactive,uint32_t icap) {
    struct zd_ab_storage *b=ctx; struct transaction t; unsigned slot; int rc;
    if (!b) return -22;
    rc=ab_load(b,&t); if (rc) return rc;
    if (t.state!=AB_NONE) return -16;
    rc=ab_boot(b,&slot); if (rc) return rc;
    rc=write_name(active,acap,slot); if (rc) return rc;
    return write_name(inactive,icap,1u-slot);
}
static int ab_stage(void *ctx,const char *previous,const char *candidate,
                    const uint8_t *payload,uint32_t length) {
    struct zd_ab_storage *b=ctx; struct transaction t;
    uint8_t sector[ZD_JOURNAL_SECTOR_SIZE],verify[ZD_JOURNAL_SECTOR_SIZE];
    unsigned boot; int p=slot_id(previous),c=slot_id(candidate),rc;
    uint32_t count;
    if (!b || !payload || !length || length>ZD_UPDATE_VERIFY_MAX ||
        p<0 || c<0 || p==c) return -22;
    count=(length+ZD_JOURNAL_SECTOR_SIZE-1u)/ZD_JOURNAL_SECTOR_SIZE;
    if (count>b->sectors_per_slot) return -28;
    rc=ab_load(b,&t); if (rc) return rc;
    if (t.state!=AB_NONE) return -16;
    rc=ab_boot(b,&boot); if (rc) return rc;
    if (boot!=(unsigned)p) return -16;
    /* Persist intent before touching inactive bytes, so a reset can clean up. */
    rc=ab_save(b,AB_WRITING,(uint8_t)p,(uint8_t)c); if (rc) return rc;
    for (uint32_t s=0;s<count;++s) {
        for (unsigned i=0;i<ZD_JOURNAL_SECTOR_SIZE;++i) {
            uint32_t pos=s*ZD_JOURNAL_SECTOR_SIZE+i;
            sector[i]=pos<length ? payload[pos] : 0;
        }
        rc=ab_result(b->io.write_slot(b->io.ctx,(unsigned)c,s,sector));
        if (rc) return rc;
    }
    rc=ab_result(b->io.flush_slots(b->io.ctx)); if (rc) return rc;
    for (uint32_t s=0;s<count;++s) {
        rc=ab_result(b->io.read_slot(b->io.ctx,(unsigned)c,s,verify));
        if (rc) return rc;
        for (unsigned i=0;i<ZD_JOURNAL_SECTOR_SIZE;++i) {
            uint32_t pos=s*ZD_JOURNAL_SECTOR_SIZE+i;
            uint8_t expected=pos<length ? payload[pos] : 0;
            if (verify[i]!=expected) return -5;
        }
    }
    return ab_save(b,AB_READY,(uint8_t)p,(uint8_t)c);
}
static int ab_activate(void *ctx,const char *candidate) {
    struct zd_ab_storage *b=ctx; struct transaction t; unsigned boot;
    int c=slot_id(candidate),rc;
    if (!b || c<0) return -22;
    rc=ab_load(b,&t); if (rc) return rc;
    if (t.state!=AB_READY || t.candidate!=(unsigned)c) return -16;
    rc=ab_boot(b,&boot); if (rc) return rc;
    if (boot==t.candidate) return 0;
    if (boot!=t.previous) return -3;
    return ab_select(b,t.candidate);
}
static int ab_rollback(void *ctx) {
    struct zd_ab_storage *b=ctx; struct transaction t; unsigned boot; int rc;
    if (!b) return -22;
    rc=ab_load(b,&t); if (rc || t.state==AB_NONE) return rc;
    rc=ab_boot(b,&boot); if (rc) return rc;
    if (boot==t.candidate) {
        rc=ab_select(b,t.previous); if (rc) return rc;
    } else if (boot!=t.previous) return -3;
    return ab_save(b,AB_NONE,0,0);
}
static int ab_abort(void *ctx) {
    struct zd_ab_storage *b=ctx; struct transaction t; unsigned boot; int rc;
    if (!b) return -22;
    rc=ab_load(b,&t); if (rc || t.state==AB_NONE) return rc;
    rc=ab_boot(b,&boot); if (rc) return rc;
    if (boot!=t.previous) return -16;
    return ab_save(b,AB_NONE,0,0);
}
static int ab_commit(void *ctx,const char *candidate) {
    struct zd_ab_storage *b=ctx; struct transaction t; unsigned boot;
    int c=slot_id(candidate),rc;
    if (!b || c<0) return -22;
    rc=ab_load(b,&t); if (rc) return rc;
    if ((t.state!=AB_READY && t.state!=AB_COMMITTED) || t.candidate!=(unsigned)c) return -16;
    rc=ab_boot(b,&boot); if (rc) return rc;
    if (boot!=t.candidate) return -16;
    if (t.state==AB_COMMITTED) return 0;
    return ab_save(b,AB_COMMITTED,t.previous,t.candidate);
}
static int ab_finalize(void *ctx) {
    struct zd_ab_storage *b=ctx; struct transaction t; unsigned boot; int rc;
    if (!b) return -22;
    rc=ab_load(b,&t); if (rc || t.state==AB_NONE) return rc;
    if (t.state!=AB_COMMITTED) return -16;
    rc=ab_boot(b,&boot); if (rc) return rc;
    if (boot!=t.candidate) return -16;
    return ab_save(b,AB_NONE,0,0);
}
static int ab_checkpoint(void *ctx,const uint8_t *record,uint32_t length) {
    struct zd_ab_storage *b=ctx;
    return b ? zd_journal_sector_store(&b->io.checkpoint,record,length) : -22;
}
int zd_ab_storage_bind(struct zd_ab_storage *b,const struct zd_ab_storage_ops *io,
                       uint32_t sectors,struct zd_update_slot_ops *out) {
    if (!b || !io || !out || !sectors || !io->read_slot || !io->write_slot ||
        !io->flush_slots || !io->get_boot || !io->select_boot ||
        !io->metadata.read || !io->metadata.write || !io->metadata.flush ||
        !io->checkpoint.read || !io->checkpoint.write || !io->checkpoint.flush ||
        (io->metadata.ctx==io->checkpoint.ctx &&
         io->metadata.read==io->checkpoint.read &&
         io->metadata.write==io->checkpoint.write &&
         io->metadata.flush==io->checkpoint.flush))
        return -22;
    b->io=*io; b->sectors_per_slot=sectors;
    *out=(struct zd_update_slot_ops){0};
    out->resolve_slots=ab_resolve; out->stage=ab_stage; out->activate=ab_activate;
    out->rollback=ab_rollback; out->abort_staged=ab_abort; out->commit=ab_commit;
    out->finalize=ab_finalize; out->journal_store=ab_checkpoint; out->ctx=b;
    return 0;
}
