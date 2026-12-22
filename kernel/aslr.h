#ifndef ZEROOS_ASLR_H
#define ZEROOS_ASLR_H

#include "types.h"

struct process;

/*
 * ZEROOS kernel-side address-space randomization (Stage 6: ASLR for eligible
 * user processes).
 *
 * kernel/aslr_core.c owns the pure placement arithmetic (region -> page
 * aligned base from one 64-bit entropy draw) and is host-tested. This module
 * owns the policy and the entropy plumbing the kernel needs:
 *
 *   - Two randomization domains, both inside the single 2 MiB user window the
 *     kernel maps at ZEROOS_USER_BASE (PML4 slot 254):
 *
 *       stack: a user stack span (1..ZEROOS_USER_STACK_PAGES pages, growing
 *              down from its top) is placed page-aligned inside the stack
 *              window [ZEROOS_USER_STACK_WINDOW_LOW,
 *              ZEROOS_USER_STACK_WINDOW_HIGH). Slot 0 is the deterministic
 *              top-of-window layout: the top page ends at the window top and
 *              the initial stack pointer is 16 bytes below the span end, so
 *              the single-page placement is ZEROOS_USER_STACK_PAGE /
 *              ZEROOS_USER_STACK_TOP exactly.
 *
 *       image: an ET_DYN (PIE) user image loaded through kernel/elf.c, and the
 *              ET_DYN executable + shared-object pair loaded through
 *              kernel/elf_dynload.c, are biased to a page-aligned base picked
 *              inside the image window [ZEROOS_USER_BASE,
 *              ZEROOS_USER_IMAGE_LIMIT) so the whole image stays below the
 *              unmapped guard gap. Slot 0 is the deterministic base layout
 *              (image at ZEROOS_USER_BASE / ZEROOS_DYN_LOAD_BASE). Static
 *              ET_EXEC images (the synthesised probe images whose link
 *              addresses are baked into their code) keep bias 0: their
 *              segment addresses keep their link-time values.
 *
 *   - Randomness comes from the kernel CSPRNG (random_u64()). The module never
 *     invents entropy: while randomization is not armed the draw is 0, which
 *     the core maps to slot 0 (the deterministic pre-ASLR placement). The
 *     entropy readiness gate in kernel/random.c is the fail-closed backstop.
 *
 *   - Randomization is armed once at boot by aslr_self_test() after
 *     random_init(); failure to arm is fatal to the boot. Each placement
 *     consumes a fresh CSPRNG draw.
 */

/* A planned down-growing user stack span. */
struct zeroos_aslr_stack_plan {
    uint64_t base;   /* page-aligned base of the mapped stack span */
    uint64_t pages;  /* number of mapped pages */
    uint64_t top;    /* initial stack pointer (span end minus top margin) */
};

/* Bytes reserved below the top of a stack span for the initial stack frame;
 * keeps ZEROOS_USER_STACK_TOP (base + span - 16) 16-byte aligned. */
#define ZEROOS_ASLR_STACK_TOP_MARGIN 16ULL

/*
 * Plan a randomized stack span of `pages` pages. Fills *plan on success and
 * returns 0; returns -1 and leaves *plan zeroed when the span does not fit in
 * the stack window or the arguments are invalid (never places outside the
 * window). Consumes one CSPRNG draw when armed; slot 0 otherwise.
 */
int aslr_plan_stack(uint64_t pages, struct zeroos_aslr_stack_plan *plan);

/*
 * Map the planned stack span into `process` (one zeroed user RW, NX page per
 * span page). On failure every page mapped so far is unmapped again and -1
 * is returned. The plan is unchanged.
 */
int aslr_map_stack(struct process *process,
                   const struct zeroos_aslr_stack_plan *plan);

/*
 * Unmap every page of a planned stack span; missing pages are tolerated.
 * Used by launcher failure paths before the image is unloaded.
 */
void aslr_unmap_stack(struct process *process,
                      const struct zeroos_aslr_stack_plan *plan);

/*
 * Choose the page-aligned base of an image window placement: within
 * [`low`, `high`) an image of `span` bytes (page multiple) is placed
 * bottom-up at `low + slot * page`, slot derived from one CSPRNG draw.
 * Returns the chosen base (page aligned, base + span <= high) and writes the
 * slot to *slot_out when non-NULL; returns 0 when the window cannot hold the
 * image (caller must fail closed). Entropy 0 deterministically selects slot 0
 * (the deterministic pre-ASLR base). Counts as one placement on success.
 */
uint64_t aslr_place_image(uint64_t low, uint64_t high, uint64_t span,
                          uint64_t page, uint64_t *slot_out);

/* Boot-time self-test + arm: checks the pure core against its published
 * contract, checks the kernel window constants reproduce the deterministic
 * slot-0 layout, and arms randomization only when the CSPRNG is ready.
 * Returns 0 when armed; -1 (fail closed) when the CSPRNG is not ready or the
 * contract check fails. Called from kernel_main() after random_init(); a
 * failure is fatal. */
int aslr_self_test(void);

/* True once aslr_self_test() armed randomization for this boot. */
int aslr_ready(void);

/* Number of placements made since boot (diagnostic counter; saturating). */
uint64_t aslr_placement_count(void);

#endif /* ZEROOS_ASLR_H */
