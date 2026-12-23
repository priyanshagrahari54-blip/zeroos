#include <assert.h>
#include <stdio.h>
#include "zblackbox.h"

static struct zblackbox_ring ring;

int main(void) {
    int recovered = -1;
    struct zblackbox_event ev;

    /* 1. Fresh init clears invalid memory. */
    ring.magic = 0xDEADBEEFULL;
    assert(zblackbox_init_or_recover(&ring, &recovered) == 0);
    assert(recovered == 0);
    assert(zblackbox_header_valid(&ring) == 1);
    assert(zblackbox_should_safe_revert(&ring) == 0);

    /* 2. Z-SafeRevert triggers after 2 consecutive unclean boots. */
    assert(zblackbox_begin_boot(&ring, 100ULL) == 0);
    assert(zblackbox_should_safe_revert(&ring) == 0);
    /* Crash #1 (begin_boot called without mark_boot_healthy). */
    assert(zblackbox_begin_boot(&ring, 200ULL) == 0);
    assert(ring.failed_boot_streak == 1U);
    assert(zblackbox_should_safe_revert(&ring) == 0);
    /* Crash #2 -> auto safe-revert armed. */
    assert(zblackbox_begin_boot(&ring, 300ULL) == 0);
    assert(ring.failed_boot_streak == 2U);
    assert(zblackbox_should_safe_revert(&ring) == 1);

    /* 3. Marking boot healthy clears failure streak & safe-revert latch. */
    assert(zblackbox_mark_boot_healthy(&ring, 400ULL) == 0);
    assert(ring.failed_boot_streak == 0U);
    assert(zblackbox_should_safe_revert(&ring) == 0);

    /* 4. Wraparound keeps the newest ZBLACKBOX_MAX_EVENTS entries in order. */
    for (uint32_t i = 0; i < ZBLACKBOX_MAX_EVENTS + 10U; ++i) {
        assert(zblackbox_record(&ring, ZBB_EVT_THERMAL_SAMPLE, (uint16_t)(i & 0xFFFFU),
                                1000ULL + i, i, i * 2ULL) == 0);
    }
    assert(ring.count == ZBLACKBOX_MAX_EVENTS);
    assert(zblackbox_get(&ring, 0U, &ev) == 0);
    assert(ev.data0 == 10ULL);
    assert(zblackbox_get(&ring, ZBLACKBOX_MAX_EVENTS - 1U, &ev) == 0);
    assert(ev.data0 == ZBLACKBOX_MAX_EVENTS + 9ULL);

    /* 5. Recover succeeds on valid header, rejects single-bit corruption. */
    assert(zblackbox_init_or_recover(&ring, &recovered) == 0);
    assert(recovered == 1);
    ring.failed_boot_streak ^= 1U;
    assert(zblackbox_header_valid(&ring) == 0);
    assert(zblackbox_record(&ring, ZBB_EVT_PANIC, 1U, 9999ULL, 0ULL, 0ULL) == -1);
    assert(zblackbox_init_or_recover(&ring, &recovered) == 0);
    assert(recovered == 0);

    /* 6. Persisted ZJFS state merge preserves unclean boot streak & rejects corrupt image. */
    static struct zblackbox_ring saved;
    assert(zblackbox_init_or_recover(&saved, &recovered) == 0);
    assert(zblackbox_begin_boot(&saved, 10ULL) == 0); /* unclean #1 */
    assert(zblackbox_begin_boot(&saved, 20ULL) == 0); /* streak=1, still in progress */
    assert(zblackbox_begin_boot(&ring, 30ULL) == 0);
    assert(zblackbox_apply_persisted(&ring, &saved) == 0);
    assert(ring.failed_boot_streak == 2U);
    assert(zblackbox_should_safe_revert(&ring) == 1);
    saved.header_checksum ^= 0x55U;
    assert(zblackbox_apply_persisted(&ring, &saved) == -1);

    puts("zblackbox-test: PASS");
    return 0;
}
