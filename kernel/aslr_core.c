/*
 * ZEROOS address-space randomization core (pure, host-testable).
 *
 * Placement arithmetic for the two user ASLR domains:
 *   - an ET_DYN (PIE) image base inside the fixed image window;
 *   - a user thread's mapped stack span inside the fixed stack window.
 *
 * Both domains are placed from the same rule: within [low, high) an object of
 * `size` bytes is page aligned and slides by slot * page, where the slot is
 * derived from one entropy draw. Images are placed bottom-up (slot 0 at
 * `low`); stack spans are placed top-down (slot 0 ending at `high`, which is
 * the deterministic pre-ASLR layout). Everything is bounded integer
 * arithmetic, so the whole policy is exercised on the host without a kernel.
 */
#include "aslr_core.h"

static int aslr_power_of_two(uint64_t value) {
    return value != 0 && (value & (value - 1ULL)) == 0;
}

static uint64_t aslr_slot_from_entropy(uint64_t entropy, uint64_t slots) {
    if (entropy == 0)
        return 0;
    /* Shifting the mix right by 32 keeps the low-order entropy bits (the
     * CSPRNG stream is uniform), then the modulo maps onto the slots. The
     * modulo bias is at most one slot out of a power-of-two-ish count and
     * is not security relevant: the placement is not a secret key. */
    uint64_t mixed = entropy ^ (entropy >> 32);
    mixed *= 0x9e3779b97f4a7c15ULL;
    mixed ^= mixed >> 29;
    return mixed % slots;
}

int zeroos_aslr_region_slots(const struct zeroos_aslr_region *region,
                             uint64_t *slots_out) {
    uint64_t slots;
    uint64_t fit;

    if (!region || !slots_out)
        return -1;
    *slots_out = 0;
    if (!aslr_power_of_two(region->page) || region->page < 4096ULL)
        return -1;
    if (region->size == 0 || region->low >= region->high)
        return -1;
    if ((region->low & (region->page - 1ULL)) != 0)
        return -1;
    if (region->size > region->high - region->low)
        return -1;
    /* The first byte past the object must lie strictly below `high`, and the
     * base itself must be reachable by a whole number of pages. */
    fit = (region->high - region->low) - region->size;
    slots = fit / region->page + 1ULL;
    if (slots == 0)
        return -1;
    *slots_out = slots;
    return 0;
}

uint64_t zeroos_aslr_region_place(const struct zeroos_aslr_region *region,
                                  uint64_t entropy, uint64_t *slot_out) {
    uint64_t slots = 0;
    uint64_t slot;

    if (slot_out)
        *slot_out = 0;
    if (zeroos_aslr_region_slots(region, &slots) != 0)
        return 0;
    slot = aslr_slot_from_entropy(entropy, slots);
    if (slot_out)
        *slot_out = slot;
    return region->low + slot * region->page;
}

uint64_t zeroos_aslr_region_place_high(const struct zeroos_aslr_region *region,
                                       uint64_t entropy, uint64_t *slot_out) {
    uint64_t slots = 0;
    uint64_t slot;

    if (slot_out)
        *slot_out = 0;
    if (zeroos_aslr_region_slots(region, &slots) != 0)
        return 0;
    /* A span anchored at the top of the window slides down from `high`, so
     * both the window top and the span length must be whole pages. */
    if ((region->high & (region->page - 1ULL)) != 0 ||
        (region->size & (region->page - 1ULL)) != 0)
        return 0;
    slot = aslr_slot_from_entropy(entropy, slots);
    if (slot_out)
        *slot_out = slot;
    return region->high - region->size - slot * region->page;
}

int zeroos_aslr_stack_span_plan(uint64_t low, uint64_t high, uint64_t page,
                                uint64_t pages, uint64_t top_margin,
                                uint64_t entropy,
                                struct zeroos_aslr_stack_span *span_out) {
    struct zeroos_aslr_region region;
    uint64_t base;
    uint64_t span;

    if (!span_out)
        return -1;
    span_out->base = 0;
    span_out->top = 0;
    span_out->pages = 0;
    if (pages == 0 || !aslr_power_of_two(page) || page < 4096ULL)
        return -1;
    if (pages > (~0ULL) / page)
        return -1;
    span = pages * page;
    if (span > high || low > high - span)
        return -1;
    if (top_margin >= span || (top_margin & 0xfULL) != 0)
        return -1;
    region.low = low;
    region.high = high;
    region.size = span;
    region.page = page;
    base = zeroos_aslr_region_place_high(&region, entropy, 0);
    if (base == 0)
        return -1;
    span_out->base = base;
    span_out->pages = pages;
    span_out->top = base + span - top_margin;
    return 0;
}

int zeroos_aslr_core_self_test(void) {
    struct zeroos_aslr_region image;
    struct zeroos_aslr_stack_span stack;
    uint64_t slots = 0;
    uint64_t slot = ~0ULL;
    uint64_t base;
    uint64_t seen[64];
    uint64_t distinct = 0;

    /* Inconsistent regions fail closed and place nothing. */
    if (zeroos_aslr_region_slots(0, &slots) != -1 || slots != 0)
        return -1;
    image.low = 0x1000;
    image.high = 0x1000;
    image.size = 0x1000;
    image.page = 4096;
    if (zeroos_aslr_region_slots(&image, &slots) != -1)
        return -1;
    image.high = 0x2000;
    image.size = 0x1001; /* does not fit: low + size > high */
    if (zeroos_aslr_region_slots(&image, &slots) != -1)
        return -1;
    image.size = 0x1000;
    image.page = 3000; /* not a power of two */
    if (zeroos_aslr_region_slots(&image, &slots) != -1)
        return -1;
    if (zeroos_aslr_region_place(&image, 0x1234, &slot) != 0 || slot != 0)
        return -1;

    /* A normal image window: 0x0000 .. 0x10000 with a 0x2000 object has
     * (0x10000 - 0x2000) / 0x1000 + 1 = 15 legal slots. */
    image.low = 0x0000;
    image.high = 0x10000;
    image.size = 0x2000;
    image.page = 0x1000;
    if (zeroos_aslr_region_slots(&image, &slots) != 0 || slots != 15)
        return -1;

    /* Entropy 0 is the deterministic base slot 0. */
    base = zeroos_aslr_region_place(&image, 0, &slot);
    if (base != image.low || slot != 0)
        return -1;

    /* Every draw lands on a page-aligned base that keeps the whole object
     * inside the window, and the slot written matches the returned base. */
    for (uint64_t draw = 1; draw <= 1024ULL; ++draw) {
        uint64_t placed = zeroos_aslr_region_place(
            &image, draw * 0x9e3779b97f4a7c15ULL, &slot);
        if (placed < image.low || placed >= image.high)
            return -1;
        if ((placed & (image.page - 1ULL)) != 0)
            return -1;
        if (placed + image.size > image.high)
            return -1;
        if (placed != image.low + slot * image.page)
            return -1;
    }

    /* Same entropy -> same placement (determinism). */
    if (zeroos_aslr_region_place(&image, 0xfeedfacecafebeefULL, 0) !=
        zeroos_aslr_region_place(&image, 0xfeedfacecafebeefULL, 0))
        return -1;

    /* Distinct draws reach more than one slot (the placement actually
     * varies rather than collapsing to the base). */
    for (uint64_t draw = 1; draw <= 64ULL; ++draw) {
        uint64_t placed = zeroos_aslr_region_place(&image, draw, 0);
        int duplicate = 0;
        for (uint64_t i = 0; i < distinct; ++i)
            if (seen[i] == placed)
                duplicate = 1;
        if (!duplicate && distinct < 64ULL)
            seen[distinct++] = placed;
    }
    if (distinct < 2)
        return -1;

    /* Top-down placement: slot 0 is the highest legal base. */
    if (zeroos_aslr_region_place_high(&image, 0, &slot) !=
            image.high - image.size || slot != 0)
        return -1;
    for (uint64_t draw = 0; draw < 256ULL; ++draw) {
        uint64_t placed = zeroos_aslr_region_place_high(&image, draw, &slot);
        if (placed < image.low || placed + image.size > image.high)
            return -1;
        if ((placed & (image.page - 1ULL)) != 0)
            return -1;
        if (placed != image.high - image.size - slot * image.page)
            return -1;
    }
    image.high = 0x10001; /* top-anchored placement needs a page-aligned top */
    if (zeroos_aslr_region_place_high(&image, 0, 0) != 0)
        return -1;

    /* Stack span: slot 0 ends at the top of the window and the initial stack
     * pointer sits `top_margin` below the end of the span. */
    if (zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 1, 16, 0,
                                    &stack) != 0 ||
        stack.base != 0x1ff000 || stack.top != 0x1ffff0 || stack.pages != 1)
        return -1;
    if (zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 16, 16, 0,
                                    &stack) != 0 ||
        stack.base != 0x1f0000 || stack.top != 0x1ffff0 || stack.pages != 16)
        return -1;
    for (uint64_t draw = 0; draw < 256ULL; ++draw) {
        uint64_t entropy = draw * 0x9e3779b97f4a7c15ULL;
        if (zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 16, 16,
                                        entropy, &stack) != 0)
            return -1;
        if (stack.base < 0x1c0000 || stack.base + 0x10000 > 0x200000)
            return -1;
        if ((stack.base & 0xfffULL) != 0)
            return -1;
        if (stack.top != stack.base + 0x10000 - 16)
            return -1;
    }
    /* Span does not fit / bad arguments fail closed with a zeroed result. */
    if (zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 65, 16, 0,
                                    &stack) != -1 ||
        stack.base != 0 || stack.top != 0 || stack.pages != 0)
        return -1;
    if (zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 0, 16, 0,
                                    &stack) != -1)
        return -1;
    if (zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 1, 4096, 0,
                                    &stack) != -1)
        return -1;
    if (zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 1, 16, 0,
                                    0) != -1)
        return -1;

    return 0;
}
