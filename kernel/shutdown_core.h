#ifndef ZEROOS_SHUTDOWN_CORE_H
#define ZEROOS_SHUTDOWN_CORE_H

/*
 * Pure reboot/shutdown active-work core (gap-closure section AF).
 *
 * A platform power transition (power-off or reboot) is only safe once every
 * class of in-flight work has been quiesced in the fixed phase order of
 * kernel/access_core.h. This module models the four classes of active work a
 * transition can interrupt and the phase that must retire each one:
 *
 *   I/O   - queued/in-flight block requests      -> FLUSH_STORAGE
 *   IPC   - queued IPC messages / live handles   -> REVOKE_CAPS
 *   AI    - planned/executing AI actions         -> REVOKE_CAPS
 *   GPU   - in-flight scanout presents           -> STOP_DISPLAY
 *
 * Once a transition begins, new work in every class is refused (the kernel's
 * own flush I/O is explicitly internal and still admitted); each class is
 * then drained/abandoned at its quiesce phase, in order. The core is pure and
 * deterministic so "reboot during active I/O/IPC/AI/GPU" is host-testable.
 */

#include "types.h"
#include "access_core.h"

enum zeroos_activity_kind {
    ZEROOS_ACTIVITY_IO = 0,
    ZEROOS_ACTIVITY_IPC = 1,
    ZEROOS_ACTIVITY_AI = 2,
    ZEROOS_ACTIVITY_GPU = 3,
    ZEROOS_ACTIVITY_COUNT = 4
};

struct zeroos_shutdown_activity {
    uint32_t outstanding[ZEROOS_ACTIVITY_COUNT];
    uint32_t abandoned[ZEROOS_ACTIVITY_COUNT];
    uint32_t completed[ZEROOS_ACTIVITY_COUNT];
    uint8_t quiesced[ZEROOS_ACTIVITY_COUNT];
    uint8_t refused;                /* 1 once the transition began */
};

void zeroos_shutdown_activity_init(struct zeroos_shutdown_activity *activity);

/* The fixed phase that retires a class of work; never reordered. */
uint32_t zeroos_shutdown_activity_phase(uint32_t kind);

/* Stable name of an activity class ("io", "ipc", "ai", "gpu", "unknown"). */
const char *zeroos_shutdown_activity_name(uint32_t kind);

/* Start one unit of work of `kind`. Returns 0 when admitted (outstanding is
 * incremented), -1 when the class is invalid or refused: after the transition
 * began, only internal work (the kernel's own flush I/O) is admitted. */
int zeroos_shutdown_activity_begin(struct zeroos_shutdown_activity *activity,
                                   uint32_t kind, int internal);

/* Finish one previously begun unit of work. Returns 0, or -1 when the class
 * is invalid or nothing of that class is outstanding. */
int zeroos_shutdown_activity_finish(struct zeroos_shutdown_activity *activity,
                                    uint32_t kind);

/* Begin the transition: refuse all new external work in every class. */
void zeroos_shutdown_activity_refuse(struct zeroos_shutdown_activity *activity);

/* 1 while the class may still admit new external work. */
int zeroos_shutdown_activity_accepting(
    const struct zeroos_shutdown_activity *activity, uint32_t kind);

/* Run the quiesce step for `phase`: the class owned by this phase is retired
 * (outstanding -> abandoned, quiesced = 1) and its abandoned count returned.
 * Returns 0 for a phase that owns no class or when called out of order. */
uint32_t zeroos_shutdown_activity_phase_run(
    struct zeroos_shutdown_activity *activity, uint32_t phase);

/* 1 when every class has been quiesced. */
int zeroos_shutdown_activity_complete(
    const struct zeroos_shutdown_activity *activity);

/* Deterministic self-test: a reboot during active I/O, IPC, AI work and GPU
 * presents in turn must refuse new work, abandon exactly the injected work at
 * that class's phase, and end fully quiesced. Returns 0 on success. */
int zeroos_shutdown_activity_self_test(void);

#endif
