#ifndef ZEROOS_DESKTOP_UPDATE_JOURNAL_STORE_H
#define ZEROOS_DESKTOP_UPDATE_JOURNAL_STORE_H

#ifdef ZEROOS_KERNEL
#include "types.h"
#include <zeroos/desktop/update_journal_format.h>
#else
#include <stdint.h>
#include <zeroos/desktop/update.h>
#endif

/* Two dedicated, independently writable 512-byte sectors. The platform must
 * reserve them outside slot payloads, serialize callers, preserve ordering,
 * and implement durable flush. This format detects many torn writes, but
 * cannot distinguish an erased sector from an unused one or detect replay or
 * malicious replacement. No production device or boot recovery is bound here. */
#define ZD_JOURNAL_SECTOR_SIZE 512u
struct zd_journal_sector_ops {
    int (*read)(void *ctx, unsigned slot, uint8_t sector[ZD_JOURNAL_SECTOR_SIZE]);
    int (*write)(void *ctx, unsigned slot, const uint8_t sector[ZD_JOURNAL_SECTOR_SIZE]);
    int (*flush)(void *ctx);
    void *ctx;
};

/* Returns 0 and newest checkpoint, -2 for two blank sectors, -3 for corrupt
 * media, or a negative I/O error. Both sectors must be readable: do not guess
 * which one is newest when a read fails. Any nonblank corrupt sector fails
 * closed: it may have held a newer acknowledged checkpoint. Records of the
 * same generation must be identical, and distinct generations must be
 * consecutive. This does not detect coordinated replay. A read callback's -2 is mapped to -5
 * so that it cannot be mistaken for blank media. Validate the checkpoint. */
int zd_journal_sector_load(const struct zd_journal_sector_ops *ops,
                           uint8_t record[ZD_UPDATE_JOURNAL_SIZE]);
/* Strict forms fail if either copy is blank or invalid. They cannot detect
 * rollback of both sectors, so do not substitute for anti-rollback storage. */
int zd_journal_sector_load_redundant(const struct zd_journal_sector_ops *ops,
                                     uint8_t record[ZD_UPDATE_JOURNAL_SIZE]);
/* Write the older/blank sector, flush, and check readback. A failed write or
 * flush has an indeterminate durable outcome; stop and reload before retrying.
 * Requires sectors initially zeroed, and rejects generation overflow. */
int zd_journal_sector_store(const struct zd_journal_sector_ops *ops,
                            const uint8_t *record, uint32_t length);
int zd_journal_sector_store_redundant(const struct zd_journal_sector_ops *ops,
                                      const uint8_t *record,uint32_t length);
/* Adapter for zd_update_ops.journal_store; ctx points to sector ops. */
int zd_journal_sector_update_store(void *ctx, const uint8_t *record,
                                   uint32_t length);
#endif
