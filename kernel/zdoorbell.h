#ifndef ZEROOS_ZDOORBELL_H
#define ZEROOS_ZDOORBELL_H

#include "types.h"

/*
 * Z-Doorbell — Cache-Line-Padded Wait-Free Shared SPSC Ring.
 *
 * Used between Ring-0 hot-path drivers (AHCI/GPU/HDA/NIC/Input) and Ring-3
 * consumers to eliminate per-event syscall traps and data copies.
 * Producer and consumer indices live on separate 64-byte cache lines to avoid
 * false sharing on Intel Core i3 (Arrandale/Westmere).
 */

#define ZDOORBELL_MAX_CAPACITY 4096U

struct zdoorbell_slot {
    uint64_t handle;
    uint32_t offset;
    uint32_t length;
    uint32_t flags;
    uint32_t seq;
};

struct zdoorbell_ring {
    uint32_t capacity;
    uint32_t mask;
    struct zdoorbell_slot *slots;
    uint8_t pad0[48];
    /* Producer-owned cache line */
    uint32_t head;
    uint32_t pad1[15];
    /* Consumer-owned cache line */
    uint32_t tail;
    uint32_t consumer_sleeping;
    uint32_t pad2[14];
};

int zdoorbell_init(struct zdoorbell_ring *ring, struct zdoorbell_slot *storage,
                   uint32_t capacity_pow2);

/* Push one item; sets *need_wakeup=1 only if consumer flagged sleep. */
int zdoorbell_push(struct zdoorbell_ring *ring,
                   const struct zdoorbell_slot *item, int *need_wakeup);

/* Pop up to `max_items` items in one wait-free batch. */
uint32_t zdoorbell_pop_batch(struct zdoorbell_ring *ring,
                             struct zdoorbell_slot *out, uint32_t max_items);

/* Returns current unread occupancy snapshot. */
uint32_t zdoorbell_count(const struct zdoorbell_ring *ring);

/* Consumer marks itself sleeping (re-check count to avoid lost wakeup!). */
void zdoorbell_set_sleeping(struct zdoorbell_ring *ring, int sleeping);

#endif
