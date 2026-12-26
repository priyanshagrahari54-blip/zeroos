#include <stdint.h>
#include "deadline.h"

static int failures;

static void expect(int condition) {
    if (!condition)
        ++failures;
}

int main(void) {
    uint64_t deadline=0;

    expect(zeroos_deadline_init(100,5,&deadline)==0);
    expect(deadline==105);
    expect(!zeroos_deadline_expired(100,deadline));
    expect(!zeroos_deadline_expired(104,deadline));
    expect(zeroos_deadline_expired(105,deadline));
    expect(zeroos_deadline_expired(106,deadline));

    /* A valid finite deadline can cross the uint64_t tick wrap. */
    expect(zeroos_deadline_init(0xfffffffffffffffdULL,5,&deadline)==0);
    expect(deadline==2);
    expect(!zeroos_deadline_expired(0xfffffffffffffffeULL,deadline));
    expect(!zeroos_deadline_expired(0,deadline));
    expect(zeroos_deadline_expired(2,deadline));

    /* >= 2^63 is ambiguous under signed half-range arithmetic and rejected. */
    deadline=123;
    expect(zeroos_deadline_init(100,0x8000000000000000ULL,&deadline)!=0);
    expect(deadline==123);
    expect(zeroos_deadline_init(100,0xffffffffffffffffULL,&deadline)!=0);
    expect(deadline==123);

    return failures ? 1 : 0;
}
