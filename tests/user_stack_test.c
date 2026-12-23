#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "user.h"

#define PF_USER (1ULL<<2)
#define PF_PRESENT (1ULL<<0)
#define PF_RESERVED (1ULL<<3)
#define PF_INSTRUCTION (1ULL<<4)

int main(void) {
    const uint64_t floor=ZEROOS_USER_STACK_FLOOR;
    const uint64_t top=ZEROOS_USER_STACK_TOP;
    unsigned checks=0;
#define CHECK(expr) do { assert(expr); ++checks; } while (0)

    CHECK(zeroos_user_stack_fault_eligible(floor, floor+16, PF_USER));
    CHECK(zeroos_user_stack_fault_eligible(floor+4095, floor+4096,
                                            PF_USER));
    CHECK(zeroos_user_stack_fault_eligible(floor+0x1000, floor+0xff0,
                                            PF_USER));
    CHECK(zeroos_user_stack_fault_eligible(ZEROOS_USER_STACK_PAGE,
                                            top, PF_USER));
    CHECK(!zeroos_user_stack_fault_eligible(floor-1, floor+16, PF_USER));
    CHECK(!zeroos_user_stack_fault_eligible(ZEROOS_USER_STACK_PAGE+4096,
                                             top, PF_USER));
    CHECK(!zeroos_user_stack_fault_eligible(floor, floor-1, PF_USER));
    CHECK(zeroos_user_stack_fault_eligible(floor+16, floor+16, PF_USER));
    CHECK(!zeroos_user_stack_fault_eligible(floor, floor+16, 0));
    CHECK(!zeroos_user_stack_fault_eligible(floor, floor+16,
                                             PF_USER|PF_PRESENT));
    CHECK(!zeroos_user_stack_fault_eligible(floor, floor+16,
                                             PF_USER|PF_RESERVED));
    CHECK(!zeroos_user_stack_fault_eligible(floor, floor+16,
                                             PF_USER|PF_INSTRUCTION));
    CHECK(!zeroos_user_stack_fault_eligible(floor, top+1, PF_USER));
    CHECK(ZEROOS_USER_STACK_PAGE-floor==
          (ZEROOS_USER_STACK_PAGES-1ULL)*4096ULL);

    printf("user_stack_test: %u checks passed\n",checks);
    return 0;
}
