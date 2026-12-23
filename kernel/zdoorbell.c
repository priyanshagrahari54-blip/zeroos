#include "zdoorbell.h"

static int is_pow2(uint32_t v) {
    return v != 0U && (v & (v - 1U)) == 0U;
}

int zdoorbell_init(struct zdoorbell_ring *ring, struct zdoorbell_slot *storage,
                   uint32_t capacity_pow2) {
    if (!ring || !storage || capacity_pow2 < 2U ||
        capacity_pow2 > ZDOORBELL_MAX_CAPACITY || !is_pow2(capacity_pow2))
        return -1;
    ring->capacity = capacity_pow2;
    ring->mask = capacity_pow2 - 1U;
    ring->slots = storage;
    __atomic_store_n(&ring->head, 0U, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->tail, 0U, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->consumer_sleeping, 0U, __ATOMIC_RELAXED);
    return 0;
}

int zdoorbell_push(struct zdoorbell_ring *ring,
                   const struct zdoorbell_slot *item, int *need_wakeup) {
    if (!ring || !ring->slots || !item)
        return -1;
    uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE);
    if ((head - tail) >= ring->capacity)
        return -1; /* ring full */
    ring->slots[head & ring->mask] = *item;
    __atomic_store_n(&ring->head, head + 1U, __ATOMIC_RELEASE);
    if (need_wakeup)
        *need_wakeup = __atomic_load_n(&ring->consumer_sleeping, __ATOMIC_ACQUIRE) ? 1 : 0;
    return 0;
}

uint32_t zdoorbell_pop_batch(struct zdoorbell_ring *ring,
                             struct zdoorbell_slot *out, uint32_t max_items) {
    if (!ring || !ring->slots || !out || max_items == 0U)
        return 0U;
    uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
    uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
    uint32_t avail = head - tail;
    uint32_t take = avail < max_items ? avail : max_items;
    for (uint32_t i = 0U; i < take; ++i)
        out[i] = ring->slots[(tail + i) & ring->mask];
    if (take > 0U)
        __atomic_store_n(&ring->tail, tail + take, __ATOMIC_RELEASE);
    return take;
}

uint32_t zdoorbell_count(const struct zdoorbell_ring *ring) {
    if (!ring || !ring->slots)
        return 0U;
    uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
    uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE);
    return head - tail;
}

void zdoorbell_set_sleeping(struct zdoorbell_ring *ring, int sleeping) {
    if (!ring)
        return;
    __atomic_store_n(&ring->consumer_sleeping, sleeping ? 1U : 0U, __ATOMIC_RELEASE);
}
