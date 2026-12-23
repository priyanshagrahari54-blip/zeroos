#ifndef ZEROOS_ZBLACKBOX_H
#define ZEROOS_ZBLACKBOX_H

#include "types.h"

/*
 * Z-BlackBox Flight Recorder & Z-SafeRevert Auto-Rollback Latch.
 *
 * Fixed-size static ring buffer (zero heap, zero FP/SIMD) capturing compact
 * driver/IRQ/thermal/DMA/panic events with an FNV-1a header integrity checksum
 * so post-reboot inspection rejects corrupt or uninitialized memory.
 *
 * Z-SafeRevert tracks consecutive unclean boots and automatically signals
 * safe-mode fallback after ZBLACKBOX_FAIL_THRESHOLD (2) failed boots until
 * userspace/shell explicitly calls zblackbox_mark_boot_healthy().
 */

#define ZBLACKBOX_MAGIC          0x5A424C4B58424F58ULL /* "ZBLKXBOX" */
#define ZBLACKBOX_VERSION        1U
#define ZBLACKBOX_MAX_EVENTS     512U
#define ZBLACKBOX_FAIL_THRESHOLD 2U

enum zblackbox_kind {
    ZBB_EVT_NONE = 0,
    ZBB_EVT_BOOT_START,
    ZBB_EVT_BOOT_HEALTHY,
    ZBB_EVT_DRIVER_STATE,
    ZBB_EVT_IRQ_FAULT,
    ZBB_EVT_THERMAL_SAMPLE,
    ZBB_EVT_EC_REVERT,
    ZBB_EVT_DMA_ERROR,
    ZBB_EVT_MSR_PROCHOT,
    ZBB_EVT_PANIC
};

struct zblackbox_event {
    uint64_t timestamp_ns;
    uint32_t seq;
    uint16_t kind;
    uint16_t code;
    uint64_t data0;
    uint64_t data1;
};

struct zblackbox_ring {
    uint64_t magic;
    uint32_t version;
    uint32_t head;
    uint32_t count;
    uint32_t next_seq;
    uint32_t failed_boot_streak;
    uint8_t safe_revert_active;
    uint8_t boot_in_progress;
    uint8_t reserved[2];
    uint32_t header_checksum;
    struct zblackbox_event events[ZBLACKBOX_MAX_EVENTS];
};

/* Initialize a fresh ring, OR recover/validate an existing persistent region. */
int zblackbox_init_or_recover(struct zblackbox_ring *ring, int *recovered_out);

/* Integrity check over header fields (returns 1 if valid, 0 if corrupt). */
int zblackbox_header_valid(const struct zblackbox_ring *ring);

/* Record a flight-recorder event; wraps cleanly when full. */
int zblackbox_record(struct zblackbox_ring *ring, uint16_t kind, uint16_t code,
                     uint64_t timestamp_ns, uint64_t data0, uint64_t data1);

/* Retrieve event by relative age (0 = oldest retained, count-1 = newest). */
int zblackbox_get(const struct zblackbox_ring *ring, uint32_t age_from_oldest,
                  struct zblackbox_event *out);

/* Z-SafeRevert boot lifecycle helpers. */
int zblackbox_begin_boot(struct zblackbox_ring *ring, uint64_t timestamp_ns);
int zblackbox_apply_persisted(struct zblackbox_ring *ring,
                              const struct zblackbox_ring *saved);
int zblackbox_mark_boot_healthy(struct zblackbox_ring *ring, uint64_t timestamp_ns);
int zblackbox_should_safe_revert(const struct zblackbox_ring *ring);

#endif
