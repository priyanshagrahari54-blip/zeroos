/*
 * ZEROOS kernel-side address-space randomization (Stage 6).
 *
 * See kernel/aslr.h for the contract. This module draws entropy from the
 * kernel CSPRNG (random_u64()) and applies the pure placement core
 * (kernel/aslr_core.c) to the two user window domains declared in
 * kernel/user.h. It holds no lock of its own: placement is a bounded
 * arithmetic decision, the CSPRNG serializes its own state, and the placement
 * counter is atomic.
 */
#include "aslr.h"
#include "aslr_core.h"
#include "kstring.h"
#include "memory.h"
#include "process.h"
#include "random.h"
#include "sync.h"
#include "user.h"
#include "vmm.h"

static volatile int aslr_armed;
static struct atomic_u64 aslr_placements;

/*
 * One CSPRNG draw for a placement. Randomization is armed only after
 * random_init() succeeded, so a draw of 0 here means "no entropy": the core
 * maps it to slot 0, the deterministic layout.
 */
static uint64_t aslr_draw(void) {
    if (!aslr_armed || !random_ready())
        return 0;
    return random_u64();
}

int aslr_plan_stack(uint64_t pages, struct zeroos_aslr_stack_plan *plan) {
    struct zeroos_aslr_stack_span span;

    if (!plan) {
        return -1;
    }
    plan->base = 0;
    plan->pages = 0;
    plan->top = 0;
    if (pages == 0)
        return -1;
    if (zeroos_aslr_stack_span_plan(
            ZEROOS_USER_STACK_WINDOW_LOW, ZEROOS_USER_STACK_WINDOW_HIGH,
            VMM_PAGE_SIZE, pages, ZEROOS_ASLR_STACK_TOP_MARGIN, aslr_draw(),
            &span) != 0)
        return -1;
    plan->base = span.base;
    plan->pages = span.pages;
    plan->top = span.top;
    (void)atomic_u64_fetch_add(&aslr_placements, 1);
    return 0;
}

int aslr_map_stack(struct process *process,
                   const struct zeroos_aslr_stack_plan *plan) {
    uint64_t mapped_pages = 0;

    if (!process || !plan || plan->pages == 0 || plan->base == 0)
        return -1;
    for (uint64_t page = 0; page < plan->pages; ++page) {
        void *physical = page_alloc_zero();
        if (!physical)
            goto fail;
        if (process_address_space_map_page(
                process, plan->base + page * VMM_PAGE_SIZE,
                (uint64_t)physical,
                VMM_USER | VMM_WRITABLE | VMM_NO_EXECUTE) != 0) {
            page_free(physical);
            goto fail;
        }
        page_free(physical); /* the mapping owns the reference */
        ++mapped_pages;
    }
    return 0;

fail:
    for (uint64_t page = 0; page < mapped_pages; ++page)
        (void)process_address_space_unmap_page(
            process, plan->base + page * VMM_PAGE_SIZE);
    return -1;
}

void aslr_unmap_stack(struct process *process,
                      const struct zeroos_aslr_stack_plan *plan) {
    if (!process || !plan || plan->pages == 0 || plan->base == 0)
        return;
    for (uint64_t page = 0; page < plan->pages; ++page)
        (void)process_address_space_unmap_page(
            process, plan->base + page * VMM_PAGE_SIZE);
}

uint64_t aslr_place_image(uint64_t low, uint64_t high, uint64_t span,
                          uint64_t page, uint64_t *slot_out) {
    struct zeroos_aslr_region region;
    uint64_t base;

    if (slot_out)
        *slot_out = 0;
    region.low = low;
    region.high = high;
    region.size = span;
    region.page = page;
    base = zeroos_aslr_region_place(&region, aslr_draw(), slot_out);
    if (base != 0)
        (void)atomic_u64_fetch_add(&aslr_placements, 1);
    return base;
}

int aslr_ready(void) {
    return aslr_armed != 0;
}

uint64_t aslr_placement_count(void) {
    return atomic_u64_load(&aslr_placements);
}

/*
 * Boot self-test. Two parts:
 *   1. the pure placement core passes its published contract;
 *   2. the kernel window constants really produce the deterministic slot-0
 *      layouts the launchers were written against: a one-page stack span at
 *      ZEROOS_USER_STACK_PAGE with initial stack pointer ZEROOS_USER_STACK_TOP,
 *      the full ZEROOS_USER_STACK_PAGES span ending at the window top, and an
 *      image window whose slot-0 base is ZEROOS_USER_BASE.
 * The module arms only when the CSPRNG is ready, so a boot without entropy
 * fails closed here as well as at the entropy gate.
 */
int aslr_self_test(void) {
    struct zeroos_aslr_stack_span one_page;
    struct zeroos_aslr_stack_span full_span;
    struct zeroos_aslr_region image;
    uint64_t base;

    aslr_armed = 0;
    atomic_u64_init(&aslr_placements, 0);
    if (zeroos_aslr_core_self_test() != 0)
        return -1;
    if (ZEROOS_USER_STACK_WINDOW_LOW >= ZEROOS_USER_STACK_WINDOW_HIGH ||
        ZEROOS_USER_IMAGE_LIMIT > ZEROOS_USER_STACK_WINDOW_LOW ||
        (ZEROOS_USER_STACK_WINDOW_LOW & (VMM_PAGE_SIZE - 1ULL)) != 0 ||
        (ZEROOS_USER_STACK_WINDOW_HIGH & (VMM_PAGE_SIZE - 1ULL)) != 0 ||
        (ZEROOS_USER_IMAGE_LIMIT & (VMM_PAGE_SIZE - 1ULL)) != 0 ||
        ZEROOS_USER_IMAGE_LIMIT <= ZEROOS_USER_BASE)
        return -1;
    if (zeroos_aslr_stack_span_plan(
            ZEROOS_USER_STACK_WINDOW_LOW, ZEROOS_USER_STACK_WINDOW_HIGH,
            VMM_PAGE_SIZE, 1, ZEROOS_ASLR_STACK_TOP_MARGIN, 0,
            &one_page) != 0 ||
        one_page.base != ZEROOS_USER_STACK_PAGE ||
        one_page.top != ZEROOS_USER_STACK_TOP || one_page.pages != 1)
        return -1;
    if (zeroos_aslr_stack_span_plan(
            ZEROOS_USER_STACK_WINDOW_LOW, ZEROOS_USER_STACK_WINDOW_HIGH,
            VMM_PAGE_SIZE, ZEROOS_USER_STACK_PAGES,
            ZEROOS_ASLR_STACK_TOP_MARGIN, 0, &full_span) != 0 ||
        full_span.top != ZEROOS_USER_STACK_TOP ||
        full_span.pages != ZEROOS_USER_STACK_PAGES ||
        full_span.base + full_span.pages * VMM_PAGE_SIZE !=
            ZEROOS_USER_STACK_WINDOW_HIGH)
        return -1;
    image.low = ZEROOS_USER_BASE;
    image.high = ZEROOS_USER_IMAGE_LIMIT;
    image.size = VMM_PAGE_SIZE;
    image.page = VMM_PAGE_SIZE;
    base = zeroos_aslr_region_place(&image, 0, 0);
    if (base != ZEROOS_USER_BASE)
        return -1;
    if (!random_ready())
        return -1;
    aslr_armed = 1;
    return 0;
}
