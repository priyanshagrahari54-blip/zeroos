#include "deferred_work.h"

/*
 * ZEROOS deferred-work and deferred-reclamation core. See deferred_work.h for
 * the model. Pure: no locking, no allocation, no libc.
 */

static int cpu_in_range(uint32_t cpu) {
    return cpu < ZEROOS_DEFERRED_MAX_CPUS;
}

void deferred_queue_init(struct deferred_queue *queue, uint32_t concurrency) {
    if (!queue)
        return;
    for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        queue->items[i].object = 0;
        queue->items[i].context = 0;
        queue->items[i].callback = 0;
        queue->items[i].queued_at_epoch = 0;
        queue->items[i].run_count = 0;
        queue->items[i].owner = 0;
        queue->items[i].state = DEFERRED_FREE;
        queue->items[i].once = 1;
        queue->items[i].cancelled = 0;
        queue->items[i].reserved = 0;
    }
    for (uint32_t cpu = 0; cpu < ZEROOS_DEFERRED_MAX_CPUS; ++cpu)
        queue->quiescent[cpu] = 0;
    queue->online_mask = 1ULL;      /* CPU 0 is always online */
    queue->epoch = 1;
    queue->enqueued = 0;
    queue->completed = 0;
    queue->cancelled = 0;
    queue->refused = 0;
    queue->callbacks_ran = 0;
    queue->callback_errors = 0;
    queue->concurrency = concurrency ? concurrency : 1U;
    queue->active = 0;
    queue->shutdown_requested = 0;
    queue->draining = 0;
    queue->reserved[0] = 0;
    queue->reserved[1] = 0;
}

int deferred_cpu_online(struct deferred_queue *queue, uint32_t cpu) {
    if (!queue || !cpu_in_range(cpu))
        return -1;
    queue->online_mask |= 1ULL << cpu;
    queue->quiescent[cpu] = queue->epoch;
    return 0;
}

int deferred_cpu_offline(struct deferred_queue *queue, uint32_t cpu) {
    if (!queue || !cpu_in_range(cpu) || cpu == 0)
        return -1;
    queue->online_mask &= ~(1ULL << cpu);
    return 0;
}

void deferred_cpu_quiescent(struct deferred_queue *queue, uint32_t cpu) {
    if (!queue || !cpu_in_range(cpu))
        return;
    queue->quiescent[cpu] = queue->epoch;
}

/* Minimum quiescent epoch over every online CPU: a queued item completes its
 * grace period once queued_at_epoch is at or below this value. An online CPU
 * that has never reported quiescent keeps the minimum at zero, which blocks
 * reclamation until it does - the fail-safe direction. */
static uint64_t grace_min_epoch(const struct deferred_queue *queue) {
    uint64_t minimum = ~0ULL;
    uint64_t mask = queue->online_mask;
    for (uint32_t cpu = 0; cpu < ZEROOS_DEFERRED_MAX_CPUS; ++cpu) {
        if (!(mask & (1ULL << cpu)))
            continue;
        if (queue->quiescent[cpu] < minimum)
            minimum = queue->quiescent[cpu];
    }
    return minimum == ~0ULL ? 0 : minimum;
}

int deferred_enqueue(struct deferred_queue *queue, void *object,
                     deferred_fn callback, void *context, uint32_t owner) {
    if (!queue || !object || !callback)
        return -1;
    if (queue->draining || queue->shutdown_requested) {
        ++queue->refused;
        return -2;
    }
    for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        struct deferred_item *item = &queue->items[i];
        if (item->state != DEFERRED_FREE)
            continue;
        item->object = object;
        item->context = context;
        item->callback = callback;
        /* Advance the epoch so the grace period for this item requires every
         * online CPU to report a quiescent state *after* the enqueue. A CPU
         * that reported quiescent during the previous epoch has not yet
         * demonstrated it is out of any section that overlapped the enqueue. */
        ++queue->epoch;
        item->queued_at_epoch = queue->epoch;
        item->run_count = 0;
        item->owner = owner;
        item->state = DEFERRED_QUEUED;
        item->once = 1;
        item->cancelled = 0;
        ++queue->enqueued;
        return 0;
    }
    ++queue->refused;
    return -2;
}

void deferred_expedite(struct deferred_queue *queue) {
    if (!queue)
        return;
    /* No reader can still be in a pre-existing section: bump the epoch and
     * mark every online CPU quiescent at the new epoch. Used only when the
     * caller has stopped all read-side activity (shutdown, teardown). */
    ++queue->epoch;
    uint64_t mask = queue->online_mask;
    for (uint32_t cpu = 0; cpu < ZEROOS_DEFERRED_MAX_CPUS; ++cpu)
        if (mask & (1ULL << cpu))
            queue->quiescent[cpu] = queue->epoch;
    for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        struct deferred_item *item = &queue->items[i];
        if (item->state == DEFERRED_QUEUED)
            item->queued_at_epoch = queue->epoch;
    }
}

/* Complete when every online CPU has reported a quiescent state at or after
 * the item's enqueue epoch. quiescent[cpu] is the last epoch at which the CPU
 * was observed outside any read-side section. */
static int item_grace_complete(const struct deferred_item *item,
                               uint64_t minimum) {
    return minimum >= item->queued_at_epoch;
}

/* Ready-pass: promote QUEUED items whose grace period has elapsed. */
static void promote_ready(struct deferred_queue *queue) {
    uint64_t minimum = grace_min_epoch(queue);
    for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        struct deferred_item *item = &queue->items[i];
        if (item->state != DEFERRED_QUEUED)
            continue;
        if (item_grace_complete(item, minimum))
            item->state = DEFERRED_READY;
    }
}

int deferred_cancel(struct deferred_queue *queue, void *object) {
    if (!queue || !object)
        return -1;
    for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        struct deferred_item *item = &queue->items[i];
        if (item->object != object)
            continue;
        if (item->state != DEFERRED_QUEUED && item->state != DEFERRED_READY)
            return -1;
        item->state = DEFERRED_CANCELLED;
        item->cancelled = 1;
        ++queue->cancelled;
        return 0;
    }
    return -1;
}

uint32_t deferred_ready_count(const struct deferred_queue *queue) {
    if (!queue)
        return 0;
    uint64_t minimum = grace_min_epoch(queue);
    uint32_t count = 0;
    for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        const struct deferred_item *item = &queue->items[i];
        if (item->state == DEFERRED_READY)
            ++count;
        else if (item->state == DEFERRED_QUEUED &&
                 item_grace_complete(item, minimum))
            ++count;
    }
    return count;
}

int deferred_take(struct deferred_queue *queue, struct deferred_take *out) {
    if (!queue || !out)
        return -1;
    promote_ready(queue);
    if (queue->active >= queue->concurrency)
        return -1;
    for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        struct deferred_item *item = &queue->items[i];
        if (item->state != DEFERRED_READY)
            continue;
        if (item->once && item->run_count != 0)
            continue;
        if (!item->callback)
            continue;
        out->object = item->object;
        out->context = item->context;
        out->callback = item->callback;
        out->slot = i;
        item->state = DEFERRED_RUNNING;
        ++queue->active;
        ++item->run_count;
        ++queue->callbacks_ran;
        return 0;
    }
    return -1;
}

void deferred_take_complete(struct deferred_queue *queue, uint32_t slot,
                            int ran) {
    if (!queue || slot >= ZEROOS_DEFERRED_MAX_ITEMS)
        return;
    struct deferred_item *item = &queue->items[slot];
    if (item->state != DEFERRED_RUNNING)
        return;
    item->object = 0;
    item->context = 0;
    item->callback = 0;
    item->cancelled = 0;
    item->state = DEFERRED_FREE;
    if (queue->active)
        --queue->active;
    if (ran) {
        ++queue->completed;
    } else {
        ++queue->callback_errors;
    }
}

uint32_t deferred_run(struct deferred_queue *queue, uint32_t budget) {
    if (!queue || budget == 0)
        return 0;
    uint32_t ran = 0;
    while (ran < budget && queue->active < queue->concurrency) {
        struct deferred_take take;
        if (deferred_take(queue, &take) != 0)
            break;
        if (take.callback)
            take.callback(take.object, take.context);
        deferred_take_complete(queue, take.slot, take.callback != 0);
        ++ran;
    }
    return ran;
}

void deferred_begin_shutdown(struct deferred_queue *queue) {
    if (!queue)
        return;
    queue->shutdown_requested = 1;
}

/* Free slots for cancelled items: their objects are released synchronously by
 * the caller (the cancel contract says the caller owns the object once the
 * callback will not run). The core only retires the slot. */
static uint32_t retire_cancelled(struct deferred_queue *queue) {
    uint32_t retired = 0;
    for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        struct deferred_item *item = &queue->items[i];
        if (item->state != DEFERRED_CANCELLED)
            continue;
        item->object = 0;
        item->context = 0;
        item->callback = 0;
        item->state = DEFERRED_FREE;
        ++retired;
    }
    return retired;
}

static uint32_t count_pending(const struct deferred_queue *queue) {
    uint32_t pending = 0;
    for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        uint8_t state = queue->items[i].state;
        if (state != DEFERRED_FREE)
            ++pending;
    }
    return pending;
}

uint32_t deferred_drain(struct deferred_queue *queue, uint32_t budget,
                        int cancel_pending) {
    if (!queue)
        return 0;
    queue->draining = 1;
    queue->shutdown_requested = 1;
    deferred_expedite(queue);
    if (cancel_pending) {
        for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
            struct deferred_item *item = &queue->items[i];
            if (item->state != DEFERRED_QUEUED &&
                item->state != DEFERRED_READY)
                continue;
            item->state = DEFERRED_CANCELLED;
            item->cancelled = 1;
            ++queue->cancelled;
        }
        (void)retire_cancelled(queue);
    } else {
        (void)deferred_run(queue, budget ? budget : ZEROOS_DEFERRED_MAX_ITEMS);
        (void)retire_cancelled(queue);
    }
    uint32_t pending = count_pending(queue);
    if (pending == 0)
        queue->draining = 0;
    return pending;
}

int deferred_debug_validate(const struct deferred_queue *queue) {
    if (!queue)
        return -1;
    if (queue->concurrency == 0 || queue->active > queue->concurrency)
        return -1;
    if ((queue->online_mask & 1ULL) == 0)
        return -1;
    for (uint32_t i = 0; i < ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        const struct deferred_item *item = &queue->items[i];
        if (item->state > DEFERRED_CANCELLED)
            return -1;
        if (item->state == DEFERRED_FREE &&
            (item->object || item->callback))
            return -1;
        if (item->state != DEFERRED_FREE && !item->callback)
            return -1;
        if (item->state == DEFERRED_QUEUED && item->run_count != 0)
            return -1;
        if (item->state == DEFERRED_CANCELLED && item->run_count != 0)
            return -1;
    }
    return 0;
}

const char *deferred_state_name(uint8_t state) {
    switch (state) {
    case DEFERRED_FREE: return "free";
    case DEFERRED_QUEUED: return "queued";
    case DEFERRED_READY: return "ready";
    case DEFERRED_RUNNING: return "running";
    case DEFERRED_CANCELLED: return "cancelled";
    default: return "invalid";
    }
}
