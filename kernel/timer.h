#ifndef ZEROOS_TIMER_H
#define ZEROOS_TIMER_H
#include "types.h"

typedef void (*timer_tick_hook_t)(void);

void timer_init(void);
void timer_tick(void);
uint64_t timer_ticks(void);
uint32_t timer_frequency_hz(void);
uint64_t timer_monotonic_ns(void);
uint64_t timer_wallclock_unix_seconds(void);
const char *timer_clocksource(void);
int timer_register_tick_hook(timer_tick_hook_t hook);

#ifdef ZEROOS_TEST_SCHEDULER_RACE_STRESS
/* Certification-only control for a deterministic modular-deadline wrap test. */
void timer_test_set_ticks(uint64_t value);
#endif

#endif
