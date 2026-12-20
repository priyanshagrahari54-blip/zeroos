/* Observability and operations policy tests (Section Z). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

#define OPS_EINVAL (-22)
#define OPS_ENOENT (-2)
#define OPS_EPERM (-3)
#define OPS_EBUSY (-16)
#define OPS_ENOSPC (-28)

#define MS 1000000ULL
#define SEC 1000000000ULL

static void test_ops_service_health_states(void) {
    static struct zd_ops o;
    uint32_t id = 0;
    zd_test_current = "ops_service_health_states";
    {
        zd_ops_init(&o, 0);
        /* Every registered service starts in a defined health state. */
        ZD_CHECK_OK(zd_ops_register(&o, "compositor", ZD_OPS_RESTART_ON_FAILURE,
                                    3, &id));
        ZD_CHECK(id != 0);
        ZD_CHECK_EQ(zd_ops_health(&o, id), ZD_OPS_HEALTH_STARTING);
        ZD_CHECK(strcmp(zd_ops_health_name(ZD_OPS_HEALTH_STARTING),
                        "starting") == 0);
        ZD_CHECK(strcmp(zd_ops_health_name(ZD_OPS_HEALTH_READY), "ready") ==
                 0);
        ZD_CHECK(strcmp(zd_ops_health_name(ZD_OPS_HEALTH_DEGRADED),
                        "degraded") == 0);
        ZD_CHECK(strcmp(zd_ops_health_name(ZD_OPS_HEALTH_FAILED),
                        "failed") == 0);
        ZD_CHECK(strcmp(zd_ops_health_name(ZD_OPS_HEALTH_STOPPED),
                        "stopped") == 0);
        ZD_CHECK_OK(zd_ops_set_health(&o, id, ZD_OPS_HEALTH_READY));
        ZD_CHECK_EQ(zd_ops_health(&o, id), ZD_OPS_HEALTH_READY);
        ZD_CHECK_OK(zd_ops_set_health(&o, id, ZD_OPS_HEALTH_DEGRADED));
        ZD_CHECK_EQ(zd_ops_health(&o, id), ZD_OPS_HEALTH_DEGRADED);
        ZD_CHECK_OK(zd_ops_set_health(&o, id, ZD_OPS_HEALTH_FAILED));
        ZD_CHECK_EQ(zd_ops_health(&o, id), ZD_OPS_HEALTH_FAILED);
        /* Unknown states and unknown services fail closed. */
        ZD_CHECK_EQ(zd_ops_set_health(&o, id, ZD_OPS_HEALTH_UNKNOWN),
                    OPS_EINVAL);
        ZD_CHECK_EQ(zd_ops_set_health(&o, id, (enum zd_ops_health)99),
                    OPS_EINVAL);
        ZD_CHECK_EQ(zd_ops_set_health(&o, 999, ZD_OPS_HEALTH_READY),
                    OPS_ENOENT);
        ZD_CHECK_EQ(zd_ops_health(&o, 999), ZD_OPS_HEALTH_UNKNOWN);
        /* Stale heartbeat never leaves a service UNKNOWN after stop. */
        ZD_CHECK_OK(zd_ops_unregister(&o, id));
        ZD_CHECK_EQ(zd_ops_health(&o, id), ZD_OPS_HEALTH_UNKNOWN);
        ZD_CHECK_EQ(zd_ops_unregister(&o, id), OPS_ENOENT);
        ZD_CHECK_EQ(zd_ops_register(&o, "", ZD_OPS_RESTART_NEVER, 0, &id),
                    OPS_EINVAL);
        ZD_CHECK_EQ(zd_ops_register(&o, "x", (enum zd_ops_restart_policy)9, 0,
                                    &id),
                    OPS_EINVAL);
    }
}

static void test_ops_startup_dependency_graph(void) {
    static struct zd_ops o;
    uint32_t a = 0, b = 0, c = 0, d = 0, order[ZD_OPS_MAX_SERVICES];
    int n;
    zd_test_current = "ops_startup_dependency_graph";
    {
        zd_ops_init(&o, 0);
        ZD_CHECK_OK(zd_ops_register(&o, "storage", ZD_OPS_RESTART_ALWAYS, 3,
                                    &a));
        ZD_CHECK_OK(zd_ops_register(&o, "db", ZD_OPS_RESTART_ALWAYS, 3, &b));
        ZD_CHECK_OK(zd_ops_register(&o, "ui", ZD_OPS_RESTART_ON_FAILURE, 3,
                                    &c));
        ZD_CHECK_OK(zd_ops_register(&o, "theme", ZD_OPS_RESTART_NEVER, 0, &d));
        /* db needs storage; ui needs db and optionally theme. */
        ZD_CHECK_OK(zd_ops_dep_add(&o, b, a, 0));
        ZD_CHECK_OK(zd_ops_dep_add(&o, c, b, 0));
        ZD_CHECK_OK(zd_ops_dep_add(&o, c, d, 1));
        n = zd_ops_startup_order(&o, order, ZD_OPS_MAX_SERVICES);
        ZD_CHECK_EQ(n, 4);
        /* Dependencies strictly precede dependents. */
        {
            uint32_t i, pa = 0, pb = 0, pc = 0;
            for (i = 0; i < (uint32_t)n; ++i) {
                if (order[i] == a)
                    pa = i;
                if (order[i] == b)
                    pb = i;
                if (order[i] == c)
                    pc = i;
            }
            ZD_CHECK(pa < pb && pb < pc);
        }
        /* Deterministic: the same graph yields the same order every time. */
        {
            uint32_t order2[ZD_OPS_MAX_SERVICES];
            int n2 = zd_ops_startup_order(&o, order2, ZD_OPS_MAX_SERVICES);
            ZD_CHECK_EQ(n2, n);
            ZD_CHECK(memcmp(order, order2, (uint32_t)n * sizeof(uint32_t)) ==
                     0);
        }
        /* Duplicate edge, self-edge and unknown nodes are refused. */
        ZD_CHECK_EQ(zd_ops_dep_add(&o, c, b, 0), OPS_EBUSY);
        ZD_CHECK_EQ(zd_ops_dep_add(&o, a, a, 0), OPS_EINVAL);
        ZD_CHECK_EQ(zd_ops_dep_add(&o, a, 999, 0), OPS_ENOENT);
        ZD_CHECK_EQ(zd_ops_dep_add(&o, 999, a, 0), OPS_ENOENT);
        /* A cycle refuses the whole graph: no partial startup plan. */
        ZD_CHECK_OK(zd_ops_dep_add(&o, a, c, 0));
        ZD_CHECK_EQ(zd_ops_startup_order(&o, order, ZD_OPS_MAX_SERVICES),
                    OPS_EINVAL);
        ZD_CHECK_EQ(zd_ops_startup_order(&o, 0, ZD_OPS_MAX_SERVICES),
                    OPS_EINVAL);
    }
}

static void test_ops_restart_policy(void) {
    static struct zd_ops o;
    uint32_t never = 0, onfail = 0, always = 0;
    uint64_t delay = 0;
    zd_test_current = "ops_restart_policy";
    {
        zd_ops_init(&o, 0);
        ZD_CHECK_OK(zd_ops_register(&o, "never", ZD_OPS_RESTART_NEVER, 3,
                                    &never));
        ZD_CHECK_OK(zd_ops_register(&o, "onfail", ZD_OPS_RESTART_ON_FAILURE,
                                    2, &onfail));
        ZD_CHECK_OK(zd_ops_register(&o, "always", ZD_OPS_RESTART_ALWAYS, 1,
                                    &always));
        /* NEVER refuses a restart outright. */
        ZD_CHECK_EQ(zd_ops_restart_request(&o, never, 10 * SEC, &delay),
                    OPS_EPERM);
        ZD_CHECK_EQ(zd_ops_restart_request(&o, 999, 10 * SEC, &delay),
                    OPS_ENOENT);
        /* ON_FAILURE schedules the first restart after the base backoff. */
        ZD_CHECK_EQ(zd_ops_restart_request(&o, onfail, 10 * SEC, &delay),
                    100);
        ZD_CHECK_EQ(delay, 100 * MS);
        /* While pending the engine answers WAIT/EBUSY, not a duplicate. */
        ZD_CHECK_EQ(zd_ops_restart_request(&o, onfail, 10 * SEC, &delay),
                    OPS_EBUSY);
        ZD_CHECK_EQ(delay, 100 * MS);
        /* Completion before the deadline is refused. */
        ZD_CHECK_EQ(zd_ops_restart_complete(&o, onfail, 10 * SEC + MS),
                    OPS_EBUSY);
        ZD_CHECK_EQ(zd_ops_health(&o, onfail), ZD_OPS_HEALTH_STARTING);
        /* At the deadline the restart completes and counts. */
        ZD_CHECK_OK(zd_ops_restart_complete(&o, onfail, 10 * SEC + 100 * MS));
        ZD_CHECK_EQ(o.stats.restarts, 1U);
        ZD_CHECK_EQ(zd_ops_restart_complete(&o, onfail, 20 * SEC), OPS_EBUSY);
        /* Second failure within the health window gets the doubled backoff. */
        ZD_CHECK_EQ(zd_ops_restart_request(&o, onfail, 20 * SEC, &delay),
                    200);
        ZD_CHECK_EQ(delay, 200 * MS);
        ZD_CHECK_OK(zd_ops_restart_complete(&o, onfail, 20 * SEC + 200 * MS));
        ZD_CHECK_EQ(o.stats.restarts, 2U);
        /* Budget of 2 exhausted: the crash-loop backoff gives up and the
         * service stays FAILED until an operator re-arms it. */
        ZD_CHECK_EQ(zd_ops_restart_request(&o, onfail, 30 * SEC, &delay),
                    OPS_EPERM);
        ZD_CHECK_EQ(zd_ops_health(&o, onfail), ZD_OPS_HEALTH_FAILED);
        ZD_CHECK_EQ(o.stats.giveups, 1U);
        /* After the health window with no restart, the budget is restored. */
        ZD_CHECK_OK(zd_ops_set_health(&o, onfail, ZD_OPS_HEALTH_READY));
        ZD_CHECK_EQ(zd_ops_restart_request(&o, onfail, 200 * SEC, &delay),
                    100);
        /* ALWAYS restarts with a budget of 1. */
        ZD_CHECK_EQ(zd_ops_restart_request(&o, always, 5 * SEC, &delay), 100);
        ZD_CHECK_OK(zd_ops_restart_complete(&o, always, 5 * SEC + 100 * MS));
        ZD_CHECK_EQ(zd_ops_restart_request(&o, always, 6 * SEC, &delay),
                    OPS_EPERM);
    }
}

static void test_ops_crash_loop_backoff(void) {
    static struct zd_ops o;
    uint32_t id = 0, i;
    uint64_t delay = 0, now = 1000 * SEC;
    uint64_t prev = 0;
    zd_test_current = "ops_crash_loop_backoff";
    {
        zd_ops_init(&o, 0);
        /* Large budget so the backoff itself is observable: the delay grows
         * exponentially and is clamped at the cap. */
        ZD_CHECK_OK(zd_ops_register(&o, "flaky", ZD_OPS_RESTART_ALWAYS, 40,
                                    &id));
        for (i = 0; i < 8; ++i) {
            int rc = zd_ops_restart_request(&o, id, now, &delay);
            ZD_CHECK(rc > 0);
            if (prev != 0) {
                if (prev < ZD_OPS_MAX_BACKOFF_NS)
                    ZD_CHECK(delay > prev);
                else
                    ZD_CHECK(delay == ZD_OPS_MAX_BACKOFF_NS);
            }
            prev = delay;
            ZD_CHECK_OK(zd_ops_restart_complete(&o, id, now + delay));
            now += delay + SEC;
        }
        /* The cap holds: backoff never exceeds the documented maximum. */
        for (i = 0; i < 20; ++i) {
            int rc = zd_ops_restart_request(&o, id, now, &delay);
            if (rc > 0) {
                ZD_CHECK(delay <= ZD_OPS_MAX_BACKOFF_NS);
                ZD_CHECK_OK(zd_ops_restart_complete(&o, id, now + delay));
                now += delay + SEC;
            } else {
                ZD_CHECK_EQ(rc, OPS_EPERM);
            }
        }
        /* Restart counters are exact and giveups only after the budget. */
        ZD_CHECK(o.services[0].restart_count >= 8U);
        ZD_CHECK(o.stats.restarts >= 8U);
        /* A restarted service is reported as restarting, not healthy. */
        ZD_CHECK_EQ(zd_ops_health(&o, id), ZD_OPS_HEALTH_STARTING);
    }
}

static void test_ops_watchdog_policy(void) {
    static struct zd_ops o;
    uint32_t id = 0, other = 0;
    zd_test_current = "ops_watchdog_policy";
    {
        zd_ops_init(&o, 0);
        ZD_CHECK_OK(zd_ops_register(&o, "audio", ZD_OPS_RESTART_ON_FAILURE, 3,
                                    &id));
        ZD_CHECK_OK(zd_ops_register(&o, "input", ZD_OPS_RESTART_NEVER, 0,
                                    &other));
        ZD_CHECK_OK(zd_ops_set_health(&o, id, ZD_OPS_HEALTH_READY));
        ZD_CHECK_OK(zd_ops_set_health(&o, other, ZD_OPS_HEALTH_READY));
        /* Heartbeat monitoring disabled by default: no trip. */
        ZD_CHECK_EQ(zd_ops_watchdog_check(&o, id, 1000 * SEC), 0);
        ZD_CHECK_OK(zd_ops_watchdog_set(&o, id, 5 * SEC));
        ZD_CHECK_OK(zd_ops_watchdog_set(&o, other, 5 * SEC));
        ZD_CHECK_OK(zd_ops_note_heartbeat(&o, id, 100 * SEC));
        ZD_CHECK_OK(zd_ops_note_heartbeat(&o, other, 100 * SEC));
        ZD_CHECK_EQ(zd_ops_note_heartbeat(&o, 999, 0), OPS_ENOENT);
        ZD_CHECK_EQ(zd_ops_watchdog_set(&o, 999, 1), OPS_ENOENT);
        /* Within the interval the service stays healthy. */
        ZD_CHECK_EQ(zd_ops_watchdog_check(&o, id, 104 * SEC), 0);
        ZD_CHECK_EQ(zd_ops_health(&o, id), ZD_OPS_HEALTH_READY);
        /* Missing the interval trips the watchdog: DEGRADED + restart under
         * its policy, counted as an escalation. */
        ZD_CHECK_EQ(zd_ops_watchdog_check(&o, id, 106 * SEC), 1);
        ZD_CHECK_EQ(zd_ops_health(&o, id), ZD_OPS_HEALTH_DEGRADED);
        ZD_CHECK_EQ(o.stats.watchdog_escalations, 1U);
        ZD_CHECK_EQ(o.services[0].watchdog_trips, 1U);
        ZD_CHECK_EQ(o.services[0].restart_pending, 1U);
        /* A fresh heartbeat re-arms the service. */
        ZD_CHECK_OK(zd_ops_note_heartbeat(&o, id, 107 * SEC));
        ZD_CHECK_EQ(zd_ops_health(&o, id), ZD_OPS_HEALTH_READY);
        /* A NEVER-restart service still trips but never schedules a restart. */
        ZD_CHECK_EQ(zd_ops_watchdog_check(&o, other, 200 * SEC), 1);
        ZD_CHECK_EQ(zd_ops_health(&o, other), ZD_OPS_HEALTH_DEGRADED);
        ZD_CHECK_EQ(o.services[1].restart_pending, 0U);
        /* Stopped services are not watched. */
        ZD_CHECK_OK(zd_ops_set_health(&o, other, ZD_OPS_HEALTH_STOPPED));
        ZD_CHECK_EQ(zd_ops_watchdog_check(&o, other, 300 * SEC), 0);
    }
}

static void test_ops_liveness_readiness(void) {
    static struct zd_ops o;
    uint32_t dep = 0, app = 0, opt = 0;
    zd_test_current = "ops_liveness_readiness";
    {
        zd_ops_init(&o, 0);
        ZD_CHECK_OK(zd_ops_register(&o, "logger", ZD_OPS_RESTART_ALWAYS, 3,
                                    &dep));
        ZD_CHECK_OK(zd_ops_register(&o, "shell", ZD_OPS_RESTART_ON_FAILURE, 3,
                                    &app));
        ZD_CHECK_OK(zd_ops_register(&o, "tips", ZD_OPS_RESTART_NEVER, 0, &opt));
        ZD_CHECK_OK(zd_ops_dep_add(&o, app, dep, 0));
        ZD_CHECK_OK(zd_ops_dep_add(&o, app, opt, 1));
        /* A STARTING service is live but not ready. */
        ZD_CHECK_EQ(zd_ops_liveness(&o, dep, 10 * SEC), 1);
        ZD_CHECK_EQ(zd_ops_readiness(&o, dep), 0);
        ZD_CHECK_OK(zd_ops_set_health(&o, dep, ZD_OPS_HEALTH_READY));
        ZD_CHECK_EQ(zd_ops_readiness(&o, dep), 1);
        /* The dependent is not ready until its required dependency is. */
        ZD_CHECK_OK(zd_ops_set_health(&o, app, ZD_OPS_HEALTH_READY));
        ZD_CHECK_EQ(zd_ops_readiness(&o, app), 1);
        ZD_CHECK_OK(zd_ops_set_health(&o, dep, ZD_OPS_HEALTH_DEGRADED));
        ZD_CHECK_EQ(zd_ops_readiness(&o, app), 0);
        ZD_CHECK(o.stats.ready_failures >= 2U);
        ZD_CHECK_OK(zd_ops_set_health(&o, dep, ZD_OPS_HEALTH_READY));
        /* Optional dependencies do not gate readiness. */
        ZD_CHECK_EQ(zd_ops_readiness(&o, app), 1);
        ZD_CHECK_EQ(zd_ops_health(&o, opt), ZD_OPS_HEALTH_STARTING);
        /* Stopped or failed services are not live; stale degraded with a
         * watchdog interval is not live either. */
        ZD_CHECK_OK(zd_ops_set_health(&o, dep, ZD_OPS_HEALTH_STOPPED));
        ZD_CHECK_EQ(zd_ops_liveness(&o, dep, 10 * SEC), 0);
        ZD_CHECK_OK(zd_ops_set_health(&o, dep, ZD_OPS_HEALTH_FAILED));
        ZD_CHECK_EQ(zd_ops_liveness(&o, dep, 10 * SEC), 0);
        ZD_CHECK_OK(zd_ops_set_health(&o, dep, ZD_OPS_HEALTH_DEGRADED));
        ZD_CHECK_OK(zd_ops_watchdog_set(&o, dep, 5 * SEC));
        ZD_CHECK_OK(zd_ops_note_heartbeat(&o, dep, 100 * SEC));
        ZD_CHECK_EQ(zd_ops_liveness(&o, dep, 102 * SEC), 1);
        ZD_CHECK_EQ(zd_ops_liveness(&o, dep, 200 * SEC), 0);
        /* Diagnostics answer for unknown ids without claiming health. */
        ZD_CHECK_EQ(zd_ops_liveness(&o, 999, 0), 0);
        ZD_CHECK_EQ(zd_ops_readiness(&o, 999), 0);
    }
}

static void test_ops_resource_leak_detector(void) {
    static struct zd_ops dbg, rel;
    zd_test_current = "ops_resource_leak_detector";
    {
        zd_ops_init(&dbg, 1);
        zd_ops_init(&rel, 0);
        /* Debug build tracks every resource kind and reports leaks. */
        ZD_CHECK_EQ(zd_ops_leak_check(&dbg), 0);
        ZD_CHECK_OK(zd_ops_resource_add(&dbg, ZD_OPS_RES_FILES, 3));
        ZD_CHECK_OK(zd_ops_resource_add(&dbg, ZD_OPS_RES_BUFFERS, 2));
        ZD_CHECK_EQ(dbg.resources[ZD_OPS_RES_FILES], 3);
        ZD_CHECK_EQ(dbg.resource_peak[ZD_OPS_RES_FILES], 3);
        ZD_CHECK_EQ(zd_ops_leak_check(&dbg), 1);
        ZD_CHECK_EQ(dbg.leak_reports, 1U);
        /* Releasing everything clears the leak; each kind is independent. */
        ZD_CHECK_OK(zd_ops_resource_release(&dbg, ZD_OPS_RES_FILES, 3));
        ZD_CHECK_EQ(zd_ops_leak_check(&dbg), 1);
        ZD_CHECK_OK(zd_ops_resource_release(&dbg, ZD_OPS_RES_BUFFERS, 2));
        ZD_CHECK_EQ(zd_ops_leak_check(&dbg), 0);
        /* Over-release and bad kinds fail closed. */
        ZD_CHECK_EQ(zd_ops_resource_release(&dbg, ZD_OPS_RES_FILES, 1),
                    OPS_EINVAL);
        ZD_CHECK_EQ(zd_ops_resource_add(&dbg, (enum zd_ops_resource_kind)99,
                                        1),
                    OPS_EINVAL);
        ZD_CHECK_EQ(zd_ops_resource_add(&dbg, ZD_OPS_RES_FILES, -1),
                    OPS_EINVAL);
        /* Peak is retained even after release. */
        ZD_CHECK_EQ(dbg.resource_peak[ZD_OPS_RES_FILES], 3);
        /* Release builds neither track nor report leaks. */
        ZD_CHECK_OK(zd_ops_resource_add(&rel, ZD_OPS_RES_FILES, 5));
        ZD_CHECK_EQ(rel.resources[ZD_OPS_RES_FILES], 0);
        ZD_CHECK_EQ(zd_ops_leak_check(&rel), OPS_EPERM);
    }
}

static void test_ops_latency_histograms(void) {
    static struct zd_ops o;
    uint32_t id = 0, i;
    zd_test_current = "ops_latency_histograms";
    {
        zd_ops_init(&o, 0);
        ZD_CHECK_OK(zd_ops_register(&o, "render", ZD_OPS_RESTART_ON_FAILURE, 3,
                                    &id));
        /* No samples yet: every percentile is 0, nothing invented. */
        ZD_CHECK_EQ(zd_ops_latency_percentile(&o, id, 50), 0);
        /* Samples far below 1ms land in the first bucket (upper bound 1ms). */
        for (i = 0; i < 10; ++i)
            ZD_CHECK_OK(zd_ops_latency_record(&o, id, 200000ULL));
        ZD_CHECK_EQ(zd_ops_latency_percentile(&o, id, 50), 1 * MS);
        ZD_CHECK_EQ(zd_ops_latency_percentile(&o, id, 99), 1 * MS);
        ZD_CHECK_EQ(o.services[0].latency_count, 10U);
        /* Mixed distribution: the 16ms samples dominate at p50. */
        for (i = 0; i < 30; ++i)
            ZD_CHECK_OK(zd_ops_latency_record(&o, id, 5 * MS));
        ZD_CHECK_EQ(zd_ops_latency_percentile(&o, id, 50), 8 * MS);
        ZD_CHECK_EQ(zd_ops_latency_percentile(&o, id, 10), 1 * MS);
        /* Frame-budget samples (33ms) report the 33ms bucket. */
        for (i = 0; i < 60; ++i)
            ZD_CHECK_OK(zd_ops_latency_record(&o, id, 33 * MS));
        ZD_CHECK_EQ(zd_ops_latency_percentile(&o, id, 90), 33 * MS);
        /* Distant tail (5s) lands in the overflow bucket. */
        ZD_CHECK_OK(zd_ops_latency_record(&o, id, 5 * SEC));
        ZD_CHECK_EQ(zd_ops_latency_percentile(&o, id, 100), 5000000000ULL);
        ZD_CHECK_EQ(o.services[0].latency[ZD_OPS_LATENCY_BUCKETS - 1], 1U);
        /* Unknown services and bad percentiles are safe. */
        ZD_CHECK_EQ(zd_ops_latency_record(&o, 999, 1), OPS_ENOENT);
        ZD_CHECK_EQ(zd_ops_latency_percentile(&o, id, 101), 0);
        /* Per-service histograms do not share counts. */
        {
            uint32_t other = 0;
            ZD_CHECK_OK(zd_ops_register(&o, "net", ZD_OPS_RESTART_NEVER, 0,
                                        &other));
            ZD_CHECK_EQ(zd_ops_latency_percentile(&o, other, 50), 0);
            ZD_CHECK_OK(zd_ops_latency_record(&o, other, 2 * MS));
            ZD_CHECK_EQ(zd_ops_latency_percentile(&o, other, 50), 4 * MS);
            ZD_CHECK_EQ(zd_ops_latency_percentile(&o, id, 100), 5000000000ULL);
        }
    }
}

static void test_ops_trace_sampling(void) {
    static struct zd_ops o, again;
    uint32_t i, sampled = 0;
    int pattern[100];
    zd_test_current = "ops_trace_sampling";
    {
        zd_ops_init(&o, 0);
        /* Off by default: observability costs no telemetry unless enabled. */
        ZD_CHECK_EQ(zd_ops_trace_decide(&o), 0);
        ZD_CHECK_EQ(o.trace_events, 1U);
        ZD_CHECK_EQ(o.trace_sampled, 0U);
        ZD_CHECK_EQ(o.stats.trace_decisions, 1U);
        ZD_CHECK_EQ(zd_ops_trace_set(&o, 101), OPS_EINVAL);
        /* 25% sampling: deterministic, exactly one in four at the ordinal
         * level, and repeatable for the same trace. */
        zd_ops_init(&o, 0);
        ZD_CHECK_OK(zd_ops_trace_set(&o, 25));
        for (i = 0; i < 100; ++i) {
            int d = zd_ops_trace_decide(&o);
            pattern[i] = d;
            sampled += (uint32_t)d;
        }
        ZD_CHECK_EQ(sampled, 25U);
        ZD_CHECK_EQ(o.trace_sampled, 25U);
        ZD_CHECK_EQ(o.trace_events, 100U);
        ZD_CHECK_EQ(pattern[0], 1);
        ZD_CHECK_EQ(pattern[1], 0);
        ZD_CHECK_EQ(pattern[25], 0);
        zd_ops_init(&again, 0);
        ZD_CHECK_OK(zd_ops_trace_set(&again, 25));
        for (i = 0; i < 20; ++i)
            ZD_CHECK_EQ(zd_ops_trace_decide(&again), pattern[i]);
        /* 100% samples everything. */
        zd_ops_init(&o, 0);
        ZD_CHECK_OK(zd_ops_trace_set(&o, 100));
        for (i = 0; i < 5; ++i)
            ZD_CHECK_EQ(zd_ops_trace_decide(&o), 1);
        ZD_CHECK_EQ(o.trace_sampled, 5U);
    }
}

static void test_ops_diagnostics_limits(void) {
    static struct zd_ops o;
    uint32_t i;
    zd_test_current = "ops_diagnostics_limits";
    {
        zd_ops_init(&o, 0);
        ZD_CHECK_EQ(zd_ops_diag_size(&o), 0U);
        ZD_CHECK(zd_ops_diag_text(&o) != 0);
        ZD_CHECK_OK(zd_ops_diag_append(&o, "boot: session started"));
        ZD_CHECK_EQ(zd_ops_diag_size(&o), 22U);
        ZD_CHECK(strstr(zd_ops_diag_text(&o), "session started") != 0);
        /* The store is bounded: appending more than the cap trims the oldest
         * lines from the front and stays under the limit. */
        for (i = 0; i < 60; ++i) {
            char line[48];
            memset(line, 0, sizeof(line));
            line[0] = 'l';
            line[1] = 'o';
            line[2] = 'g';
            line[3] = ' ';
            line[4] = (char)('0' + (i % 10));
            line[5] = (char)('a' + (i % 26));
            ZD_CHECK_OK(zd_ops_diag_append(&o, line));
            ZD_CHECK(zd_ops_diag_size(&o) < ZD_OPS_DIAG_CAP);
        }
        ZD_CHECK(o.diag_trimmed > 0U);
        ZD_CHECK(zd_ops_diag_size(&o) <= o.diag_cap);
        /* The most recent line is always retained intact. */
        ZD_CHECK(strstr(zd_ops_diag_text(&o), "log 9") != 0);
        /* A single line larger than the whole store is refused cleanly. */
        {
            char huge[ZD_OPS_DIAG_CAP + 8];
            memset(huge, 'x', sizeof(huge) - 1);
            huge[sizeof(huge) - 1] = 0;
            ZD_CHECK_EQ(zd_ops_diag_append(&o, huge), OPS_ENOSPC);
        }
        ZD_CHECK_EQ(zd_ops_diag_append(&o, ""), OPS_EINVAL);
        ZD_CHECK_EQ(zd_ops_diag_append(&o, 0), OPS_EINVAL);
        ZD_CHECK(zd_ops_diag_size(&o) <= o.diag_cap);
    }
}

static void test_ops_support_bundle_format(void) {
    static struct zd_ops o;
    char out[ZD_OPS_BUNDLE_CAP];
    uint32_t id = 0;
    zd_test_current = "ops_support_bundle_format";
    {
        zd_ops_init(&o, 0);
        ZD_CHECK_OK(zd_ops_register(&o, "compositor", ZD_OPS_RESTART_ON_FAILURE,
                                    3, &id));
        ZD_CHECK_OK(zd_ops_set_health(&o, id, ZD_OPS_HEALTH_DEGRADED));
        ZD_CHECK_OK(zd_ops_diag_append(&o, "compositor: vblank timeout"));
        ZD_CHECK_OK(zd_ops_support_bundle(&o, out, sizeof(out)));
        /* Versioned, self-describing bundle with per-service state. */
        ZD_CHECK(strstr(out, "ZEROOS-SUPPORT-BUNDLE v1") != 0);
        ZD_CHECK(strstr(out, "diag_bytes=") != 0);
        ZD_CHECK(strstr(out, "trace_rate_pct=0") != 0);
        ZD_CHECK(strstr(out, "service=compositor state=degraded") != 0);
        ZD_CHECK(strstr(out, "restarts=") != 0);
        ZD_CHECK(strstr(out, "giveups=0") != 0);
        ZD_CHECK(strstr(out, "trips=0") != 0);
        ZD_CHECK_EQ(o.stats.bundles, 1U);
        /* Deterministic: the same state produces byte-identical bundles. */
        {
            char out2[ZD_OPS_BUNDLE_CAP];
            ZD_CHECK_OK(zd_ops_support_bundle(&o, out2, sizeof(out2)));
            ZD_CHECK(strcmp(out, out2) == 0);
        }
        /* Too-small buffer fails closed, does not truncate silently. */
        ZD_CHECK_EQ(zd_ops_support_bundle(&o, out, 8), OPS_ENOSPC);
        ZD_CHECK_EQ(zd_ops_support_bundle(&o, 0, 100), OPS_EINVAL);
        ZD_CHECK_EQ(zd_ops_support_bundle(&o, out, 0), OPS_EINVAL);
    }
}

static void test_ops_reproducible_bug_report(void) {
    static struct zd_ops o, again;
    char out[ZD_OPS_BUNDLE_CAP];
    uint32_t id = 0;
    zd_test_current = "ops_reproducible_bug_report";
    {
        zd_ops_init(&o, 1);
        ZD_CHECK_OK(zd_ops_register(&o, "shell", ZD_OPS_RESTART_ON_FAILURE, 2,
                                    &id));
        ZD_CHECK_OK(zd_ops_watchdog_set(&o, id, 2 * SEC));
        ZD_CHECK_OK(zd_ops_set_health(&o, id, ZD_OPS_HEALTH_READY));
        ZD_CHECK_OK(zd_ops_note_heartbeat(&o, id, 10 * SEC));
        ZD_CHECK_EQ(zd_ops_watchdog_check(&o, id, 20 * SEC), 1);
        ZD_CHECK_OK(zd_ops_trace_set(&o, 50));
        ZD_CHECK_EQ(zd_ops_trace_decide(&o), 1);
        ZD_CHECK_EQ(zd_ops_trace_decide(&o), 0);
        ZD_CHECK_OK(zd_ops_diag_append(&o, "shell: watchdog trip at tick 20"));
        ZD_CHECK_OK(zd_ops_bug_report(&o, out, sizeof(out)));
        /* The capture carries deterministic counters and the diagnostics
         * tail, and contains no wall-clock or address material. */
        ZD_CHECK(strstr(out, "ZEROOS-BUG-REPORT v1") != 0);
        ZD_CHECK(strstr(out, "debug_build=1") != 0);
        ZD_CHECK(strstr(out, "trace_events=2") != 0);
        ZD_CHECK(strstr(out, "trace_sampled=1") != 0);
        ZD_CHECK(strstr(out, "watchdog_escalations=1") != 0);
        ZD_CHECK(strstr(out, "diag=shell: watchdog trip at tick 20") != 0);
        ZD_CHECK_EQ(o.stats.bug_reports, 1U);
        /* Reproducible: replaying the same sequence reproduces the same
         * report byte-for-byte. */
        zd_ops_init(&again, 1);
        ZD_CHECK_OK(zd_ops_register(&again, "shell",
                                    ZD_OPS_RESTART_ON_FAILURE, 2, &id));
        ZD_CHECK_OK(zd_ops_watchdog_set(&again, id, 2 * SEC));
        ZD_CHECK_OK(zd_ops_set_health(&again, id, ZD_OPS_HEALTH_READY));
        ZD_CHECK_OK(zd_ops_note_heartbeat(&again, id, 10 * SEC));
        ZD_CHECK_EQ(zd_ops_watchdog_check(&again, id, 20 * SEC), 1);
        ZD_CHECK_OK(zd_ops_trace_set(&again, 50));
        ZD_CHECK_EQ(zd_ops_trace_decide(&again), 1);
        ZD_CHECK_EQ(zd_ops_trace_decide(&again), 0);
        ZD_CHECK_OK(zd_ops_diag_append(&again,
                                       "shell: watchdog trip at tick 20"));
        {
            char out2[ZD_OPS_BUNDLE_CAP];
            ZD_CHECK_OK(zd_ops_bug_report(&again, out2, sizeof(out2)));
            ZD_CHECK(strcmp(out, out2) == 0);
        }
        ZD_CHECK_EQ(zd_ops_bug_report(&o, out, 10), OPS_ENOSPC);
        ZD_CHECK_EQ(zd_ops_bug_report(&o, 0, 100), OPS_EINVAL);
    }
}

void zd_test_observability_suite(void) {
    printf(" suite: observability-operations\n");
    ZD_RUN(test_ops_service_health_states);
    ZD_RUN(test_ops_startup_dependency_graph);
    ZD_RUN(test_ops_restart_policy);
    ZD_RUN(test_ops_crash_loop_backoff);
    ZD_RUN(test_ops_watchdog_policy);
    ZD_RUN(test_ops_liveness_readiness);
    ZD_RUN(test_ops_resource_leak_detector);
    ZD_RUN(test_ops_latency_histograms);
    ZD_RUN(test_ops_trace_sampling);
    ZD_RUN(test_ops_diagnostics_limits);
    ZD_RUN(test_ops_support_bundle_format);
    ZD_RUN(test_ops_reproducible_bug_report);
}
