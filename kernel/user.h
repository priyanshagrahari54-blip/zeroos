#ifndef ZEROOS_USER_H
#define ZEROOS_USER_H

#include "types.h"

#define ZEROOS_USER_BASE 0x00007f0000000000ULL
#define ZEROOS_USER_CODE_BASE ZEROOS_USER_BASE
#define ZEROOS_USER_DATA_BASE (ZEROOS_USER_BASE + 0x1000ULL)
#define ZEROOS_USER_STACK_PAGE (ZEROOS_USER_BASE + 0x1ff000ULL)
/* The stack grows DOWN from ZEROOS_USER_STACK_TOP. Only the top page is
 * initially committed; non-present user data faults can lazily map pages
 * down to ZEROOS_USER_STACK_FLOOR (a 16-page reservation). The layout keeps
 * the gap from image/bss end (~0x51000) to the stack reservation free. */
#define ZEROOS_USER_STACK_PAGES 16ULL
#define ZEROOS_USER_STACK_FLOOR \
    (ZEROOS_USER_STACK_PAGE - (ZEROOS_USER_STACK_PAGES - 1ULL) * 4096ULL)
#define ZEROOS_USER_STACK_TOP (ZEROOS_USER_BASE + 0x200000ULL - 16ULL)

static inline int zeroos_user_stack_fault_eligible(uint64_t fault,
                                                    uint64_t rsp,
                                                    uint64_t error_code) {
    const uint64_t present=1ULL<<0;
    const uint64_t user=1ULL<<2;
    const uint64_t reserved=1ULL<<3;
    const uint64_t instruction=1ULL<<4;
    uint64_t page=fault&~4095ULL;
    if ((error_code&(present|reserved|instruction)) || !(error_code&user) ||
        page<ZEROOS_USER_STACK_FLOOR || page>ZEROOS_USER_STACK_PAGE ||
        rsp<ZEROOS_USER_STACK_FLOOR || rsp>ZEROOS_USER_STACK_TOP ||
        (fault>=rsp ? fault-rsp : rsp-fault)>
            ZEROOS_USER_STACK_PAGES*4096ULL)
        return 0;
    return 1;
}

/* Dynamic spawn layout (DYNAMIC_LINKING.md section 2): the interpreter and
 * each preloaded library get a fixed 2 MiB slot directly above the stack
 * region, inside the same PML4 slot 254 window.  Slots are disjoint from
 * the main image ([BASE, STACK_PAGE)) and from the stack region
 * [STACK_PAGE - 16 pages, STACK_TOP]; exec_spawn2 rejects any image whose
 * collected range does not fit its slot. */
#define ZEROOS_USER_SLOT_SIZE 0x200000ULL
#define ZEROOS_USER_INTERP_BASE (ZEROOS_USER_BASE + ZEROOS_USER_SLOT_SIZE)
#define ZEROOS_USER_LIB_BASE (ZEROOS_USER_INTERP_BASE + ZEROOS_USER_SLOT_SIZE)

int userspace_system_init(void);
int userspace_start_init(void);
int userspace_service_step(void);
int userspace_debug_validate(void);

struct thread;
int user_thread_enter(struct thread *thread);

#endif
