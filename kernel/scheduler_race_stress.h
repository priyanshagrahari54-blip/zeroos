#ifndef ZEROOS_SCHEDULER_RACE_STRESS_H
#define ZEROOS_SCHEDULER_RACE_STRESS_H

#include "types.h"

#ifdef ZEROOS_TEST_SCHEDULER_RACE_STRESS
#define ZEROOS_STAGE1_RACE_ITERATIONS 10000ULL
int scheduler_race_stress_run(void);
#endif

#endif
