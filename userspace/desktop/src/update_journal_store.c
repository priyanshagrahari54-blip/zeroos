#include <zeroos/desktop/update_journal_store.h>

#define GENERATION_OFF 8u
#define RECORD_OFF 16u
#define CRC_OFF (RECORD_OFF + ZD_UPDATE_JOURNAL_SIZE)
static const uint8_t magic[8]={'Z','J','S','E','C','T','0','1'};

static uint32_t crc32(const uint8_t *p, uint32_t n) {
    uint32_t c=0xffffffffu;
    for (uint32_t i=0;i<n;++i) {
        c^=p[i];
        for (unsigned j=0;j<8;++j)
            c=(c>>1)^(0xedb88320u & (0u-(c&1u)));
    }
    return ~c;
}
static uint64_t get64(const uint8_t *p) {
    uint64_t n=0;
    for (unsigned i=0;i<8;++i) n|=(uint64_t)p[i]<<(8u*i);
    return n;
}
static uint32_t get32(const uint8_t *p) {
    uint32_t n=0;
    for (unsigned i=0;i<4;++i) n|=(uint32_t)p[i]<<(8u*i);
    return n;
}
static void put64(uint8_t *p,uint64_t n) {
    for (unsigned i=0;i<8;++i) p[i]=(uint8_t)(n>>(8u*i));
}
static void put32(uint8_t *p,uint32_t n) {
    for (unsigned i=0;i<4;++i) p[i]=(uint8_t)(n>>(8u*i));
}
static int same(const uint8_t *a,const uint8_t *b,uint32_t n) {
    for (uint32_t i=0;i<n;++i) if (a[i]!=b[i]) return 0;
    return 1;
}
/* 0 blank, 1 valid, -1 invalid */
static int sector_state(const uint8_t *s) {
    uint8_t any=0;
    for (unsigned i=0;i<ZD_JOURNAL_SECTOR_SIZE;++i) any|=s[i];
    if (!any) return 0;
    if (!same(s,magic,sizeof(magic)) || !get64(s+GENERATION_OFF) ||
        get32(s+CRC_OFF)!=crc32(s,CRC_OFF)) return -1;
    for (unsigned i=CRC_OFF+4;i<ZD_JOURNAL_SECTOR_SIZE;++i)
        if (s[i]) return -1;
    return 1;
}
/* Select the latest valid copy. An unreadable sector is always fatal. */
static int select_sector(const struct zd_journal_sector_ops *ops,
                         uint8_t sectors[2][ZD_JOURNAL_SECTOR_SIZE],
                         int *selected,int require_redundancy) {
    int state[2],rc;
    if (!ops || !ops->read || !selected) return -22;
    for (unsigned i=0;i<2;++i) {
        rc=ops->read(ops->ctx,i,sectors[i]);
        /* -2 is reserved by load() for verified blank media. */
        if (rc!=0) return rc<0 && rc!=-2 ? rc : -5;
        state[i]=sector_state(sectors[i]);
    }
    /* A corrupt copy could have been the newest acknowledged checkpoint,
     * not merely an interrupted write. Falling back silently could skip a
     * rollback intent, so require operator/platform recovery instead. */
    if (state[0]<0 || state[1]<0) return -3;
    if (require_redundancy && (state[0]!=1 || state[1]!=1)) return -3;
    if (state[0]!=1 && state[1]!=1) {
        *selected=-1; /* blank is a successful inspection, not an I/O error */
        return 0;
    }
    if (state[0]==1 && state[1]==1) {
        uint64_t a=get64(sectors[0]+GENERATION_OFF);
        uint64_t b=get64(sectors[1]+GENERATION_OFF);
        if (a==b && !same(sectors[0],sectors[1],ZD_JOURNAL_SECTOR_SIZE))
            return -3;
        /* Alternating writes leave adjacent generations. A larger gap means
         * a valid but stale sector was restored or media was substituted;
         * silently accepting it would conceal a loss of journal history. */
        if ((a>b && a-b>1) || (b>a && b-a>1)) return -3;
        *selected=a>=b ? 0 : 1;
    } else *selected=state[0]==1 ? 0 : 1;
    return 0;
}
static int journal_load(const struct zd_journal_sector_ops *ops,
                        uint8_t record[ZD_UPDATE_JOURNAL_SIZE],int strict) {
    uint8_t sectors[2][ZD_JOURNAL_SECTOR_SIZE];
    int selected,rc;
    if (!record) return -22;
    rc=select_sector(ops,sectors,&selected,strict);
    if (rc) return rc;
    if (selected<0) return -2;
    for (unsigned i=0;i<ZD_UPDATE_JOURNAL_SIZE;++i)
        record[i]=sectors[selected][RECORD_OFF+i];
    return 0;
}
int zd_journal_sector_load(const struct zd_journal_sector_ops *ops,
                           uint8_t record[ZD_UPDATE_JOURNAL_SIZE]) {
    return journal_load(ops,record,0);
}
int zd_journal_sector_load_redundant(const struct zd_journal_sector_ops *ops,
                                     uint8_t record[ZD_UPDATE_JOURNAL_SIZE]) {
    return journal_load(ops,record,1);
}
static int journal_store(const struct zd_journal_sector_ops *ops,
                         const uint8_t *record,uint32_t length,int strict) {
    uint8_t sectors[2][ZD_JOURNAL_SECTOR_SIZE], next[ZD_JOURNAL_SECTOR_SIZE];
    uint64_t generation=1;
    int selected,target,rc;
    if (!ops || !ops->write || !ops->flush || !record ||
        length!=ZD_UPDATE_JOURNAL_SIZE) return -22;
    rc=select_sector(ops,sectors,&selected,strict);
    if (rc) return rc;
    if (selected>=0) {
        generation=get64(sectors[selected]+GENERATION_OFF);
        if (generation==~(uint64_t)0) return -75;
        ++generation;
    }
    target=selected<0 ? 0 : 1-selected;
    for (unsigned i=0;i<ZD_JOURNAL_SECTOR_SIZE;++i) next[i]=0;
    for (unsigned i=0;i<sizeof(magic);++i) next[i]=magic[i];
    put64(next+GENERATION_OFF,generation);
    for (unsigned i=0;i<ZD_UPDATE_JOURNAL_SIZE;++i) next[RECORD_OFF+i]=record[i];
    put32(next+CRC_OFF,crc32(next,CRC_OFF));
    rc=ops->write(ops->ctx,(unsigned)target,next);
    if (rc!=0) return rc<0 ? rc : -5;
    rc=ops->flush(ops->ctx);
    if (rc!=0) return rc<0 ? rc : -5;
    rc=ops->read(ops->ctx,(unsigned)target,sectors[target]);
    if (rc!=0) return rc<0 ? rc : -5;
    return same(next,sectors[target],ZD_JOURNAL_SECTOR_SIZE) ? 0 : -5;
}
int zd_journal_sector_store(const struct zd_journal_sector_ops *ops,
                            const uint8_t *record,uint32_t length) {
    return journal_store(ops,record,length,0);
}
int zd_journal_sector_store_redundant(const struct zd_journal_sector_ops *ops,
                                      const uint8_t *record,uint32_t length) {
    return journal_store(ops,record,length,1);
}
int zd_journal_sector_update_store(void *ctx,const uint8_t *record,
                                   uint32_t length) {
    return zd_journal_sector_store((const struct zd_journal_sector_ops *)ctx,
                                   record,length);
}
