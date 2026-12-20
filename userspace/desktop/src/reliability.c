/* Desktop reliability coordinator.  See reliability.h. */
#include <zeroos/desktop/reliability.h>

static int service_valid(enum zd_restart_service service) {
    return (int)service >= 0 && (int)service < (int)ZD_RESTART_SERVICE_COUNT;
}

void zd_restart_init(struct zd_restart *restart) {
    uint32_t i;

    if (!restart)
        return;
    for (i = 0; i < ZD_RESTART_SERVICE_COUNT; ++i) {
        restart->services[i].restarts = 0;
        restart->services[i].budget = ZD_RESTART_DEFAULT_BUDGET;
        restart->services[i].healthy = 1;
        restart->services[i].gave_up = 0;
        restart->services[i].next_allowed_ns = 0;
    }
    restart->degraded = 0;
    restart->stats.shell_restarts = 0;
    restart->stats.wm_restarts = 0;
    restart->stats.compositor_restarts = 0;
    restart->stats.input_restarts = 0;
    restart->stats.restarts_refused = 0;
    restart->stats.unsaved_discarded = 0;
    restart->stats.unsaved_preserved = 0;
    restart->stats.reattaches = 0;
}

int zd_restart_request(struct zd_restart *restart,
                       enum zd_restart_service service, uint64_t now_ns,
                       uint64_t *out_delay_ns) {
    struct zd_restart_service_state *state;
    uint64_t delay;

    if (!restart || !service_valid(service))
        return -22;
    state = &restart->services[(uint32_t)service];
    state->healthy = 0;
    if (state->gave_up)
        return 0;
    if (state->restarts >= state->budget) {
        state->gave_up = 1;
        restart->degraded = 1;
        ++restart->stats.restarts_refused;
        return 0;
    }
    /* Exponential backoff: base << (restarts - 0), capped. No overflow for
     * the bounded budget (max shift 31). */
    {
        uint32_t shift = state->restarts < 31U ? state->restarts : 31U;
        delay = ZD_RESTART_BASE_BACKOFF_NS << shift;
        if (delay > ZD_RESTART_MAX_BACKOFF_NS ||
            delay < ZD_RESTART_BASE_BACKOFF_NS)
            delay = ZD_RESTART_MAX_BACKOFF_NS;
    }
    ++state->restarts;
    state->next_allowed_ns = now_ns + delay;
    switch (service) {
    case ZD_RESTART_SHELL:
        ++restart->stats.shell_restarts;
        break;
    case ZD_RESTART_WM:
        ++restart->stats.wm_restarts;
        break;
    case ZD_RESTART_COMPOSITOR:
        ++restart->stats.compositor_restarts;
        break;
    case ZD_RESTART_INPUT:
        ++restart->stats.input_restarts;
        break;
    default:
        break;
    }
    if (out_delay_ns)
        *out_delay_ns = delay;
    return 1;
}

int zd_restart_complete(struct zd_restart *restart,
                        enum zd_restart_service service, uint64_t now_ns) {
    if (!restart || !service_valid(service))
        return -22;
    restart->services[(uint32_t)service].healthy = 1;
    restart->services[(uint32_t)service].next_allowed_ns = now_ns;
    return 0;
}

int zd_restart_note_reattach(struct zd_restart *restart) {
    if (!restart)
        return -22;
    ++restart->stats.reattaches;
    return 0;
}

int zd_restart_unsaved_state(struct zd_restart *restart,
                             uint32_t app_supports_checkpoint,
                             uint32_t app_opted_in) {
    if (!restart)
        return -22;
    if (app_supports_checkpoint && app_opted_in) {
        ++restart->stats.unsaved_preserved;
        return 1;
    }
    ++restart->stats.unsaved_discarded;
    return 0;
}

int zd_restart_degraded(const struct zd_restart *restart) {
    return restart ? (int)restart->degraded : 0;
}

int zd_restart_ready_at(const struct zd_restart *restart,
                        enum zd_restart_service service, uint64_t now_ns) {
    if (!restart || !service_valid(service))
        return 0;
    if (restart->services[(uint32_t)service].gave_up)
        return 0;
    return now_ns >= restart->services[(uint32_t)service].next_allowed_ns;
}
