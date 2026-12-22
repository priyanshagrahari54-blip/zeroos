#ifndef ZEROOS_USER_H
#define ZEROOS_USER_H

#include "types.h"

#define ZEROOS_USER_BASE 0x00007f0000000000ULL
#define ZEROOS_USER_CODE_BASE ZEROOS_USER_BASE
#define ZEROOS_USER_DATA_BASE (ZEROOS_USER_BASE + 0x1000ULL)
/* Deterministic top-page layout of the user window: the slot-0 placement of
 * a one-page stack span under kernel/aslr.c. Launchers use aslr_map_stack()
 * (zeroos_aslr_stack_plan) instead of mapping this page directly. */
#define ZEROOS_USER_STACK_PAGE (ZEROOS_USER_BASE + 0x1ff000ULL)
/* Consecutive stack pages mapped below ZEROOS_USER_STACK_PAGE; the stack
 * grows DOWN from ZEROOS_USER_STACK_TOP.  One page is enough for tiny
 * probes, but the session shell reserves >17 KiB of frame space in a
 * single function, so its launcher maps ZEROOS_USER_STACK_PAGES (64 KiB). */
#define ZEROOS_USER_STACK_PAGES 16ULL
#define ZEROOS_USER_STACK_TOP (ZEROOS_USER_BASE + 0x200000ULL - 16ULL)

/*
 * ASLR layout split (Stage 6; placement policy in kernel/aslr.c):
 *
 *   [ZEROOS_USER_BASE, ZEROOS_USER_IMAGE_LIMIT)
 *       user images. Fixed-address ET_EXEC images (probe images whose code
 *       embeds absolute link-time addresses) live from the bottom at their
 *       link addresses. An ET_DYN image loaded through kernel/elf.c, and the
 *       ET_DYN object pair loaded through kernel/elf_dynload.c, are biased
 *       to a page-aligned base picked inside this region on every load, so
 *       the whole image stays below the image limit.
 *   [ZEROOS_USER_IMAGE_LIMIT, ZEROOS_USER_STACK_WINDOW_LOW)
 *       unmapped guard gap: no image and no stack span may be mapped here,
 *       so a stack overflow off the bottom of a span hits a fault page.
 *   [ZEROOS_USER_STACK_WINDOW_LOW, ZEROOS_USER_STACK_WINDOW_HIGH)
 *       the user stack window. Every user process stack span (one or more
 *       mapped pages, growing down from its top) is placed page-aligned
 *       somewhere inside this region by aslr_map_stack(). ZEROOS_USER_STACK_PAGE
 *       and ZEROOS_USER_STACK_TOP remain the deterministic single-page layout
 *       used when no entropy is available (entropy 0 selects slot 0).
 */
#define ZEROOS_USER_IMAGE_LIMIT (ZEROOS_USER_BASE + 0x1b0000ULL)
#define ZEROOS_USER_STACK_WINDOW_LOW (ZEROOS_USER_BASE + 0x1c0000ULL)
#define ZEROOS_USER_STACK_WINDOW_HIGH (ZEROOS_USER_BASE + 0x200000ULL)

int userspace_system_init(void);
int userspace_start_init(void);
int userspace_service_step(void);
int userspace_debug_validate(void);

struct thread;
int user_thread_enter(struct thread *thread);

#endif
