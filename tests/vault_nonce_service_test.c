/* Kernel nonce-service wiring with mocked block I/O and host mutexes. */
#include <stdint.h>
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "storage/block.h"
#include "storage/vault_nonce_service.h"
#include "syscall.h"
static uint8_t media[4][512];
static int fail_flush;
static pthread_mutex_t admin=PTHREAD_MUTEX_INITIALIZER, counter=PTHREAD_MUTEX_INITIALIZER;
void kmutex_init(struct kmutex *m,const char *name) { memset(m,0,sizeof(*m)); m->name=name; }
static pthread_mutex_t *host_mutex(struct kmutex *m) {
    return !strcmp(m->name,"vault-nonce-admin") ? &admin : &counter;
}
void kmutex_lock(struct kmutex *m) { assert(!pthread_mutex_lock(host_mutex(m))); }
void kmutex_unlock(struct kmutex *m) { assert(!pthread_mutex_unlock(host_mutex(m))); }
int block_rw(struct block_device *dev,uint32_t op,uint64_t lba,void *buffer,
             uint64_t length,uint8_t priority) {
    (void)dev; assert(lba<4 && length==512 && priority==BLOCK_PRIO_FOREGROUND);
    assert(((uintptr_t)buffer&3u)==0);
    if (op==BLOCK_OP_READ) memcpy(buffer,media[lba],512);
    else { assert(op==BLOCK_OP_WRITE); memcpy(media[lba],buffer,512); }
    return 0;
}
int block_flush(struct block_device *dev,uint8_t priority) {
    (void)dev; assert(priority==BLOCK_PRIO_FOREGROUND); return fail_flush ? -5 : 0;
}
static uint64_t count(const uint8_t *n) {
    uint64_t value=0; for (unsigned i=0;i<8;++i) value|=(uint64_t)n[4+i]<<(8*i); return value;
}
struct worker { uint64_t values[50]; };
static void *reserve(void *ctx) {
    struct worker *w=ctx; uint8_t nonce[12];
    for (unsigned i=0;i<50;++i) { assert(vault_nonce_service_next(nonce)==0); w->values[i]=count(nonce); }
    return 0;
}
int main(void) {
    struct block_device root={0},part={0};
    const uint8_t id[4]={5,6,7,8}; uint8_t nonce[12];
    root.in_use=1; root.sector_size=512;
    part.in_use=1; part.parent=&root; part.sector_size=512; part.sectors=4;
    memset(nonce,0x44,sizeof(nonce));
    assert(vault_nonce_service_next(nonce)==-ZEROOS_ENOSYS);
    for (unsigned i=0;i<sizeof(nonce);++i) assert(nonce[i]==0);
    vault_nonce_service_init(); vault_nonce_service_init();
    assert(!vault_nonce_service_ready());
    memset(nonce,0x44,sizeof(nonce));
    assert(vault_nonce_service_next(nonce)==-ZEROOS_ENOSYS);
    for (unsigned i=0;i<sizeof(nonce);++i) assert(nonce[i]==0);
    assert(vault_nonce_service_configure(&part,1,2,id,1)==-3);
    assert(!vault_nonce_service_ready());
    assert(vault_nonce_service_configure(&part,1,2,id,0)==0);
    assert(vault_nonce_service_ready());
    assert(vault_nonce_service_configure(&part,1,2,id,1)==-ZEROOS_EBUSY);
    assert(vault_nonce_service_next(nonce)==0 && !memcmp(nonce,id,4) && count(nonce)==0);
    fail_flush=1; assert(vault_nonce_service_next(nonce)==-5); fail_flush=0;
    assert(vault_nonce_service_next(nonce)==0 && count(nonce)==2);
    {
        struct worker w[4]; pthread_t t[4];
        for (unsigned i=0;i<4;++i) assert(!pthread_create(&t[i],0,reserve,&w[i]));
        for (unsigned i=0;i<4;++i) assert(!pthread_join(t[i],0));
        for (unsigned i=0;i<200;++i) for (unsigned j=i+1;j<200;++j)
            assert(w[i/50].values[i%50]!=w[j/50].values[j%50]);
    }
    memset(media[1],0,512);
    assert(vault_nonce_service_next(nonce)==-3);
    puts("vault nonce kernel service wiring: PASS");
    return 0;
}
