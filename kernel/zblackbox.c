#include "zblackbox.h"

static uint32_t fnv1a_step(uint32_t h, uint32_t v) {
    for (uint32_t i = 0; i < 4U; ++i) {
        h ^= (v >> (i * 8U)) & 0xFFU;
        h *= 16777619U;
    }
    return h;
}

static uint32_t compute_header_checksum(const struct zblackbox_ring *r) {
    uint32_t h = 2166136261U;
    h = fnv1a_step(h, (uint32_t)(r->magic & 0xFFFFFFFFU));
    h = fnv1a_step(h, (uint32_t)(r->magic >> 32));
    h = fnv1a_step(h, r->version);
    h = fnv1a_step(h, r->head);
    h = fnv1a_step(h, r->count);
    h = fnv1a_step(h, r->next_seq);
    h = fnv1a_step(h, r->failed_boot_streak);
    h = fnv1a_step(h, ((uint32_t)r->safe_revert_active << 8) |
                      (uint32_t)r->boot_in_progress);
    return h;
}

static void refresh_checksum(struct zblackbox_ring *r) {
    r->header_checksum = compute_header_checksum(r);
}

int zblackbox_header_valid(const struct zblackbox_ring *ring) {
    if (!ring)
        return 0;
    if (ring->magic != ZBLACKBOX_MAGIC || ring->version != ZBLACKBOX_VERSION)
        return 0;
    if (ring->head >= ZBLACKBOX_MAX_EVENTS || ring->count > ZBLACKBOX_MAX_EVENTS)
        return 0;
    return ring->header_checksum == compute_header_checksum(ring);
}

static void clear_ring(struct zblackbox_ring *ring) {
    ring->magic = ZBLACKBOX_MAGIC;
    ring->version = ZBLACKBOX_VERSION;
    ring->head = 0U;
    ring->count = 0U;
    ring->next_seq = 1U;
    ring->failed_boot_streak = 0U;
    ring->safe_revert_active = 0U;
    ring->boot_in_progress = 0U;
    ring->reserved[0] = 0U;
    ring->reserved[1] = 0U;
    for (uint32_t i = 0; i < ZBLACKBOX_MAX_EVENTS; ++i) {
        ring->events[i].timestamp_ns = 0ULL;
        ring->events[i].seq = 0U;
        ring->events[i].kind = ZBB_EVT_NONE;
        ring->events[i].code = 0U;
        ring->events[i].data0 = 0ULL;
        ring->events[i].data1 = 0ULL;
    }
    refresh_checksum(ring);
}

int zblackbox_init_or_recover(struct zblackbox_ring *ring, int *recovered_out) {
    if (!ring)
        return -1;
    if (zblackbox_header_valid(ring)) {
        if (recovered_out)
            *recovered_out = 1;
        return 0;
    }
    clear_ring(ring);
    if (recovered_out)
        *recovered_out = 0;
    return 0;
}

int zblackbox_record(struct zblackbox_ring *ring, uint16_t kind, uint16_t code,
                     uint64_t timestamp_ns, uint64_t data0, uint64_t data1) {
    if (!zblackbox_header_valid(ring))
        return -1;
    uint32_t slot = ring->head;
    ring->events[slot].timestamp_ns = timestamp_ns;
    ring->events[slot].seq = ring->next_seq++;
    ring->events[slot].kind = kind;
    ring->events[slot].code = code;
    ring->events[slot].data0 = data0;
    ring->events[slot].data1 = data1;
    ring->head = (slot + 1U) % ZBLACKBOX_MAX_EVENTS;
    if (ring->count < ZBLACKBOX_MAX_EVENTS)
        ring->count++;
    refresh_checksum(ring);
    return 0;
}

int zblackbox_get(const struct zblackbox_ring *ring, uint32_t age_from_oldest,
                  struct zblackbox_event *out) {
    if (!out || !zblackbox_header_valid(ring) || age_from_oldest >= ring->count)
        return -1;
    uint32_t start = (ring->head + ZBLACKBOX_MAX_EVENTS - ring->count) %
                     ZBLACKBOX_MAX_EVENTS;
    uint32_t idx = (start + age_from_oldest) % ZBLACKBOX_MAX_EVENTS;
    *out = ring->events[idx];
    return 0;
}

int zblackbox_begin_boot(struct zblackbox_ring *ring, uint64_t timestamp_ns) {
    if (!zblackbox_header_valid(ring))
        return -1;
    if (ring->boot_in_progress) {
        /* Previous boot never reached healthy mark -> increment failure streak. */
        if (ring->failed_boot_streak < 0xFFFFFFFFU)
            ring->failed_boot_streak++;
    }
    if (ring->failed_boot_streak >= ZBLACKBOX_FAIL_THRESHOLD)
        ring->safe_revert_active = 1U;
    ring->boot_in_progress = 1U;
    refresh_checksum(ring);
    return zblackbox_record(ring, ZBB_EVT_BOOT_START,
                            (uint16_t)ring->failed_boot_streak,
                            timestamp_ns, ring->safe_revert_active, 0ULL);
}

int zblackbox_mark_boot_healthy(struct zblackbox_ring *ring, uint64_t timestamp_ns) {
    if (!zblackbox_header_valid(ring))
        return -1;
    ring->boot_in_progress = 0U;
    ring->failed_boot_streak = 0U;
    ring->safe_revert_active = 0U;
    refresh_checksum(ring);
    return zblackbox_record(ring, ZBB_EVT_BOOT_HEALTHY, 0U,
                            timestamp_ns, 0ULL, 0ULL);
}

int zblackbox_apply_persisted(struct zblackbox_ring *ring,
                              const struct zblackbox_ring *saved) {
    if (!zblackbox_header_valid(ring) || !zblackbox_header_valid(saved))
        return -1;
    uint32_t streak = saved->failed_boot_streak;
    if (saved->boot_in_progress && streak < 0xFFFFFFFFU)
        streak++;
    if (streak > ring->failed_boot_streak)
        ring->failed_boot_streak = streak;
    if (ring->failed_boot_streak >= ZBLACKBOX_FAIL_THRESHOLD)
        ring->safe_revert_active = 1U;
    refresh_checksum(ring);
    return 0;
}

int zblackbox_should_safe_revert(const struct zblackbox_ring *ring) {
    if (!zblackbox_header_valid(ring))
        return 0;
    return ring->safe_revert_active ? 1 : 0;
}
