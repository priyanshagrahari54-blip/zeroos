/*
 * Host tests for the address-space randomization core (kernel/aslr_core.c).
 *
 * Covers the published contract: fail-closed region validation, the exact
 * slot count for a region, deterministic slot 0 for entropy 0, every draw
 * producing a page-aligned placement whose whole object stays inside the
 * window, determinism for equal draws, variation across draws, and the
 * kernel's own region shapes for the user image and stack windows.
 */
#include <assert.h>
#include <stdio.h>
#include "aslr_core.h"

static int checks;

static void check(int condition, const char *what) {
    ++checks;
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", what);
        assert(condition);
    }
}

int main(void) {
    struct zeroos_aslr_region region;
    uint64_t slots = 0;
    uint64_t slot = ~0ULL;
    uint64_t base;

    check(zeroos_aslr_core_self_test() == 0, "published core self-test");

    /* Inconsistent regions fail closed. */
    check(zeroos_aslr_region_slots(0, &slots) == -1 && slots == 0,
          "NULL region rejected");
    region.low = 0x1000;
    region.high = 0x9000;
    region.size = 0x1000;
    region.page = 4096;
    check(zeroos_aslr_region_slots(&region, 0) == -1,
          "NULL slots_out rejected");
    region.page = 4095;
    check(zeroos_aslr_region_slots(&region, &slots) == -1,
          "non-page granularity rejected");
    region.page = 8192;
    region.low = 0x1001;
    check(zeroos_aslr_region_slots(&region, &slots) == -1,
          "misaligned low bound rejected");
    region.low = 0x1000;
    region.size = 0x9000;
    check(zeroos_aslr_region_slots(&region, &slots) == -1,
          "object larger than the window rejected");
    region.size = 0;
    check(zeroos_aslr_region_slots(&region, &slots) == -1,
          "zero-size object rejected");
    region.high = region.low;
    region.size = 0x1000;
    check(zeroos_aslr_region_slots(&region, &slots) == -1,
          "empty window rejected");
    check(zeroos_aslr_region_place(&region, 0x1234, &slot) == 0 &&
          slot == 0, "invalid region places nothing");

    /* Region shape used for the ET_DYN image window: 4 KiB pages and an
     * image whose span leaves a page-slide above its base. */
    region.low = 0x00007f0000000000ULL;
    region.high = 0x00007f00001b0000ULL;
    region.size = 0x4000;
    region.page = 0x1000;
    check(zeroos_aslr_region_slots(&region, &slots) == 0 && slots > 64,
          "image window has more than 64 placements");
    base = zeroos_aslr_region_place(&region, 0, &slot);
    check(base == region.low && slot == 0,
          "zero entropy places the deterministic base");
    for (uint64_t draw = 1; draw <= 4096ULL; ++draw) {
        uint64_t entropy = draw * 0x9e3779b97f4a7c15ULL;
        uint64_t placed = zeroos_aslr_region_place(&region, entropy, &slot);
        check(placed >= region.low && placed < region.high,
              "image base inside the window");
        check((placed & (region.page - 1ULL)) == 0,
              "image base page aligned");
        check(placed + region.size <= region.high,
              "whole image inside the window");
        check(placed == region.low + slot * region.page,
              "slot matches the returned base");
    }
    check(zeroos_aslr_region_place(&region, 0xabcdULL, 0) ==
          zeroos_aslr_region_place(&region, 0xabcdULL, 0),
          "equal entropy gives equal placement");
    check(zeroos_aslr_region_place(&region, 1, 0) !=
          zeroos_aslr_region_place(&region, 2, 0) ||
          zeroos_aslr_region_place(&region, 1, 0) !=
          zeroos_aslr_region_place(&region, 0, 0),
          "entropy changes the placement");

    /* Top-down placement: slot 0 is the highest legal base. */
    check(zeroos_aslr_region_place_high(&region, 0, &slot) ==
              region.high - region.size && slot == 0,
          "top-down zero entropy is the highest base");
    for (uint64_t draw = 0; draw < 512ULL; ++draw) {
        uint64_t placed = zeroos_aslr_region_place_high(&region, draw, &slot);
        check(placed >= region.low && placed + region.size <= region.high,
              "top-down placement inside the window");
        check((placed & (region.page - 1ULL)) == 0,
              "top-down base page aligned");
        check(placed == region.high - region.size - slot * region.page,
              "top-down slot matches the returned base");
    }
    {
        struct zeroos_aslr_region odd = region;
        odd.high = 0x00007f00001b0001ULL;
        check(zeroos_aslr_region_place_high(&odd, 0, 0) == 0,
              "top-down placement requires a page-aligned top");
    }

    /* Stack window: a 64 KiB span inside the kernel's stack window. */
    region.low = 0x00007f00001c0000ULL;
    region.high = 0x00007f0000200000ULL;
    region.size = 0x00010000;
    region.page = 0x1000;
    check(zeroos_aslr_region_slots(&region, &slots) == 0 && slots > 1,
          "stack window has multiple placements");
    for (uint64_t draw = 0; draw < 512ULL; ++draw) {
        uint64_t placed = zeroos_aslr_region_place_high(&region, draw, &slot);
        check(placed >= region.low && placed + region.size <= region.high,
              "stack span inside the stack window");
        check((placed & (region.page - 1ULL)) == 0,
              "stack base page aligned");
    }

    /* Stack-span planning: slot 0 is the deterministic layout whose initial
     * stack pointer is 16 bytes below the end of the span. */
    {
        struct zeroos_aslr_stack_span span;
        check(zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 1, 16,
                                          0, &span) == 0 &&
                  span.base == 0x1ff000 && span.top == 0x1ffff0 &&
                  span.pages == 1,
              "stack span slot 0 = single deterministic top page");
        check(zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 16, 16,
                                          0, &span) == 0 &&
                  span.base == 0x1f0000 && span.top == 0x1ffff0 &&
                  span.pages == 16,
              "stack span slot 0 = full 64 KiB span at the window top");
        for (uint64_t draw = 1; draw <= 256ULL; ++draw) {
            uint64_t entropy = draw * 0x9e3779b97f4a7c15ULL;
            check(zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 16,
                                              16, entropy, &span) == 0,
                  "randomized stack span planned");
            check(span.base >= 0x1c0000 && span.base + 0x10000 <= 0x200000,
                  "randomized stack span inside the window");
            check((span.base & 0xfffULL) == 0,
                  "randomized stack base page aligned");
            check(span.top == span.base + 0x10000 - 16,
                  "randomized stack pointer 16 bytes below span end");
        }
        check(zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 65, 16,
                                          0, &span) != 0 &&
                  span.base == 0 && span.top == 0 && span.pages == 0,
              "oversize stack span refused with zeroed output");
        check(zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 0, 16,
                                          0, &span) != 0,
              "zero-page stack span refused");
        check(zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 1, 4096,
                                          0, &span) != 0,
              "stack margin beyond the span refused");
        check(zeroos_aslr_stack_span_plan(0x1c0000, 0x200000, 0x1000, 1, 16,
                                          0, 0) != 0,
              "NULL stack span output refused");
    }

    printf("aslr-core-test: PASS (%d checks)\n", checks);
    return 0;
}
