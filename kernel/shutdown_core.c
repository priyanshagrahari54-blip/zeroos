/* Pure reboot/shutdown active-work core. See kernel/shutdown_core.h. */
#include "shutdown_core.h"
#include "kstring.h"

static int shutdown_streq(const char *a, const char *b) {
    if (!a || !b)
        return 0;
    while (*a && *b) {
        if (*a != *b)
            return 0;
        ++a;
        ++b;
    }
    return *a == *b;
}

void zeroos_shutdown_activity_init(struct zeroos_shutdown_activity *activity) {
    if (!activity)
        return;
    memset(activity, 0, sizeof(*activity));
}

uint32_t zeroos_shutdown_activity_phase(uint32_t kind) {
    switch (kind) {
    case ZEROOS_ACTIVITY_IO: return ZEROOS_SHUTDOWN_FLUSH_STORAGE;
    case ZEROOS_ACTIVITY_IPC: return ZEROOS_SHUTDOWN_REVOKE_CAPS;
    case ZEROOS_ACTIVITY_AI: return ZEROOS_SHUTDOWN_REVOKE_CAPS;
    case ZEROOS_ACTIVITY_GPU: return ZEROOS_SHUTDOWN_STOP_DISPLAY;
    default: return ZEROOS_SHUTDOWN_PHASE_COUNT;
    }
}

const char *zeroos_shutdown_activity_name(uint32_t kind) {
    switch (kind) {
    case ZEROOS_ACTIVITY_IO: return "io";
    case ZEROOS_ACTIVITY_IPC: return "ipc";
    case ZEROOS_ACTIVITY_AI: return "ai";
    case ZEROOS_ACTIVITY_GPU: return "gpu";
    default: return "unknown";
    }
}

int zeroos_shutdown_activity_begin(struct zeroos_shutdown_activity *activity,
                                   uint32_t kind, int internal) {
    if (!activity || kind >= ZEROOS_ACTIVITY_COUNT)
        return -1;
    if (activity->refused && !internal)
        return -1;
    if (activity->quiesced[kind])
        return -1;                   /* the class is already retired */
    activity->outstanding[kind]++;
    return 0;
}

int zeroos_shutdown_activity_finish(struct zeroos_shutdown_activity *activity,
                                    uint32_t kind) {
    if (!activity || kind >= ZEROOS_ACTIVITY_COUNT)
        return -1;
    if (activity->outstanding[kind] == 0)
        return -1;
    activity->outstanding[kind]--;
    activity->completed[kind]++;
    return 0;
}

void zeroos_shutdown_activity_refuse(struct zeroos_shutdown_activity *activity) {
    if (activity)
        activity->refused = 1;
}

int zeroos_shutdown_activity_accepting(
    const struct zeroos_shutdown_activity *activity, uint32_t kind) {
    if (!activity || kind >= ZEROOS_ACTIVITY_COUNT)
        return 0;
    return activity->refused ? 0 : !activity->quiesced[kind];
}

uint32_t zeroos_shutdown_activity_phase_run(
    struct zeroos_shutdown_activity *activity, uint32_t phase) {
    uint32_t abandoned = 0;

    if (!activity)
        return 0;
    /* Only a phase that is exactly the owning phase retires a class; a phase
     * arriving out of order must not abandon work ahead of its place in the
     * fixed shutdown order. */
    for (uint32_t kind = 0; kind < ZEROOS_ACTIVITY_COUNT; ++kind) {
        if (zeroos_shutdown_activity_phase(kind) != phase || activity->quiesced[kind])
            continue;
        if (phase > ZEROOS_SHUTDOWN_FLUSH_STORAGE &&
            !activity->quiesced[ZEROOS_ACTIVITY_IO])
            continue;                /* storage must be quiesced first */
        abandoned += activity->outstanding[kind];
        activity->abandoned[kind] += activity->outstanding[kind];
        activity->outstanding[kind] = 0;
        activity->quiesced[kind] = 1;
    }
    return abandoned;
}

int zeroos_shutdown_activity_complete(
    const struct zeroos_shutdown_activity *activity) {
    if (!activity)
        return 0;
    for (uint32_t kind = 0; kind < ZEROOS_ACTIVITY_COUNT; ++kind)
        if (!activity->quiesced[kind])
            return 0;
    return 1;
}

int zeroos_shutdown_activity_self_test(void) {
    struct zeroos_shutdown_activity activity;
    uint32_t total_abandoned = 0;
    int rc;

    /* Phase table: every class owns exactly one phase, in fixed order. */
    if (zeroos_shutdown_activity_phase(ZEROOS_ACTIVITY_IO) !=
            ZEROOS_SHUTDOWN_FLUSH_STORAGE ||
        zeroos_shutdown_activity_phase(ZEROOS_ACTIVITY_GPU) !=
            ZEROOS_SHUTDOWN_STOP_DISPLAY ||
        zeroos_shutdown_activity_phase(ZEROOS_ACTIVITY_IPC) !=
            ZEROOS_SHUTDOWN_REVOKE_CAPS ||
        zeroos_shutdown_activity_phase(ZEROOS_ACTIVITY_AI) !=
            ZEROOS_SHUTDOWN_REVOKE_CAPS ||
        zeroos_shutdown_activity_phase(99) != ZEROOS_SHUTDOWN_PHASE_COUNT)
        return -1;
    if (!shutdown_streq(zeroos_shutdown_activity_name(ZEROOS_ACTIVITY_IO), "io") ||
        !shutdown_streq(zeroos_shutdown_activity_name(ZEROOS_ACTIVITY_GPU), "gpu") ||
        !shutdown_streq(zeroos_shutdown_activity_name(42), "unknown"))
        return -1;

    for (uint32_t kind = 0; kind < ZEROOS_ACTIVITY_COUNT; ++kind) {
        zeroos_shutdown_activity_init(&activity);
        /* Active work of the class is in flight when the transition begins. */
        rc = zeroos_shutdown_activity_begin(&activity, kind, 0);
        if (rc != 0 || activity.outstanding[kind] != 1U)
            return -1;
        if (!zeroos_shutdown_activity_accepting(&activity, kind))
            return -1;
        zeroos_shutdown_activity_refuse(&activity);
        /* New external work is refused once the transition began. */
        if (zeroos_shutdown_activity_begin(&activity, kind, 0) != -1)
            return -1;
        /* Internal work (kernel flush I/O) is still admitted. */
        if (zeroos_shutdown_activity_begin(&activity, kind, 1) != 0)
            return -1;
        if (zeroos_shutdown_activity_accepting(&activity, kind) != 0)
            return -1;
        /* Run the fixed phase table in order. Anything before the owning
         * phase must NOT abandon the work. */
        for (uint32_t phase = 0; phase < ZEROOS_SHUTDOWN_PHASE_COUNT; ++phase) {
            uint32_t expected_here =
                zeroos_shutdown_activity_phase(kind) == phase ? 2U : 0U;
            uint32_t abandoned =
                zeroos_shutdown_activity_phase_run(&activity, phase);
            total_abandoned += abandoned;
            if (abandoned != expected_here)
                return -1;
        }
        if (activity.abandoned[kind] != 2U || activity.outstanding[kind] != 0U ||
            !activity.quiesced[kind] || !zeroos_shutdown_activity_complete(&activity))
            return -1;
        /* A finished unit increments the completed counter and refuses to
         * double-finish. */
        zeroos_shutdown_activity_init(&activity);
        if (zeroos_shutdown_activity_finish(&activity, kind) != -1)
            return -1;
        if (zeroos_shutdown_activity_begin(&activity, kind, 0) != 0 ||
            zeroos_shutdown_activity_finish(&activity, kind) != 0 ||
            activity.completed[kind] != 1U)
            return -1;
        total_abandoned += activity.abandoned[kind];
    }
    /* Invalid arguments are rejected, never silently accepted. */
    zeroos_shutdown_activity_init(&activity);
    if (zeroos_shutdown_activity_begin(0, 0, 0) != -1 ||
        zeroos_shutdown_activity_finish(0, 0) != -1 ||
        zeroos_shutdown_activity_begin(&activity, 7, 0) != -1 ||
        zeroos_shutdown_activity_begin(&activity, 7, 1) != -1 ||
        zeroos_shutdown_activity_finish(&activity, 7) != -1 ||
        zeroos_shutdown_activity_accepting(&activity, 9) != 0 ||
        zeroos_shutdown_activity_accepting(0, 0) != 0 ||
        zeroos_shutdown_activity_complete(0) != 0 ||
        zeroos_shutdown_activity_phase_run(0, 0) != 0U ||
        zeroos_shutdown_activity_phase_run(&activity, 3) != 0U)
        return -1;
    /* Out-of-order retirement: an IPC-phase action before storage was
     * quiesced retires nothing. */
    zeroos_shutdown_activity_init(&activity);
    if (zeroos_shutdown_activity_begin(&activity, ZEROOS_ACTIVITY_IPC, 0) != 0)
        return -1;
    if (zeroos_shutdown_activity_phase_run(&activity,
                                           ZEROOS_SHUTDOWN_REVOKE_CAPS) != 0U ||
        activity.quiesced[ZEROOS_ACTIVITY_IPC])
        return -1;
    if (zeroos_shutdown_activity_phase_run(&activity,
                                           ZEROOS_SHUTDOWN_FLUSH_STORAGE) != 0U ||
        !activity.quiesced[ZEROOS_ACTIVITY_IO])
        return -1;
    if (zeroos_shutdown_activity_phase_run(&activity,
                                           ZEROOS_SHUTDOWN_REVOKE_CAPS) != 1U ||
        !activity.quiesced[ZEROOS_ACTIVITY_IPC])
        return -1;
    if (total_abandoned == 0U)
        return -1;
    return 0;
}
