/* Desktop reliability coordinator tests (Section R). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>

static void test_restart_budget_and_backoff(void) {
    struct zd_restart restart;
    uint64_t delay = 0;

    zd_restart_init(&restart);
    ZD_CHECK_EQ(restart.degraded, 0U);
    /* First shell failure: sanctioned, base backoff. */
    ZD_CHECK_EQ(zd_restart_request(&restart, ZD_RESTART_SHELL, 1000ULL,
                                   &delay), 1);
    ZD_CHECK_EQ(delay, ZD_RESTART_BASE_BACKOFF_NS);
    ZD_CHECK_EQ(restart.stats.shell_restarts, 1U);
    ZD_CHECK_EQ(restart.services[ZD_RESTART_SHELL].healthy, 0U);
    /* Backoff is enforced until the deadline. */
    ZD_CHECK_EQ(zd_restart_ready_at(&restart, ZD_RESTART_SHELL,
                                    1000ULL + delay - 1ULL), 0);
    ZD_CHECK_EQ(zd_restart_ready_at(&restart, ZD_RESTART_SHELL,
                                    1000ULL + delay), 1);
    ZD_CHECK_OK(zd_restart_complete(&restart, ZD_RESTART_SHELL,
                                    1000ULL + delay));
    ZD_CHECK_EQ(restart.services[ZD_RESTART_SHELL].healthy, 1U);
    /* Backoff doubles while the restart count is kept as evidence. */
    ZD_CHECK_EQ(zd_restart_request(&restart, ZD_RESTART_SHELL, 5000ULL,
                                   &delay), 1);
    ZD_CHECK_EQ(delay, ZD_RESTART_BASE_BACKOFF_NS * 2ULL);
    ZD_CHECK_EQ(restart.services[ZD_RESTART_SHELL].restarts, 2U);
    ZD_CHECK_EQ(zd_restart_request(&restart, ZD_RESTART_SHELL, 9000ULL,
                                   &delay), 1);
    ZD_CHECK_EQ(delay, ZD_RESTART_BASE_BACKOFF_NS * 4ULL);
    /* Budget (3) exhausted: gives up, session degrades, no loop. */
    ZD_CHECK_EQ(zd_restart_request(&restart, ZD_RESTART_SHELL, 12000ULL,
                                   &delay), 0);
    ZD_CHECK_EQ(restart.services[ZD_RESTART_SHELL].gave_up, 1U);
    ZD_CHECK_EQ(zd_restart_degraded(&restart), 1);
    ZD_CHECK_EQ(restart.stats.restarts_refused, 1U);
    ZD_CHECK_EQ(zd_restart_ready_at(&restart, ZD_RESTART_SHELL,
                                    1000000ULL), 0);
    /* Further requests stay refused without incrementing counts. */
    ZD_CHECK_EQ(zd_restart_request(&restart, ZD_RESTART_SHELL, 13000ULL,
                                   &delay), 0);
    ZD_CHECK_EQ(restart.stats.shell_restarts, 3U);
}

static void test_restart_wm_compositor_input(void) {
    struct zd_restart restart;
    uint64_t delay = 0;

    zd_restart_init(&restart);
    /* Window manager recovery: budgeted independently of the shell. */
    ZD_CHECK_EQ(zd_restart_request(&restart, ZD_RESTART_WM, 0, &delay), 1);
    ZD_CHECK_EQ(restart.stats.wm_restarts, 1U);
    ZD_CHECK_OK(zd_restart_complete(&restart, ZD_RESTART_WM, delay));
    /* Compositor restart: clients re-attach, nobody is killed. */
    ZD_CHECK_EQ(zd_restart_request(&restart, ZD_RESTART_COMPOSITOR, 0,
                                   &delay), 1);
    ZD_CHECK_EQ(restart.stats.compositor_restarts, 1U);
    ZD_CHECK_OK(zd_restart_note_reattach(&restart));
    ZD_CHECK_OK(zd_restart_note_reattach(&restart));
    ZD_CHECK_EQ(restart.stats.reattaches, 2U);
    /* Input restart path exists and is budgeted too. */
    ZD_CHECK_EQ(zd_restart_request(&restart, ZD_RESTART_INPUT, 0, &delay), 1);
    ZD_CHECK_EQ(restart.stats.input_restarts, 1U);
    /* A shell restart does not touch the WM's restart state. */
    ZD_CHECK_EQ(restart.services[ZD_RESTART_WM].restarts, 1U);
    ZD_CHECK_EQ(restart.services[ZD_RESTART_SHELL].restarts, 0U);
    ZD_CHECK_EQ(zd_restart_request(&restart, (enum zd_restart_service)7, 0,
                                   0), -22);
    ZD_CHECK_EQ(zd_restart_request(0, ZD_RESTART_SHELL, 0, 0), -22);
    ZD_CHECK_EQ(zd_restart_complete(0, ZD_RESTART_SHELL, 0), -22);
}

static void test_restart_unsaved_state_policy(void) {
    struct zd_restart restart;

    zd_restart_init(&restart);
    /* Default: unsaved state is discarded, never preserved implicitly. */
    ZD_CHECK_EQ(zd_restart_unsaved_state(&restart, 1, 0), 0);
    ZD_CHECK_EQ(zd_restart_unsaved_state(&restart, 0, 1), 0);
    ZD_CHECK_EQ(zd_restart_unsaved_state(&restart, 0, 0), 0);
    /* Preserved only when the app supports checkpointing AND opted in. */
    ZD_CHECK_EQ(zd_restart_unsaved_state(&restart, 1, 1), 1);
    ZD_CHECK_EQ(restart.stats.unsaved_discarded, 3U);
    ZD_CHECK_EQ(restart.stats.unsaved_preserved, 1U);
    ZD_CHECK_EQ(zd_restart_unsaved_state(0, 1, 1), -22);
}

void zd_test_reliability_suite(void) {
    printf(" suite: desktop-reliability\n");
    ZD_RUN(test_restart_budget_and_backoff);
    ZD_RUN(test_restart_wm_compositor_input);
    ZD_RUN(test_restart_unsaved_state_policy);
}
