#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <zeroos/desktop/vault_nonce_counter.h>
struct media {
    uint8_t sectors[2][ZD_JOURNAL_SECTOR_SIZE];
    int locked,lock_fail,write_fail,flush_fail,read_fail;
    pthread_mutex_t mutex;
};
static int read_sector(void *p,unsigned slot,uint8_t *out) {
    struct media *m=p; assert(m->locked && slot<2);
    if (m->read_fail) return -5;
    memcpy(out,m->sectors[slot],ZD_JOURNAL_SECTOR_SIZE); return 0;
}
static int write_sector(void *p,unsigned slot,const uint8_t *in) {
    struct media *m=p; assert(m->locked && slot<2);
    if (m->write_fail) return -5;
    memcpy(m->sectors[slot],in,ZD_JOURNAL_SECTOR_SIZE); return 0;
}
static int flush_sector(void *p) {
    struct media *m=p; assert(m->locked); return m->flush_fail ? -5 : 0;
}
static int lock_media(void *p) {
    struct media *m=p;
    if (pthread_mutex_lock(&m->mutex)!=0) return -5;
    if (m->lock_fail) { pthread_mutex_unlock(&m->mutex); return -5; }
    assert(!m->locked); m->locked=1; return 0;
}
static void unlock_media(void *p) {
    struct media *m=p; assert(m->locked); m->locked=0;
    assert(pthread_mutex_unlock(&m->mutex)==0);
}
static uint64_t value(const uint8_t *nonce) {
    uint64_t n=0; for (unsigned i=0;i<8;++i) n|=(uint64_t)nonce[4+i]<<(8*i); return n;
}
struct worker { struct zd_nonce_counter counter; uint64_t values[50]; };
static void *reserve_many(void *arg) {
    struct worker *w=arg;
    uint8_t nonce[ZD_VAULT_NONCE_LEN];
    for (unsigned i=0;i<50;++i) {
        assert(zd_nonce_counter_next(&w->counter,nonce)==0);
        w->values[i]=value(nonce);
    }
    return 0;
}
int main(void) {
    struct media m={0}; struct zd_nonce_counter c,rebooted;
    struct zd_nonce_counter_ops ops={{read_sector,write_sector,flush_sector,&m},
                                     lock_media,unlock_media,&m};
    const uint8_t id[4]={1,2,3,4},other[4]={1,2,3,5};
    uint8_t n[ZD_VAULT_NONCE_LEN],prior[ZD_VAULT_NONCE_LEN];
    struct zd_vault vault; uint8_t key[ZD_VAULT_KEY_LEN]={7};
    uint8_t secret[]={9,8,7}; uint8_t out[8]; uint32_t out_len;
    assert(pthread_mutex_init(&m.mutex,0)==0);
    assert(zd_nonce_counter_open(&c,&ops,id)==-3);
    assert(zd_nonce_counter_provision(&ops,id)==0);
    assert(zd_nonce_counter_provision(&ops,id)==-16);
    assert(zd_nonce_counter_open(&c,&ops,other)==-3);
    assert(zd_nonce_counter_open(&c,&ops,id)==0);
    for (uint64_t i=0;i<100;++i) {
        assert(zd_nonce_counter_next(&c,n)==0);
        assert(!memcmp(n,id,4) && value(n)==i);
    }
    assert(zd_nonce_counter_open(&rebooted,&ops,id)==0);
    assert(zd_nonce_counter_next(&rebooted,n)==0 && value(n)==100);
    /* Invalid reconfiguration invalidates the old provider instead of
     * accidentally continuing to reserve nonces in the old namespace. */
    assert(zd_nonce_counter_open(&c,0,id)==-22);
    memset(n,0x44,sizeof(n));
    assert(zd_nonce_counter_next(&c,n)==-22);
    for (unsigned i=0;i<sizeof(n);++i) assert(n[i]==0);
    assert(zd_nonce_counter_open(&c,&ops,id)==0);
    assert(zd_nonce_counter_open(&c,&ops,0)==-22);
    assert(zd_nonce_counter_next(&c,n)==-22);
    assert(zd_nonce_counter_open(&c,&ops,id)==0);
    /* A failed flush may nevertheless have committed; no nonce is returned,
     * and the next reservation skips that possibly durable counter. */
    memset(n,0x44,sizeof(n)); m.flush_fail=1;
    assert(zd_nonce_counter_next(&rebooted,n)==-5);
    for (unsigned i=0;i<sizeof(n);++i) assert(n[i]==0);
    m.flush_fail=0;
    assert(zd_nonce_counter_next(&rebooted,n)==0 && value(n)==102);
    /* Independent provider objects share the platform lock. */
    {
        struct worker workers[4]; pthread_t threads[4];
        for (unsigned i=0;i<4;++i) {
            assert(zd_nonce_counter_open(&workers[i].counter,&ops,id)==0);
            assert(pthread_create(&threads[i],0,reserve_many,&workers[i])==0);
        }
        for (unsigned i=0;i<4;++i) assert(pthread_join(threads[i],0)==0);
        for (unsigned i=0;i<200;++i)
            for (unsigned j=i+1;j<200;++j)
                assert(workers[i/50].values[i%50]!=workers[j/50].values[j%50]);
    }
    /* Integrate with actual AEAD vault, including forget and slot reuse. */
    zd_vault_init(&vault);
    assert(zd_vault_set_nonce_source(&vault,zd_nonce_counter_next,&rebooted)==0);
    assert(zd_vault_unlock(&vault,key)==0);
    assert(zd_vault_put(&vault,"a",secret,sizeof(secret))==0);
    memcpy(prior,vault.entries[0].ct,sizeof(prior));
    assert(zd_vault_forget(&vault,"a")==0);
    assert(zd_vault_put(&vault,"a",secret,sizeof(secret))==0);
    assert(memcmp(prior,vault.entries[0].ct,sizeof(prior))!=0);
    assert(zd_vault_get(&vault,"a",out,sizeof(out),&out_len)==0);
    assert(out_len==sizeof(secret) && !memcmp(out,secret,sizeof(secret)));
    m.lock_fail=1; memset(n,0x44,sizeof(n));
    assert(zd_nonce_counter_next(&rebooted,n)==-5);
    for (unsigned i=0;i<sizeof(n);++i) assert(n[i]==0);
    m.lock_fail=0;
    /* Exhaustion must not wrap into previously used nonce values. */
    {
        uint8_t record[ZD_UPDATE_JOURNAL_SIZE]={0};
        memcpy(record,"ZVNONCE1",8); memcpy(record+8,id,4);
        memset(record+12,0xff,8);
        assert(lock_media(&m)==0);
        assert(zd_journal_sector_store_redundant(&ops.sectors,record,sizeof(record))==0);
        unlock_media(&m);
        assert(zd_nonce_counter_next(&rebooted,n)==-75);
    }
    /* Missing or corrupt copies fail closed, rather than reusing an old value. */
    memset(m.sectors[0],0,sizeof(m.sectors[0]));
    memset(n,0x44,sizeof(n));
    assert(zd_nonce_counter_next(&rebooted,n)==-3);
    for (unsigned i=0;i<sizeof(n);++i) assert(n[i]==0);
    assert(zd_nonce_counter_open(&c,&ops,id)==-3);
    assert(zd_nonce_counter_provision(&ops,id)==-16);
    /* Replay of just one older, otherwise valid copy produces a generation
     * gap and must not permit a counter reservation. This cannot detect a
     * coordinated replay of both copies. */
    {
        uint8_t stale[ZD_JOURNAL_SECTOR_SIZE];
        memset(m.sectors,0,sizeof(m.sectors));
        assert(zd_nonce_counter_provision(&ops,id)==0);
        assert(zd_nonce_counter_open(&c,&ops,id)==0);
        memcpy(stale,m.sectors[0],sizeof(stale));
        for (unsigned i=0;i<4;++i) assert(zd_nonce_counter_next(&c,n)==0);
        memcpy(m.sectors[0],stale,sizeof(stale));
        memset(n,0x44,sizeof(n));
        assert(zd_nonce_counter_next(&c,n)==-3);
        for (unsigned i=0;i<sizeof(n);++i) assert(n[i]==0);
        assert(zd_nonce_counter_open(&c,&ops,id)==-3);
    }
    assert(!m.locked);
    assert(pthread_mutex_destroy(&m.mutex)==0);
    puts("vault durable nonce counter tests: PASS");
    return 0;
}
