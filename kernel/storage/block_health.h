#ifndef ZEROOS_BLOCK_HEALTH_H
#define ZEROOS_BLOCK_HEALTH_H

#include "../types.h"
#include "block_op_stats.h"
#include "errno.h"

/*
 * Storage reliability classification core (gap-closure section M).
 *
 * Pure, header-only and host-testable: no kernel state, no locks, no I/O.
 * The block layer calls these functions so the policy is defined in one
 * place and executed both by the host unit test and by the kernel's own
 * ramdisk self-tests:
 *
 *   - media error detection: every failed completion is attributed to the
 *     operation that failed and classified below;
 *   - transient vs permanent failures: -SE_IO / -SE_TIMEDOUT from a device
 *     that is still present and online is a transient media error; a device
 *     that entered FAILED is permanent; GONE / POWERED_OFF / -SE_NODEV is
 *     device disappearance; other negative statuses are request-level
 *     failures that do not change device health;
 *   - retry only operations safe to retry: reads and idempotent writes
 *     (same data to the same LBA) within the retry budget; FLUSH is never
 *     retried because a retried barrier cannot restore ordering;
 *   - preserve write ordering across failures: a failed FLUSH barrier fails
 *     every request queued behind it with the barrier's error rather than
 *     issuing them without their durability barrier;
 *   - flush timeout: a FLUSH uses its own timeout (twice the device timeout
 *     plus one tick, or the configured flush timeout);
 *   - degraded behaviour: after a transient media error the device is
 *     DEGRADED: I/O and retries continue at every priority and the state is
 *     reported (block_device_health, block_stats media_errors/degraded_
 *     events). A successful FLUSH proves the volatile cache was persisted
 *     and clears DEGRADED back to OK, as does a successful controller reset
 *     or an explicit return to ONLINE. FAILED ends all I/O (-SE_IO), GONE
 *     ends all I/O (-SE_NODEV).
 */

enum block_health_state {
    BLOCK_HEALTH_OK = 0,        /* no media errors since the last clean flush */
    BLOCK_HEALTH_DEGRADED = 1,  /* media errors seen; see policy above */
    BLOCK_HEALTH_FAILED = 2,    /* recovery exhausted; all I/O -SE_IO */
    BLOCK_HEALTH_GONE = 3       /* device disappeared; all I/O -SE_NODEV */
};

enum block_error_class {
    BLOCK_ERR_NONE = 0,
    BLOCK_ERR_TRANSIENT = 1,    /* media error: retryable if operation safe */
    BLOCK_ERR_PERMANENT = 2,    /* device failed: not retryable */
    BLOCK_ERR_DEVICE_GONE = 3,  /* device no longer present / powered off */
    BLOCK_ERR_REQUEST = 4       /* request-level failure; device unchanged */
};

/*
 * Classification of a completed request's status, given the device state
 * (enum block_state from block.h passed as uint32_t so this header stays
 * independent of block.h's include order: 0 ONLINE, 1 RESETTING, 2 FAILED,
 * 3 GONE, 4 POWERED_OFF).
 */
static inline int block_health_classify(int status, uint32_t device_state) {
    /* Device state dominates: a completion on a device that has been
     * marked gone/failed is a device failure, not a media error. */
    if (device_state == 3U || device_state == 4U)        /* GONE/POWERED_OFF */
        return BLOCK_ERR_DEVICE_GONE;
    if (device_state == 2U)                              /* FAILED */
        return BLOCK_ERR_PERMANENT;
    if (status == 0)
        return BLOCK_ERR_NONE;
    if (status == -SE_NODEV)
        return BLOCK_ERR_DEVICE_GONE;
    if (status == -SE_IO || status == -SE_TIMEDOUT)
        return BLOCK_ERR_TRANSIENT;
    return BLOCK_ERR_REQUEST;                            /* range, proto, ROFS... */
}

/* An operation is safe to retry when repeating it cannot change the
 * outcome: reads, and writes (the same data to the same LBA is idempotent).
 * FLUSH is never retried: a flush that failed may have left the cache in an
 * unknown order, and a retry cannot restore the barrier it was meant to be.
 * Unknown operations are never retried. */
static inline int block_health_op_retry_safe(uint32_t op) {
    return op == (uint32_t)BLOCK_OP_READ || op == (uint32_t)BLOCK_OP_WRITE;
}

/* Full retry decision. Only a transient media error on a retry-safe
 * operation, on a device that is still online/resetting, while the request
 * has retries left. Priority does not change retry safety. */
static inline int block_health_retryable(uint32_t op, uint32_t priority,
                                         int status, uint32_t device_state,
                                         uint32_t retries,
                                         uint32_t max_retries) {
    (void)priority;
    if (!block_health_op_retry_safe(op))
        return 0;
    if (device_state != 0U && device_state != 1U)        /* ONLINE/RESETTING */
        return 0;
    if (block_health_classify(status, device_state) != BLOCK_ERR_TRANSIENT)
        return 0;
    return retries < max_retries;
}

/* Health transition on a failed completion. A transient media error moves
 * an online device to DEGRADED; a permanent failure moves it to FAILED; a
 * gone device becomes GONE. A request-level failure leaves health alone. */
static inline uint32_t block_health_on_error(uint32_t health,
                                             enum block_error_class klass) {
    if (klass == BLOCK_ERR_DEVICE_GONE)
        return BLOCK_HEALTH_GONE;
    if (klass == BLOCK_ERR_PERMANENT)
        return BLOCK_HEALTH_FAILED;
    if (klass == BLOCK_ERR_TRANSIENT && health == BLOCK_HEALTH_OK)
        return BLOCK_HEALTH_DEGRADED;
    return health;
}

/* A successful FLUSH is the only proof that the device's volatile cache was
 * persisted: it clears DEGRADED back to OK (never FAILED/GONE). A successful
 * controller reset and an explicit ONLINE state change use the same rule. */
static inline uint32_t block_health_on_flush_ok(uint32_t health) {
    return health == BLOCK_HEALTH_DEGRADED ? BLOCK_HEALTH_OK : health;
}

static inline uint32_t block_health_on_reset_ok(uint32_t health) {
    return block_health_on_flush_ok(health);
}

/* Health for a device-level state change (block_device_set_state). Set to
 * ONLINE resets health to OK (explicit recovery); FAILED/GONE follow. */
static inline uint32_t block_health_on_state(uint32_t state) {
    if (state == 3U || state == 4U)                      /* GONE/POWERED_OFF */
        return BLOCK_HEALTH_GONE;
    if (state == 2U)                                     /* FAILED */
        return BLOCK_HEALTH_FAILED;
    return BLOCK_HEALTH_OK;                              /* ONLINE/RESETTING */
}

/* Policy query: may the block layer accept a request of `op` at `priority`
 * (0 foreground, 1 normal, 2 background) on a device with `health`? */
static inline int block_health_allows_io(uint32_t health, uint32_t op,
                                         uint32_t priority) {
    if (op > (uint32_t)BLOCK_OP_FLUSH || priority > 2U)
        return 0;
    if (health == BLOCK_HEALTH_FAILED || health == BLOCK_HEALTH_GONE)
        return 0;
    return 1;
}

/* A failed FLUSH revokes the ordering guarantee for every request queued
 * behind it: those requests were submitted after the barrier and must fail
 * with the barrier's error instead of being issued, because their
 * durability order can no longer be established. */
static inline int block_health_flush_failure_fails_followers(uint32_t op,
                                                             int status) {
    return op == (uint32_t)BLOCK_OP_FLUSH && status < 0;
}

/* Effective timeout for a FLUSH barrier: a configured flush timeout always
 * wins; otherwise twice the device timeout plus one tick, never zero. */
static inline uint32_t block_health_flush_timeout(uint32_t flush_timeout,
                                                  uint32_t timeout_ticks) {
    if (flush_timeout)
        return flush_timeout;
    uint64_t value = (uint64_t)timeout_ticks * 2ULL + 1ULL;
    if (value > 0x7fffffffULL)
        value = 0x7fffffffULL;
    if (value == 0)
        value = 1;
    return (uint32_t)value;
}

#endif
