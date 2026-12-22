#ifndef ZEROOS_ASLR_CORE_H
#define ZEROOS_ASLR_CORE_H

#include "types.h"

/*
 * ZEROOS address-space randomization core (Stage 6, memory/execution
 * hardening: ASLR for eligible user processes).
 *
 * This is the pure, host-testable half of the ASLR contract. It never maps
 * memory, touches a page table, or calls the entropy module. Every result is
 * a page-aligned placement decision that the kernel side (kernel/aslr.c and
 * the loaders) applies:
 *
 *   - the base page and initial stack pointer of a user thread's mapped stack
 *     span inside the stack window at the top of the 2 MiB user window
 *     (slot 0 is the deterministic pre-ASLR top-of-window layout);
 *   - the load-time slide of an ET_DYN (PIE) user image and of the dynamic
 *     loader's object pair inside the image window at the bottom of the user
 *     window (slot 0 is the deterministic pre-ASLR base layout).
 *
 * Fail-closed rule: the core never invents randomness. A caller passes a
 * 64-bit entropy draw obtained from the kernel CSPRNG; a draw of 0 selects
 * the deterministic base placement (slot 0), so a boot without entropy still
 * places every image and stack exactly as before and the entropy readiness
 * gate in kernel/random.c is the one that refuses to boot.
 *
 * Placement rule: within a region [`low`, `high`), an object of `size` bytes
 * is placed page-aligned at `low + slot * page` (bottom-up, for images) or
 * `high - size - slot * page` (top-down, for a stack span that ends at the
 * top of the window in slot 0) for the slot derived from the entropy draw.
 * Any configuration that cannot place the object fails closed (no slots)
 * rather than producing an address outside the region.
 */

struct zeroos_aslr_region {
    uint64_t low;   /* lowest legal object base (inclusive, page aligned) */
    uint64_t high;  /* exclusive upper bound the whole object must stay under */
    uint64_t size;  /* object size in bytes */
    uint64_t page;  /* placement granularity: power of two >= 4096 */
};

/* A planned down-growing user stack span. */
struct zeroos_aslr_stack_span {
    uint64_t base;   /* page-aligned base of the mapped span */
    uint64_t top;    /* initial stack pointer (base + pages*page - margin) */
    uint64_t pages;  /* number of mapped pages */
};

/* Number of legal page-aligned placements for `region`. Returns 0 and sets
 * *slots_out (>= 1) on success; returns -1 for a NULL argument or an
 * inconsistent region (misaligned low, non-power-of-two page, size does not
 * fit under high) and leaves *slots_out at 0. */
int zeroos_aslr_region_slots(const struct zeroos_aslr_region *region,
                             uint64_t *slots_out);

/* Place the object described by `region` using `entropy`. Returns the chosen
 * page-aligned base (>= low, with base + size <= high) and writes the chosen
 * slot to *slot_out when non-NULL. Returns 0 when the region has no legal
 * placement (the caller must treat 0 as "no placement", never as an address).
 * Entropy 0 deterministically selects slot 0. */
uint64_t zeroos_aslr_region_place(const struct zeroos_aslr_region *region,
                                  uint64_t entropy, uint64_t *slot_out);

/* Top-down counterpart for spans anchored at the top of the window: slot 0 is
 * the highest legal base (high - size) and higher slots slide the object
 * down one page at a time. Requires a page-aligned `high` and a page-multiple
 * `size`; returns 0 when either is not true or the region has no placement.
 * Entropy 0 deterministically selects slot 0. */
uint64_t zeroos_aslr_region_place_high(const struct zeroos_aslr_region *region,
                                       uint64_t entropy, uint64_t *slot_out);

/* Plan a down-growing stack span of `pages` pages placed inside the stack
 * window [`low`, `high`) with `page` placement granularity. Slot 0 is the
 * deterministic layout whose top page ends at `high`: base = high -
 * pages*page, and the initial stack pointer is `top_margin` bytes below the
 * end of the span. Returns 0 and fills *span_out; returns -1 (leaving it
 * zeroed) when the arguments are inconsistent, the span does not fit, or the
 * window admits no placement. Entropy 0 selects slot 0. */
int zeroos_aslr_stack_span_plan(uint64_t low, uint64_t high, uint64_t page,
                                uint64_t pages, uint64_t top_margin,
                                uint64_t entropy,
                                struct zeroos_aslr_stack_span *span_out);

/* Deterministic self-test of the placement core against its published
 * properties. Safe on any machine; returns 0 on success. */
int zeroos_aslr_core_self_test(void);

#endif /* ZEROOS_ASLR_CORE_H */
