/* Formal invariants and proof-oriented checks tests (Section AB). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

#define INV_EINVAL (-22)
#define INV_ENOENT (-2)
#define INV_EPERM (-3)
#define INV_EBUSY (-16)

static int inv_true_pred(void *ctx) {
    (void)ctx;
    return 1;
}

static uint32_t inv_false_counter = 0;
static int inv_toggle_pred(void *ctx) {
    /* Each registered-invariant invocation flips the verdict: one of every
     * pair fails, so the violation count is half the checks. */
    (void)ctx;
    return (++inv_false_counter % 2U) == 0U;
}

static int inv_step_inc(uint32_t state, uint32_t *next) {
    if (state > 1000U)
        return -1;
    *next = state + 1U;
    return 0;
}

static int inv_step_fail(uint32_t state, uint32_t *next) {
    (void)state;
    *next = 0;
    return -1;
}

static int inv_post_le(uint32_t state) {
    return state <= 100U;
}

static int inv_post_always(uint32_t state) {
    (void)state;
    return 1;
}

static void test_inv_enumerate_domains(void) {
    static struct zd_inv v;
    zd_test_current = "inv_enumerate_domains";
    {
        uint32_t i;
        zd_inv_init(&v, 0);
        /* Every invariant domain is named and accepted. */
        for (i = 0; i < ZD_INV_DOMAIN_COUNT; ++i) {
            const char *name = zd_inv_domain_name((enum zd_inv_domain)i);
            ZD_CHECK(name != 0 && name[0] != 0);
            ZD_CHECK(strcmp(name, "invalid") != 0);
        }
        ZD_CHECK(strcmp(zd_inv_domain_name(ZD_INV_DOMAIN_SCHEDULER),
                        "scheduler") == 0);
        ZD_CHECK(strcmp(zd_inv_domain_name(ZD_INV_DOMAIN_ALLOCATOR),
                        "allocator") == 0);
        ZD_CHECK(strcmp(zd_inv_domain_name(ZD_INV_DOMAIN_PAGETABLE),
                        "pagetable") == 0);
        ZD_CHECK(strcmp(zd_inv_domain_name(ZD_INV_DOMAIN_REFCOUNT),
                        "refcount") == 0);
        ZD_CHECK(strcmp(zd_inv_domain_name(ZD_INV_DOMAIN_QUEUE), "queue") == 0);
        ZD_CHECK(strcmp(zd_inv_domain_name(ZD_INV_DOMAIN_FS_TXN),
                        "fs_txn") == 0);
        ZD_CHECK(strcmp(zd_inv_domain_name(ZD_INV_DOMAIN_IPC), "ipc") == 0);
        ZD_CHECK(strcmp(zd_inv_domain_name((enum zd_inv_domain)99),
                        "invalid") == 0);
        /* Enumeration registers an invariant under its domain. */
        ZD_CHECK_OK(zd_inv_enumerate(&v, "scheduler", "sched.no_starve",
                                     "every runnable task runs within N ticks",
                                     1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "scheduler", "sched.run_queue_bound",
                                     "run queue size never exceeds table",
                                     0));
        ZD_CHECK_EQ(zd_inv_count(&v, ZD_INV_DOMAIN_SCHEDULER), 2U);
        ZD_CHECK_EQ(zd_inv_count(&v, ZD_INV_DOMAIN_ALLOCATOR), 0U);
        /* Duplicate names and unknown domains fail closed. */
        ZD_CHECK_EQ(zd_inv_enumerate(&v, "scheduler", "sched.no_starve",
                                     "again", 0),
                    INV_EBUSY);
        ZD_CHECK_EQ(zd_inv_enumerate(&v, "nope", "x", "y", 0), INV_EINVAL);
        ZD_CHECK_EQ(zd_inv_enumerate(&v, "scheduler", "", "y", 0),
                    INV_EINVAL);
        ZD_CHECK_EQ(zd_inv_enumerate(&v, "scheduler", "x", "", 0),
                    INV_EINVAL);
        /* All seven domains can be populated. */
        ZD_CHECK_OK(zd_inv_enumerate(&v, "allocator", "alloc.no_overlap",
                                     "allocated ranges are disjoint", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "pagetable", "pt.mapped_coherent",
                                     "mapping implies frame ownership", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "refcount", "ref.balance",
                                     "refcount zero iff unreachable", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "queue", "queue.bounds",
                                     "head/tail/count stay consistent", 0));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "fs_txn", "txn.atomic",
                                     "txn visible all-or-nothing", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "ipc", "ipc.handshake_order",
                                     "reply only after grant", 0));
        for (i = 0; i < ZD_INV_DOMAIN_COUNT; ++i)
            ZD_CHECK_EQ(zd_inv_count(&v, (int)i), i == 0 ? 2U : 1U);
    }
}

static void test_inv_cheap_debug_assertions(void) {
    static struct zd_inv dbg, rel;
    zd_test_current = "inv_cheap_debug_assertions";
    {
        zd_inv_init(&dbg, 1);
        zd_inv_init(&rel, 0);
        ZD_CHECK_OK(zd_inv_enumerate(&dbg, "queue", "queue.bounds",
                                     "queue invariants hold", 0));
        ZD_CHECK_OK(zd_inv_enumerate(&rel, "queue", "queue.bounds",
                                     "queue invariants hold", 0));
        ZD_CHECK_EQ(dbg.debug_assertions, 1U);
        ZD_CHECK_EQ(rel.debug_assertions, 0U);
        /* Debug builds run the cheap assertion and record the result. */
        ZD_CHECK_EQ(zd_inv_debug_assert(&dbg, "queue.bounds", 1), 0);
        ZD_CHECK_EQ(dbg.stats.debug_assert_runs, 1U);
        ZD_CHECK_EQ(dbg.stats.checks, 1U);
        /* A failing debug assertion is a recorded violation. */
        ZD_CHECK_EQ(zd_inv_debug_assert(&dbg, "queue.bounds", 0), 1);
        ZD_CHECK_EQ(dbg.stats.violations, 1U);
        ZD_CHECK_EQ(zd_inv_violations(&dbg), 1U);
        ZD_CHECK_EQ(zd_inv_sound(&dbg), 0);
        /* Release builds do not run or claim debug assertions. */
        ZD_CHECK_EQ(zd_inv_debug_assert(&rel, "queue.bounds", 0), 0);
        ZD_CHECK_EQ(rel.stats.debug_assert_runs, 0U);
        ZD_CHECK_EQ(rel.stats.checks, 0U);
        ZD_CHECK_EQ(zd_inv_sound(&rel), 1);
        ZD_CHECK_EQ(zd_inv_debug_assert(&dbg, "missing", 1), INV_ENOENT);
        ZD_CHECK_EQ(zd_inv_check(&dbg, "missing", 1), INV_ENOENT);
    }
}

static void test_inv_executable_check_runs(void) {
    static struct zd_inv v;
    zd_test_current = "inv_executable_check_runs";
    {
        zd_inv_init(&v, 1);
        ZD_CHECK_OK(zd_inv_enumerate(&v, "allocator", "alloc.no_overlap",
                                     "disjoint", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "allocator", "alloc.size_nonzero",
                                     "no zero-sized alloc", 0));
        ZD_CHECK_EQ(zd_inv_check(&v, "alloc.no_overlap", 1), 0);
        ZD_CHECK_EQ(zd_inv_sound(&v), 1);
        ZD_CHECK_EQ(zd_inv_check(&v, "alloc.no_overlap", 0), 1);
        ZD_CHECK_EQ(zd_inv_sound(&v), 0);
        ZD_CHECK_EQ(v.stats.checks, 2U);
        ZD_CHECK_EQ(v.stats.violations, 1U);
        /* A violation is sticky until a fresh object: soundness is never
         * restored by a later pass alone on the violated invariant. */
        ZD_CHECK_EQ(zd_inv_check(&v, "alloc.no_overlap", 1), 0);
        ZD_CHECK_EQ(zd_inv_sound(&v), 0);
        /* run_all runs every registered invariant predicate. */
        zd_inv_init(&v, 0);
        ZD_CHECK_OK(zd_inv_enumerate(&v, "queue", "q1", "one", 0));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "queue", "q2", "two", 0));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "queue", "q3", "three", 0));
        ZD_CHECK_EQ(zd_inv_run_all(&v, inv_true_pred, 0), 0);
        ZD_CHECK_EQ(v.stats.checks, 3U);
        ZD_CHECK_EQ(zd_inv_sound(&v), 1);
        /* Alternating predicate: the violations are counted per invariant.
         * Three invariants at odd, even, odd ordinals: two violations. */
        inv_false_counter = 0;
        ZD_CHECK_EQ(zd_inv_run_all(&v, inv_toggle_pred, 0), 2);
        ZD_CHECK_EQ(v.stats.violations, 2U);
        ZD_CHECK_EQ(zd_inv_sound(&v), 0);
        ZD_CHECK_EQ(zd_inv_run_all(&v, 0, 0), INV_EINVAL);
        ZD_CHECK_EQ(zd_inv_run_all(0, inv_true_pred, 0), INV_EINVAL);
        ZD_CHECK_EQ(zd_inv_sound(0), 0);
    }
}

static void test_inv_model_protocol_checks(void) {
    static struct zd_inv v;
    zd_test_current = "inv_model_protocol_checks";
    {
        zd_inv_init(&v, 0);
        ZD_CHECK_OK(zd_inv_enumerate(&v, "queue", "model.inc",
                                     "counter model stays bounded", 0));
        /* A valid model runs every requested step and holds its postcondition
         * at every step. */
        ZD_CHECK_EQ(zd_inv_model_check(&v, "model.inc", 0, 50, inv_step_inc,
                                       inv_post_le),
                    0);
        ZD_CHECK_EQ(zd_inv_model_steps(&v), 50U);
        /* A postcondition failure is caught at the exact step and recorded. */
        ZD_CHECK_EQ(zd_inv_model_check(&v, "model.inc", 90, 20, inv_step_inc,
                                       inv_post_le),
                    1);
        ZD_CHECK_EQ(v.stats.model_failures, 1U);
        ZD_CHECK_EQ(v.stats.violations, 1U);
        ZD_CHECK_EQ(zd_inv_sound(&v), 0);
        /* A transition rejection stops the model and is a model failure. */
        ZD_CHECK_EQ(zd_inv_model_check(&v, "model.inc", 0, 10, inv_step_fail,
                                       inv_post_always),
                    1);
        ZD_CHECK_EQ(v.stats.model_failures, 2U);
        ZD_CHECK_EQ(zd_inv_model_check(&v, "model.inc", 0, 0, inv_step_inc,
                                       inv_post_always),
                    INV_EINVAL);
        ZD_CHECK_EQ(zd_inv_model_check(&v, "model.inc", 0, 10, 0, inv_post_le),
                    INV_EINVAL);
        ZD_CHECK_EQ(zd_inv_model_check(&v, "model.inc", 0, 10, inv_step_inc, 0),
                    INV_EINVAL);
    }
}

static void test_inv_protocol_state_machines(void) {
    static struct zd_inv v;
    uint32_t steps = 0;
    zd_test_current = "inv_protocol_state_machines";
    {
        zd_inv_init(&v, 0);
        /* Scheduler fairness model: round-robin over 4 tasks gives every task
         * equal service and no task is starved. */
        steps = 0;
        ZD_CHECK_EQ(zd_inv_model_scheduler_fairness(&steps), 0);
        ZD_CHECK_EQ(steps, 12U);
        /* Reference-count balance model: no underflow and no leak. */
        steps = 0;
        ZD_CHECK_EQ(zd_inv_model_refcount_balance(&steps), 0);
        ZD_CHECK_EQ(steps, 64U);
        /* IPC handshake model: request -> grant -> reply -> done strictly in
         * order, legal transition unique at every state. */
        steps = 0;
        ZD_CHECK_EQ(zd_inv_model_ipc_handshake(&steps), 0);
        ZD_CHECK_EQ(steps, 16U);
        /* Models accept a null step-count pointer (not required to use it). */
        ZD_CHECK_EQ(zd_inv_model_scheduler_fairness(0), 0);
        ZD_CHECK_EQ(zd_inv_model_refcount_balance(0), 0);
        ZD_CHECK_EQ(zd_inv_model_ipc_handshake(0), 0);
    }
}

static void test_inv_tested_vs_proven(void) {
    static struct zd_inv v;
    char summary[96];
    zd_test_current = "inv_tested_vs_proven";
    {
        zd_inv_init(&v, 0);
        ZD_CHECK_OK(zd_inv_enumerate(&v, "refcount", "ref.balance",
                                     "refcount zero iff unreachable", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "queue", "queue.bounds",
                                     "bounds consistent", 0));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "ipc", "ipc.handshake_order",
                                     "reply only after grant", 0));
        /* Newly enumerated invariants are TESTED, never silently proven. */
        ZD_CHECK_EQ(zd_inv_assurance_of(&v, "ref.balance"), ZD_INV_TESTED);
        ZD_CHECK_EQ(zd_inv_tested_count(&v), 3U);
        ZD_CHECK_EQ(zd_inv_proven_count(&v), 0U);
        /* Declaring a property proven without a proof on record is refused. */
        ZD_CHECK_EQ(zd_inv_declare_proven(&v, "ref.balance", 0), INV_EPERM);
        ZD_CHECK_EQ(zd_inv_assurance_of(&v, "ref.balance"), ZD_INV_TESTED);
        ZD_CHECK_EQ(zd_inv_proven_count(&v), 0U);
        /* With a proof on record the property is marked proven explicitly. */
        ZD_CHECK_OK(zd_inv_declare_proven(&v, "ref.balance", 1));
        ZD_CHECK_EQ(zd_inv_assurance_of(&v, "ref.balance"), ZD_INV_PROVEN);
        ZD_CHECK_EQ(zd_inv_proven_count(&v), 1U);
        ZD_CHECK_EQ(zd_inv_tested_count(&v), 2U);
        ZD_CHECK_EQ(zd_inv_declare_proven(&v, "missing", 1), INV_ENOENT);
        /* The summary states tested and proven counts explicitly. */
        summary[0] = 0;
        ZD_CHECK_OK(zd_inv_summary(&v, summary, sizeof(summary)));
        ZD_CHECK(strstr(summary, "invariants=3") != 0);
        ZD_CHECK(strstr(summary, "tested=2") != 0);
        ZD_CHECK(strstr(summary, "proven=1") != 0);
        ZD_CHECK_EQ(zd_inv_summary(&v, summary, 4), -22);
        ZD_CHECK_EQ(zd_inv_summary(0, summary, sizeof(summary)), INV_EINVAL);
        ZD_CHECK_EQ(zd_inv_summary(&v, 0, 10), INV_EINVAL);
    }
}

static void test_inv_full_catalogue_exercise(void) {
    static struct zd_inv v;
    zd_test_current = "inv_full_catalogue_exercise";
    {
        zd_inv_init(&v, 1);
        /* Enumerate at least one invariant per domain, all in tested state,
         * and assert each one passes its executable check. */
        ZD_CHECK_OK(zd_inv_enumerate(&v, "scheduler", "i.scheduler",
                                     "scheduler invariant", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "allocator", "i.allocator",
                                     "allocator invariant", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "pagetable", "i.pagetable",
                                     "page-table invariant", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "refcount", "i.refcount",
                                     "refcount invariant", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "queue", "i.queue",
                                     "queue invariant", 0));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "fs_txn", "i.fs_txn",
                                     "filesystem transaction invariant", 1));
        ZD_CHECK_OK(zd_inv_enumerate(&v, "ipc", "i.ipc", "IPC invariant", 1));
        ZD_CHECK_EQ(zd_inv_run_all(&v, inv_true_pred, 0), 0);
        ZD_CHECK_EQ(v.stats.checks, 7U);
        ZD_CHECK_EQ(zd_inv_sound(&v), 1);
        /* Every domain is represented and the catalogue total is exact. */
        {
            uint32_t i, total = 0;
            for (i = 0; i < ZD_INV_DOMAIN_COUNT; ++i) {
                ZD_CHECK_EQ(zd_inv_count(&v, (int)i), 1U);
                total += zd_inv_count(&v, (int)i);
            }
            ZD_CHECK_EQ(total, 7U);
        }
        /* Capacity is bounded: registration fails closed when full. */
        {
            uint32_t i;
            for (i = 0; i < ZD_INV_MAX_INVARIANTS + 4; ++i) {
                char name[24];
                memset(name, 0, sizeof(name));
                name[0] = 'x';
                name[1] = (char)('a' + (i % 26));
                name[2] = (char)('0' + (i / 26));
                (void)zd_inv_enumerate(&v, "queue", name, "extra", 0);
            }
        }
        ZD_CHECK(zd_inv_count(&v, ZD_INV_DOMAIN_QUEUE) <=
                 ZD_INV_MAX_INVARIANTS);
        /* A violated critical check leaves the catalogue unsound. */
        ZD_CHECK_EQ(zd_inv_check(&v, "i.scheduler", 0), 1);
        ZD_CHECK_EQ(zd_inv_sound(&v), 0);
    }
}

void zd_test_invariants_suite(void) {
    printf(" suite: formal-invariants\n");
    ZD_RUN(test_inv_enumerate_domains);
    ZD_RUN(test_inv_cheap_debug_assertions);
    ZD_RUN(test_inv_executable_check_runs);
    ZD_RUN(test_inv_model_protocol_checks);
    ZD_RUN(test_inv_protocol_state_machines);
    ZD_RUN(test_inv_tested_vs_proven);
    ZD_RUN(test_inv_full_catalogue_exercise);
}
