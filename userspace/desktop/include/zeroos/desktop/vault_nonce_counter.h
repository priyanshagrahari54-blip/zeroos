#ifndef ZEROOS_DESKTOP_VAULT_NONCE_COUNTER_H
#define ZEROOS_DESKTOP_VAULT_NONCE_COUNTER_H
#ifdef ZEROOS_KERNEL
#include "types.h"
#define ZD_VAULT_NONCE_LEN 12
#else
#include <zeroos/desktop/vault.h>
#endif
#include <zeroos/desktop/update_journal_store.h>

/* Durable counter-based vault nonce provider. The platform must exclusively
 * reserve two sectors per namespace, serialize ALL users of those sectors via
 * a shared cross-process/device lock, and provide ordered durable flush. The
 * storage must also be protected against erasure, rollback, cloning and
 * malicious modification: a CRC and two sectors do NOT provide anti-replay.
 * A namespace must never be reused with a given key, including after media
 * replacement or snapshot restore. No production platform binds this yet. */
struct zd_nonce_counter_ops {
    struct zd_journal_sector_ops sectors;
    int (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    void *lock_ctx;
};
struct zd_nonce_counter {
    struct zd_nonce_counter_ops ops;
    uint8_t namespace_id[4];
    uint8_t ready;
};
/* Provision on blank media ONLY for a new key/namespace. If provisioning
 * fails after writing either sector, retire that key/namespace rather than
 * silently resetting it. Reprovisioning an existing record is rejected. */
int zd_nonce_counter_provision(const struct zd_nonce_counter_ops *ops,
                               const uint8_t namespace_id[4]);
/* Open checks both copies and the expected namespace; it never provisions. */
int zd_nonce_counter_open(struct zd_nonce_counter *counter,
                          const struct zd_nonce_counter_ops *ops,
                          const uint8_t namespace_id[4]);
/* Compatible with zd_vault_set_nonce_source. Reserves the next value durably
 * before returning it. On any error no nonce is returned. External storage
 * rollback or a second writer bypassing the common lock can still cause reuse. */
int zd_nonce_counter_next(void *counter,uint8_t nonce[ZD_VAULT_NONCE_LEN]);
#endif
