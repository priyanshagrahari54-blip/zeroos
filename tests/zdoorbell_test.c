#include <assert.h>
#include <stdio.h>
#include "zdoorbell.h"

int main(void) {
    struct zdoorbell_slot storage[8];
    struct zdoorbell_slot out[8];
    struct zdoorbell_ring ring;
    int wake = 0;

    /* Reject non-power-of-two capacity. */
    assert(zdoorbell_init(&ring, storage, 6U) == -1);
    assert(zdoorbell_init(&ring, storage, 8U) == 0);
    assert(zdoorbell_count(&ring) == 0U);

    /* Fill ring completely, verify wake suppression when consumer awake. */
    for (uint32_t i = 0U; i < 8U; ++i) {
        struct zdoorbell_slot it = { 0x1000ULL + i, i * 64U, 64U, 1U, i + 1U };
        assert(zdoorbell_push(&ring, &it, &wake) == 0);
        assert(wake == 0);
    }
    struct zdoorbell_slot extra = { 99ULL, 0U, 0U, 0U, 99U };
    assert(zdoorbell_push(&ring, &extra, &wake) == -1); /* full */
    assert(zdoorbell_count(&ring) == 8U);

    /* Batch pop verifies FIFO order and wraparound. */
    assert(zdoorbell_pop_batch(&ring, out, 5U) == 5U);
    assert(out[0].seq == 1U && out[4].seq == 5U);
    assert(zdoorbell_count(&ring) == 3U);

    /* Consumer sleeps -> producer reports need_wakeup=1. */
    zdoorbell_set_sleeping(&ring, 1);
    assert(zdoorbell_push(&ring, &extra, &wake) == 0 && wake == 1);
    assert(zdoorbell_pop_batch(&ring, out, 8U) == 4U);
    assert(out[0].seq == 6U && out[3].seq == 99U);
    assert(zdoorbell_count(&ring) == 0U);

    puts("zdoorbell-test: PASS");
    return 0;
}
