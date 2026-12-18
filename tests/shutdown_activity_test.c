/*
 * Host test for the reboot/shutdown active-work core (section AF):
 * "Test reboot during active I/O", "during active IPC", "during active AI
 * action", "during active GPU activity".
 *
 * The pure core in kernel/shutdown_core.c models four classes of in-flight
 * work (block I/O, IPC, AI actions, GPU/scanout presents), the fixed phase
 * that must retire each class, refusal of new work once the transition began,
 * internal-work admission for the kernel's own flush, and the exact count of
 * abandoned work. This test drives the core through all four active-work
 * scenarios plus the fail-closed edges.
 */
#include <stdio.h>
#include <string.h>

#include "shutdown_core.h"

static int checks;
static int failures;

static void check(int condition, const char *what) {
    ++checks;
    if (!condition) {
        ++failures;
        printf("FAIL: %s\n", what);
    }
}

static const char *kind_name(uint32_t kind) {
    return zeroos_shutdown_activity_name(kind);
}

/* One "reboot during active X" scenario: work of `kind` is in flight when the
 * transition starts; the fixed phase owner must abandon exactly it, nothing
 * earlier may, and new external work is refused while internal flush work is
 * admitted. */
static void scenario_reboot_during_active_work(uint32_t kind, uint32_t expected_phase) {
    struct zeroos_shutdown_activity a;
    uint32_t phase;
    char label[96];

    zeroos_shutdown_activity_init(&a);
    check(zeroos_shutdown_activity_phase(kind) == expected_phase,
          "class is owned by its documented shutdown phase");
    check(zeroos_shutdown_activity_begin(&a, kind, 0) == 0,
          "work in flight before the transition is admitted");
    /* The transition begins. */
    zeroos_shutdown_activity_refuse(&a);
    snprintf(label, sizeof(label), "%s: no new external work after the transition begins",
             kind_name(kind));
    check(zeroos_shutdown_activity_begin(&a, kind, 0) == -1, label);
    check(!zeroos_shutdown_activity_accepting(&a, kind),
          "class stops accepting once the transition began");
    check(zeroos_shutdown_activity_begin(&a, kind, 1) == 0,
          "internal flush work stays admitted");
    check(zeroos_shutdown_activity_finish(&a, kind) == 0,
          "the internal unit finishes");

    for (phase = 0; phase < ZEROOS_SHUTDOWN_PHASE_COUNT; ++phase) {
        uint32_t abandoned = zeroos_shutdown_activity_phase_run(&a, phase);
        if (phase == expected_phase) {
            check(abandoned == 1U, "owning phase abandons the in-flight work");
        } else {
            check(abandoned == 0U, "a phase before the owner abandons nothing");
        }
    }
    check(a.outstanding[kind] == 0U, "no work remains outstanding");
    check(!zeroos_shutdown_activity_accepting(&a, kind),
          "quiesced class does not restart work");
    check(zeroos_shutdown_activity_begin(&a, kind, 1) == -1,
          "a quiesced class refuses even internal work");
    check(zeroos_shutdown_activity_complete(&a), "activity is fully quiesced");
}

int main(void) {
    struct zeroos_shutdown_activity a;
    uint32_t kind, i;

    /* The fixed mapping of class -> phase is the documented shutdown order. */
    check(zeroos_shutdown_activity_phase(ZEROOS_ACTIVITY_IO) ==
          ZEROOS_SHUTDOWN_FLUSH_STORAGE, "I/O is retired at FLUSH_STORAGE");
    check(zeroos_shutdown_activity_phase(ZEROOS_ACTIVITY_IPC) ==
          ZEROOS_SHUTDOWN_REVOKE_CAPS, "IPC is retired at REVOKE_CAPS");
    check(zeroos_shutdown_activity_phase(ZEROOS_ACTIVITY_AI) ==
          ZEROOS_SHUTDOWN_REVOKE_CAPS, "AI work is retired at REVOKE_CAPS");
    check(zeroos_shutdown_activity_phase(ZEROOS_ACTIVITY_GPU) ==
          ZEROOS_SHUTDOWN_STOP_DISPLAY, "GPU presents are retired at STOP_DISPLAY");
    check(zeroos_shutdown_activity_phase(99) == ZEROOS_SHUTDOWN_PHASE_COUNT,
          "unknown class has no owning phase");
    check(strcmp(zeroos_shutdown_activity_name(ZEROOS_ACTIVITY_IO), "io") == 0,
          "io name");
    check(strcmp(zeroos_shutdown_activity_name(ZEROOS_ACTIVITY_IPC), "ipc") == 0,
          "ipc name");
    check(strcmp(zeroos_shutdown_activity_name(ZEROOS_ACTIVITY_AI), "ai") == 0,
          "ai name");
    check(strcmp(zeroos_shutdown_activity_name(ZEROOS_ACTIVITY_GPU), "gpu") == 0,
          "gpu name");
    check(strcmp(zeroos_shutdown_activity_name(77), "unknown") == 0,
          "unknown activity name");

    /* The four ledger items, one scenario each. */
    scenario_reboot_during_active_work(ZEROOS_ACTIVITY_IO,
                                       ZEROOS_SHUTDOWN_FLUSH_STORAGE);
    scenario_reboot_during_active_work(ZEROOS_ACTIVITY_IPC,
                                       ZEROOS_SHUTDOWN_REVOKE_CAPS);
    scenario_reboot_during_active_work(ZEROOS_ACTIVITY_AI,
                                       ZEROOS_SHUTDOWN_REVOKE_CAPS);
    scenario_reboot_during_active_work(ZEROOS_ACTIVITY_GPU,
                                       ZEROOS_SHUTDOWN_STOP_DISPLAY);

    /* Reboot while *all four* are active at once: each class is abandoned at
     * its own phase, in order, and the total matches. */
    zeroos_shutdown_activity_init(&a);
    for (kind = 0; kind < ZEROOS_ACTIVITY_COUNT; ++kind) {
        check(zeroos_shutdown_activity_begin(&a, kind, 0) == 0, "begin one per class");
        check(zeroos_shutdown_activity_begin(&a, kind, 0) == 0, "begin second per class");
    }
    zeroos_shutdown_activity_refuse(&a);
    check(zeroos_shutdown_activity_phase_run(&a, ZEROOS_SHUTDOWN_STOP_NEW_WORK) == 0U,
          "STOP_NEW_WORK retires no work class");
    check(zeroos_shutdown_activity_phase_run(&a, ZEROOS_SHUTDOWN_DRAIN_WORKERS) == 0U,
          "DRAIN_WORKERS retires no work class");
    check(zeroos_shutdown_activity_phase_run(&a, ZEROOS_SHUTDOWN_FLUSH_STORAGE) == 2U,
          "FLUSH_STORAGE abandons exactly the two in-flight I/O units");
    check(a.quiesced[ZEROOS_ACTIVITY_IO] && !a.quiesced[ZEROOS_ACTIVITY_IPC],
          "only I/O is quiesced at FLUSH_STORAGE");
    check(zeroos_shutdown_activity_phase_run(&a, ZEROOS_SHUTDOWN_STOP_DISPLAY) == 2U,
          "STOP_DISPLAY abandons exactly the two live GPU presents");
    check(zeroos_shutdown_activity_phase_run(&a, ZEROOS_SHUTDOWN_REVOKE_CAPS) == 4U,
          "REVOKE_CAPS abandons the two IPC and two AI units");
    check(zeroos_shutdown_activity_complete(&a),
          "all four classes quiesced after the fixed order");
    check(a.abandoned[ZEROOS_ACTIVITY_IO] == 2U &&
          a.abandoned[ZEROOS_ACTIVITY_IPC] == 2U &&
          a.abandoned[ZEROOS_ACTIVITY_AI] == 2U &&
          a.abandoned[ZEROOS_ACTIVITY_GPU] == 2U,
          "per-class abandoned counts are exact");

    /* Fail-closed edges: invalid class, NULL, out-of-order retirement,
     * double-finish, and an un-quiesced model is never "complete". */
    zeroos_shutdown_activity_init(&a);
    check(zeroos_shutdown_activity_begin(0, 0, 0) == -1, "NULL begin rejected");
    check(zeroos_shutdown_activity_begin(&a, ZEROOS_ACTIVITY_COUNT, 0) == -1,
          "out-of-range class rejected");
    check(zeroos_shutdown_activity_begin(&a, ZEROOS_ACTIVITY_COUNT, 1) == -1,
          "out-of-range class rejected even for internal work");
    check(zeroos_shutdown_activity_finish(&a, 0) == -1,
          "finish with nothing outstanding rejected");
    check(zeroos_shutdown_activity_finish(0, 0) == -1, "NULL finish rejected");
    check(zeroos_shutdown_activity_accepting(0, 0) == 0, "NULL accepting is zero");
    check(zeroos_shutdown_activity_accepting(&a, 9) == 0, "invalid accepting is zero");
    check(zeroos_shutdown_activity_complete(0) == 0, "NULL is not complete");
    check(!zeroos_shutdown_activity_complete(&a), "fresh model is not complete");
    check(zeroos_shutdown_activity_phase_run(0, 0) == 0U, "NULL phase_run is zero");
    check(zeroos_shutdown_activity_phase_run(&a, 2) == 0U,
          "phase_run with no work abandons nothing");

    /* A reboot during active IPC before storage is quiesced must NOT abandon
     * the IPC early: the fixed order is enforced. */
    zeroos_shutdown_activity_init(&a);
    check(zeroos_shutdown_activity_begin(&a, ZEROOS_ACTIVITY_IPC, 0) == 0,
          "IPC in flight");
    zeroos_shutdown_activity_refuse(&a);
    check(zeroos_shutdown_activity_phase_run(&a, ZEROOS_SHUTDOWN_REVOKE_CAPS) == 0U,
          "IPC is not abandoned ahead of the quiesced storage phase");
    check(!a.quiesced[ZEROOS_ACTIVITY_IPC], "IPC stays un-quiesced");
    check(zeroos_shutdown_activity_phase_run(&a, ZEROOS_SHUTDOWN_FLUSH_STORAGE) == 0U,
          "FLUSH_STORAGE with no I/O abandons nothing but quiesces I/O");
    check(a.quiesced[ZEROOS_ACTIVITY_IO], "storage phase marks I/O quiesced");
    check(zeroos_shutdown_activity_phase_run(&a, ZEROOS_SHUTDOWN_REVOKE_CAPS) == 1U,
          "REVOKE_CAPS now abandons the in-flight IPC");
    check(a.abandoned[ZEROOS_ACTIVITY_IPC] == 1U, "IPC abandoned exactly once");

    /* Work that finishes cleanly before the phase is never counted as
     * abandoned; finishing twice is rejected. */
    zeroos_shutdown_activity_init(&a);
    check(zeroos_shutdown_activity_begin(&a, ZEROOS_ACTIVITY_IO, 0) == 0, "I/O begins");
    check(zeroos_shutdown_activity_finish(&a, ZEROOS_ACTIVITY_IO) == 0, "I/O finishes");
    check(zeroos_shutdown_activity_finish(&a, ZEROOS_ACTIVITY_IO) == -1,
          "double finish rejected");
    zeroos_shutdown_activity_refuse(&a);
    for (i = 0; i < ZEROOS_SHUTDOWN_PHASE_COUNT; ++i)
        check(zeroos_shutdown_activity_phase_run(&a, i) == 0U,
              "completed work is never abandoned");
    check(zeroos_shutdown_activity_complete(&a) && a.abandoned[ZEROOS_ACTIVITY_IO] == 0U,
          "idle model completes with zero abandoned");

    /* The core's own deterministic self-test must pass and be re-runnable. */
    check(zeroos_shutdown_activity_self_test() == 0, "core self-test");
    check(zeroos_shutdown_activity_self_test() == 0, "core self-test repeats");

    printf("shutdown-activity-test: checks=%d failures=%d %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
