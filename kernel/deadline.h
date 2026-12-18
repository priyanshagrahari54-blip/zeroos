#ifndef ZEROOS_DEADLINE_H
#define ZEROOS_DEADLINE_H

#include "types.h"

/* Timeouts are bounded to a signed half-range so unsigned subtraction is
 * unambiguous across uint64_t tick wrap. A zero timeout is handled by the
 * caller as an infinite wait and need not arm a deadline. */
#define ZEROOS_DEADLINE_MAX_DELTA 0x7fffffffffffffffULL

static inline int zeroos_deadline_init(uint64_t now, uint64_t timeout,
                                       uint64_t *deadline_out) {
    if (!deadline_out || timeout > ZEROOS_DEADLINE_MAX_DELTA)
        return -1;
    *deadline_out = now + timeout;
    return 0;
}

static inline int zeroos_deadline_expired(uint64_t now, uint64_t deadline) {
    uint64_t remaining = deadline - now;
    return remaining == 0 || remaining > ZEROOS_DEADLINE_MAX_DELTA;
}

#endif
