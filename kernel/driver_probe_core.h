#ifndef ZEROOS_DRIVER_PROBE_CORE_H
#define ZEROOS_DRIVER_PROBE_CORE_H

#include "types.h"

/*
 * Pure verdict helpers for the driver failure-isolation guest probe
 * (ZEROOS_TEST_DRIVER_ISOLATION in kernel/driver_probe.c).
 *
 * The probe runs a simulated serving driver in its own kernel task
 * under a supervisor. Fault injection makes the worker stop serving;
 * the supervisor must detect the stalled heartbeat, isolate the
 * driver instance through driver_core (FAILED + cleanup releasing
 * every acquired resource), restart a fresh serving instance, and
 * prove an unrelated witness task kept advancing throughout. The
 * arithmetic for those judgements lives here so it is host-testable;
 * no state and no I/O.
 */

/* Heartbeat gap (PIT ticks at 100 Hz) beyond which a serving driver
 * is declared stalled. The worker beats every 2 ticks, so 200 ticks
 * (2 s) of silence is unambiguous, and the longer window also gives
 * the low-priority witness task room to be scheduled. */
#define DRIVER_PROBE_STALL_TICKS 200ULL

/* Minimum witness-task beats that must land inside the fault window
 * (injection -> isolation) for the witness to count as unaffected.
 * The witness sleeps 1 tick per beat but shares the machine with the
 * busy session tasks, so its observed advance over a 200-tick window
 * is in the low tens; 8 proves liveness with margin while a stalled
 * or starved-out witness sits at 0. */
#define DRIVER_PROBE_MIN_WITNESS_ADVANCE 8U

/* 1 when the heartbeat last advanced at `last_tick` and the gap to
 * `now_tick` exceeds DRIVER_PROBE_STALL_TICKS. */
int driver_probe_heartbeat_stalled(uint64_t last_tick, uint64_t now_tick);

/* Wrap-safe delta between two 32-bit beat counters. */
uint32_t driver_probe_advance(uint32_t start_seq, uint32_t now_seq);

/* 1 when the witness advanced at least the minimum amount. */
int driver_probe_witness_ok(uint32_t advanced);

/* Overall verdict: isolation, restart and witness progress must all
 * hold. Any zero argument fails the probe. */
int driver_probe_verdict(int isolated, int restarted, int witness_ok);

#endif
