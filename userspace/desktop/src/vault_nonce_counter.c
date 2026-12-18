#include <zeroos/desktop/vault_nonce_counter.h>
static const uint8_t nonce_magic[8]={'Z','V','N','O','N','C','E','1'};
#define NONCE_ID_OFF 8u
#define NONCE_COUNT_OFF 12u
static int ops_valid(const struct zd_nonce_counter_ops *ops) {
    return ops && ops->lock && ops->unlock && ops->sectors.read &&
           ops->sectors.write && ops->sectors.flush;
}
static void clear_bytes(void *p,uint32_t size) {
    volatile uint8_t *bytes=(volatile uint8_t *)p;
    while (size--) *bytes++=0;
}
static void put64(uint8_t *p,uint64_t value) {
    for (unsigned i=0;i<8;++i) p[i]=(uint8_t)(value>>(8u*i));
}
static uint64_t get64(const uint8_t *p) {
    uint64_t value=0;
    for (unsigned i=0;i<8;++i) value|=(uint64_t)p[i]<<(8u*i);
    return value;
}
static void make_record(uint8_t *r,const uint8_t *id,uint64_t count) {
    clear_bytes(r,ZD_UPDATE_JOURNAL_SIZE);
    for (unsigned i=0;i<sizeof(nonce_magic);++i) r[i]=nonce_magic[i];
    for (unsigned i=0;i<4;++i) r[NONCE_ID_OFF+i]=id[i];
    put64(r+NONCE_COUNT_OFF,count);
}
static int valid_record(const uint8_t *r,const uint8_t *id) {
    for (unsigned i=0;i<sizeof(nonce_magic);++i)
        if (r[i]!=nonce_magic[i]) return 0;
    for (unsigned i=0;i<4;++i)
        if (r[NONCE_ID_OFF+i]!=id[i]) return 0;
    for (unsigned i=NONCE_COUNT_OFF+8;i<ZD_UPDATE_JOURNAL_SIZE;++i)
        if (r[i]) return 0;
    return 1;
}
static int acquire(const struct zd_nonce_counter_ops *ops) {
    int rc=ops->lock(ops->lock_ctx);
    return rc>0 ? -5 : rc;
}
int zd_nonce_counter_provision(const struct zd_nonce_counter_ops *ops,
                               const uint8_t id[4]) {
    uint8_t record[ZD_UPDATE_JOURNAL_SIZE];
    int rc;
    if (!ops_valid(ops) || !id) return -22;
    rc=acquire(ops); if (rc) return rc;
    rc=zd_journal_sector_load(&ops->sectors,record);
    if (rc==0) rc=-16;
    else if (rc==-2) {
        make_record(record,id,0);
        rc=zd_journal_sector_store(&ops->sectors,record,sizeof(record));
        if (!rc) rc=zd_journal_sector_store(&ops->sectors,record,sizeof(record));
    }
    clear_bytes(record,sizeof(record));
    ops->unlock(ops->lock_ctx);
    return rc;
}
int zd_nonce_counter_open(struct zd_nonce_counter *counter,
                          const struct zd_nonce_counter_ops *ops,
                          const uint8_t id[4]) {
    uint8_t record[ZD_UPDATE_JOURNAL_SIZE];
    int rc;
    if (!counter) return -22;
    /* A failed reconfiguration must not leave an earlier provider usable. */
    counter->ready=0;
    if (!ops_valid(ops) || !id) return -22;
    rc=acquire(ops); if (rc) return rc;
    rc=zd_journal_sector_load_redundant(&ops->sectors,record);
    if (!rc && !valid_record(record,id)) rc=-3;
    if (!rc) {
        counter->ops=*ops;
        for (unsigned i=0;i<4;++i) counter->namespace_id[i]=id[i];
        counter->ready=1;
    }
    clear_bytes(record,sizeof(record));
    ops->unlock(ops->lock_ctx);
    return rc;
}
int zd_nonce_counter_next(void *context,uint8_t nonce[ZD_VAULT_NONCE_LEN]) {
    struct zd_nonce_counter *counter=context;
    uint8_t record[ZD_UPDATE_JOURNAL_SIZE];
    uint64_t count;
    int rc;
    if (!nonce) return -22;
    clear_bytes(nonce,ZD_VAULT_NONCE_LEN);
    if (!counter || !counter->ready || !ops_valid(&counter->ops))
        return -22;
    rc=acquire(&counter->ops); if (rc) return rc;
    rc=zd_journal_sector_load_redundant(&counter->ops.sectors,record);
    if (!rc && !valid_record(record,counter->namespace_id)) rc=-3;
    if (!rc) {
        count=get64(record+NONCE_COUNT_OFF);
        if (count==~(uint64_t)0) rc=-75;
        else {
            put64(record+NONCE_COUNT_OFF,count+1u);
            rc=zd_journal_sector_store_redundant(&counter->ops.sectors,
                                                   record,sizeof(record));
            if (!rc) {
                for (unsigned i=0;i<4;++i) nonce[i]=counter->namespace_id[i];
                put64(nonce+4,count);
            }
        }
    }
    clear_bytes(record,sizeof(record));
    counter->ops.unlock(counter->ops.lock_ctx);
    return rc;
}
