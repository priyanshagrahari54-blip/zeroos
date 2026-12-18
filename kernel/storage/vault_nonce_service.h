#ifndef ZEROOS_VAULT_NONCE_SERVICE_H
#define ZEROOS_VAULT_NONCE_SERVICE_H
#include "../types.h"
struct block_device;
#define VAULT_SERVICE_NONCE_SIZE 12U
/* Called once during early boot, before launching userspace. */
void vault_nonce_service_init(void);
/* Trusted kernel provisioning only. The caller must exclusively reserve the
 * sectors, secure the storage and protect it from rollback/cloning, pin the
 * device lifetime, and bind namespace to a fresh key. open_existing=1 opens
 * state only; 0 may provision blank sectors and MUST only be used with a new
 * key/namespace. This is not called automatically by the current OS. */
int vault_nonce_service_configure(struct block_device *partition,
                                   uint64_t lba0,uint64_t lba1,
                                   const uint8_t namespace_id[4],
                                   int open_existing);
/* Returns -ENOSYS until configured; caller must not infer rollback resistance. */
int vault_nonce_service_next(uint8_t out[VAULT_SERVICE_NONCE_SIZE]);
int vault_nonce_service_ready(void);
#endif
