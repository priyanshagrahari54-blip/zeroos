#include <zeroos/desktop/vault_nonce_counter.h>
#include "vault_nonce_service.h"
#include "update_journal_block.h"
#include "../ksync.h"
#include "../syscall.h"

/* This is a singleton so every kernel caller shares the same sleeping lock.
 * Boot must initialize it before creating threads; configuration is explicit
 * and never implicitly formats persistent media. */
static struct {
    struct kmutex admin;
    struct kmutex counter_lock;
    struct update_journal_block block;
    struct zd_nonce_counter_ops ops;
    struct zd_nonce_counter counter;
    int initialized;
    int ready;
} service;
static int acquire(void *ctx) { kmutex_lock((struct kmutex *)ctx); return 0; }
static void release(void *ctx) { kmutex_unlock((struct kmutex *)ctx); }
void vault_nonce_service_init(void) {
    if (service.initialized) return;
    kmutex_init(&service.admin,"vault-nonce-admin");
    kmutex_init(&service.counter_lock,"vault-nonce-counter");
    service.initialized=1;
}
int vault_nonce_service_configure(struct block_device *partition,
                                   uint64_t lba0,uint64_t lba1,
                                   const uint8_t id[4],int open_existing) {
    int rc;
    if (!service.initialized || !id || (open_existing!=0 && open_existing!=1))
        return -ZEROOS_EINVAL;
    kmutex_lock(&service.admin);
    if (service.ready) { kmutex_unlock(&service.admin); return -ZEROOS_EBUSY; }
    rc=update_journal_block_init(&service.block,partition,lba0,lba1);
    if (!rc) rc=update_journal_block_bind(&service.block,&service.ops.sectors);
    service.ops.lock=acquire;
    service.ops.unlock=release;
    service.ops.lock_ctx=&service.counter_lock;
    if (!rc && !open_existing) rc=zd_nonce_counter_provision(&service.ops,id);
    if (!rc) rc=zd_nonce_counter_open(&service.counter,&service.ops,id);
    if (!rc) service.ready=1;
    kmutex_unlock(&service.admin);
    return rc;
}
int vault_nonce_service_next(uint8_t out[VAULT_SERVICE_NONCE_SIZE]) {
    int rc;
    if (!out) return -ZEROOS_EINVAL;
    /* Do not leave a previous nonce in the caller's buffer on failure. */
    for (unsigned i=0;i<VAULT_SERVICE_NONCE_SIZE;++i) out[i]=0;
    if (!service.initialized) return -ZEROOS_ENOSYS;
    kmutex_lock(&service.admin);
    rc=service.ready ? zd_nonce_counter_next(&service.counter,out) : -ZEROOS_ENOSYS;
    kmutex_unlock(&service.admin);
    return rc;
}
int vault_nonce_service_ready(void) {
    int result;
    if (!service.initialized) return 0;
    kmutex_lock(&service.admin);
    result=service.ready;
    kmutex_unlock(&service.admin);
    return result;
}
