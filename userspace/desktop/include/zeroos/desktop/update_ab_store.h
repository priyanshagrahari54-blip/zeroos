#ifndef ZEROOS_DESKTOP_UPDATE_AB_STORE_H
#define ZEROOS_DESKTOP_UPDATE_AB_STORE_H
#include <zeroos/desktop/snapshot.h>
#include <zeroos/desktop/update_journal_store.h>

/* Experimental A/B storage implementation, not a bootloader. All callbacks
 * must be serialized, reserved exclusively for updates, and durable on flush.
 * select_boot must atomically and durably update the selector actually used by
 * the bootloader, surviving reset. No such selector is currently wired in OS.
 * metadata and checkpoint must use separate reserved sector pairs. The bind
 * check rejects identical callback/context pairs but cannot detect all aliases. */
struct zd_ab_storage_ops {
    int (*read_slot)(void *ctx, unsigned slot, uint32_t sector, uint8_t *out);
    int (*write_slot)(void *ctx, unsigned slot, uint32_t sector, const uint8_t *in);
    int (*flush_slots)(void *ctx);
    int (*get_boot)(void *ctx, unsigned *slot);
    int (*select_boot)(void *ctx, unsigned slot);
    void *ctx;
    struct zd_journal_sector_ops metadata;
    struct zd_journal_sector_ops checkpoint;
};
struct zd_ab_storage {
    struct zd_ab_storage_ops io;
    uint32_t sectors_per_slot;
};
/* Configures an adapter for zd_snapshots_bind_update. Callers must load and
 * recover the update checkpoint before starting updates, keep this object
 * alive, protect trust/rollback state, and supply the platform boot selector. */
int zd_ab_storage_bind(struct zd_ab_storage *backend,
                       const struct zd_ab_storage_ops *io,
                       uint32_t sectors_per_slot,
                       struct zd_update_slot_ops *out);
#endif
