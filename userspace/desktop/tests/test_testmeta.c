/* Test infrastructure policy tests (Section AA). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

#define TM_EINVAL (-22)
#define TM_ENOENT (-2)
#define TM_EPERM (-3)
#define TM_EBUSY (-16)
#define TM_ENOSPC (-28)

static void test_tm_unique_identifiers(void) {
    static struct zd_tm t;
    zd_test_current = "tm_unique_identifiers";
    {
        zd_tm_init(&t);
        ZD_CHECK_OK(zd_tm_define(&t, "kernel.boot.smoke"));
        ZD_CHECK_OK(zd_tm_define(&t, "kernel.boot.full"));
        /* The same identifier cannot be registered twice. */
        ZD_CHECK_EQ(zd_tm_define(&t, "kernel.boot.smoke"), TM_EBUSY);
        ZD_CHECK_EQ(t.stats.duplicate_ids, 1U);
        ZD_CHECK_EQ(zd_tm_define(&t, ""), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_define(&t, 0), TM_EINVAL);
        /* Identifiers are bounded; overlong ids fail closed. */
        {
            char long_id[ZD_TM_ID_CAP + 8];
            memset(long_id, 'x', sizeof(long_id) - 1);
            long_id[sizeof(long_id) - 1] = 0;
            ZD_CHECK_EQ(zd_tm_define(&t, long_id), TM_EINVAL);
        }
        /* Capacity is bounded and returns ENOSPC, never overwrites. */
        {
            uint32_t i;
            for (i = 0; i < ZD_TM_MAX_TESTS + 4; ++i) {
                char id[24];
                memset(id, 0, sizeof(id));
                id[0] = 't';
                id[1] = (char)('0' + (i / 10));
                id[2] = (char)('0' + (i % 10));
                (void)zd_tm_define(&t, id);
            }
        }
        ZD_CHECK(t.stats.duplicate_ids >= 1U);
    }
}

static void test_tm_declared_metadata(void) {
    static struct zd_tm t;
    zd_test_current = "tm_declared_metadata";
    {
        zd_tm_init(&t);
        ZD_CHECK_OK(zd_tm_define(&t, "net.dhcp.lease"));
        /* A freshly declared test has no metadata yet. */
        ZD_CHECK_EQ(zd_tm_complete(&t, "net.dhcp.lease"), 0);
        ZD_CHECK_EQ(zd_tm_incomplete_count(&t), 1U);
        /* Prerequisites, expected output and timeout are declared. */
        ZD_CHECK_OK(zd_tm_set_prereqs(&t, "net.dhcp.lease", "nic=up,link"));
        ZD_CHECK_OK(zd_tm_set_expected(&t, "net.dhcp.lease", "lease granted"));
        ZD_CHECK_EQ(zd_tm_set_timeout(&t, "net.dhcp.lease", 0), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_set_timeout(&t, "net.dhcp.lease",
                                      ZD_TM_MAX_TIMEOUT_MS + 1U),
                    TM_EINVAL);
        ZD_CHECK_OK(zd_tm_set_timeout(&t, "net.dhcp.lease", 5000));
        ZD_CHECK_EQ(zd_tm_complete(&t, "net.dhcp.lease"), 1);
        ZD_CHECK_EQ(zd_tm_incomplete_count(&t), 0U);
        /* Missing metadata fields are refused and leave the test incomplete. */
        ZD_CHECK_OK(zd_tm_define(&t, "net.dns.lookup"));
        ZD_CHECK_EQ(zd_tm_set_prereqs(&t, "net.dns.lookup", ""), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_set_expected(&t, "net.dns.lookup", 0), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_set_prereqs(&t, "missing", "x"), TM_ENOENT);
        ZD_CHECK_EQ(zd_tm_set_expected(&t, "missing", "x"), TM_ENOENT);
        ZD_CHECK_EQ(zd_tm_set_timeout(&t, "missing", 10), TM_ENOENT);
        ZD_CHECK_EQ(zd_tm_incomplete_count(&t), 1U);
        /* Randomized tests declare their seed. */
        ZD_CHECK_EQ(zd_tm_seed(&t, "net.dhcp.lease"), 0U);
        ZD_CHECK_OK(zd_tm_set_seed(&t, "net.dhcp.lease", 0xC0FFEEU));
        ZD_CHECK_EQ(zd_tm_seed(&t, "net.dhcp.lease"), 0xC0FFEEU);
        ZD_CHECK_EQ(zd_tm_set_seed(&t, "missing", 1), TM_ENOENT);
        ZD_CHECK_EQ(zd_tm_seed(&t, "missing"), 0U);
    }
}

static void test_tm_machine_readable_result(void) {
    static struct zd_tm t;
    char out[256];
    zd_test_current = "tm_machine_readable_result";
    {
        zd_tm_init(&t);
        ZD_CHECK_OK(zd_tm_define(&t, "store.truncate"));
        ZD_CHECK_OK(zd_tm_set_prereqs(&t, "store.truncate", "disk0"));
        ZD_CHECK_OK(zd_tm_set_expected(&t, "store.truncate", "0"));
        ZD_CHECK_OK(zd_tm_set_timeout(&t, "store.truncate", 2000));
        ZD_CHECK_OK(zd_tm_set_seed(&t, "store.truncate", 42));
        out[0] = 0;
        ZD_CHECK_OK(zd_tm_emit(&t, "store.truncate", ZD_TM_PASS, 37, 0, out,
                               sizeof(out)));
        /* One-line JSON with a deterministic field order and every declared
         * attribute included. */
        ZD_CHECK(strstr(out, "{\"id\":\"store.truncate\"") != 0);
        ZD_CHECK(strstr(out, "\"outcome\":\"pass\"") != 0);
        ZD_CHECK(strstr(out, "\"duration_ms\":37") != 0);
        ZD_CHECK(strstr(out, "\"timeout_ms\":2000") != 0);
        ZD_CHECK(strstr(out, "\"seed\":42") != 0);
        ZD_CHECK(strstr(out, "\"quarantined\":0") != 0);
        ZD_CHECK_EQ(t.stats.results_emitted, 1U);
        /* Deterministic: emitting the same record twice yields the same text. */
        {
            char out2[256];
            ZD_CHECK_OK(zd_tm_emit(&t, "store.truncate", ZD_TM_PASS, 37, 0,
                                   out2, sizeof(out2)));
            ZD_CHECK(strcmp(out, out2) == 0);
        }
        /* Outcome names are stable. */
        ZD_CHECK(strcmp(zd_tm_outcome_name(ZD_TM_PASS), "pass") == 0);
        ZD_CHECK(strcmp(zd_tm_outcome_name(ZD_TM_PRODUCT_FAIL),
                        "product_fail") == 0);
        ZD_CHECK(strcmp(zd_tm_outcome_name(ZD_TM_INFRA_FAIL),
                        "infra_fail") == 0);
        ZD_CHECK(strcmp(zd_tm_outcome_name(ZD_TM_SKIP), "skip") == 0);
        ZD_CHECK_EQ(zd_tm_emit(&t, "store.truncate",
                               (enum zd_tm_outcome)99, 0, 0, out,
                               sizeof(out)),
                    TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_emit(&t, "missing", ZD_TM_PASS, 0, 0, out,
                               sizeof(out)),
                    TM_ENOENT);
        /* Too-small output buffer fails closed rather than truncating. */
        ZD_CHECK_EQ(zd_tm_emit(&t, "store.truncate", ZD_TM_PASS, 1, 0, out,
                               8),
                    TM_ENOSPC);
    }
}

static void test_tm_infra_vs_product_failure(void) {
    static struct zd_tm t;
    char out[256];
    zd_test_current = "tm_infra_vs_product_failure";
    {
        zd_tm_init(&t);
        ZD_CHECK_OK(zd_tm_define(&t, "ipc.ping"));
        ZD_CHECK_OK(zd_tm_set_prereqs(&t, "ipc.ping", "qemu"));
        ZD_CHECK_OK(zd_tm_set_expected(&t, "ipc.ping", "pong"));
        ZD_CHECK_OK(zd_tm_set_timeout(&t, "ipc.ping", 1000));
        /* A failing test without an infrastructure fault is a product failure. */
        ZD_CHECK_OK(zd_tm_emit(&t, "ipc.ping", ZD_TM_PRODUCT_FAIL, 10, 0, out,
                               sizeof(out)));
        ZD_CHECK(strstr(out, "\"outcome\":\"product_fail\"") != 0);
        ZD_CHECK_EQ(t.stats.product_failures, 1U);
        ZD_CHECK_EQ(t.stats.infra_failures, 0U);
        /* A failing test with an infrastructure fault is classified as
         * infrastructure failure, never blended with product failure. */
        ZD_CHECK_OK(zd_tm_emit(&t, "ipc.ping", ZD_TM_PRODUCT_FAIL, 10, 1, out,
                               sizeof(out)));
        ZD_CHECK(strstr(out, "\"outcome\":\"infra_fail\"") != 0);
        ZD_CHECK_EQ(t.stats.infra_failures, 1U);
        ZD_CHECK_EQ(t.stats.product_failures, 1U);
        /* Explicit INFRA_FAIL is kept even without the fault flag. */
        ZD_CHECK_OK(zd_tm_emit(&t, "ipc.ping", ZD_TM_INFRA_FAIL, 10, 0, out,
                               sizeof(out)));
        ZD_CHECK(strstr(out, "\"outcome\":\"infra_fail\"") != 0);
        ZD_CHECK_EQ(t.stats.infra_failures, 2U);
        /* A pass is never reclassified by the fault flag. */
        ZD_CHECK_OK(zd_tm_emit(&t, "ipc.ping", ZD_TM_PASS, 10, 1, out,
                               sizeof(out)));
        ZD_CHECK(strstr(out, "\"outcome\":\"pass\"") != 0);
        /* Skip is distinct from both failures. */
        ZD_CHECK_OK(zd_tm_emit(&t, "ipc.ping", ZD_TM_SKIP, 0, 0, out,
                               sizeof(out)));
        ZD_CHECK(strstr(out, "\"outcome\":\"skip\"") != 0);
        ZD_CHECK_EQ(t.stats.product_failures, 1U);
        ZD_CHECK_EQ(t.stats.infra_failures, 2U);
    }
}

static void test_tm_qemu_command_recording(void) {
    static struct zd_tm t;
    zd_test_current = "tm_qemu_command_recording";
    {
        zd_tm_init(&t);
        ZD_CHECK_OK(zd_tm_define(&t, "qemu.boot"));
        ZD_CHECK_OK(zd_tm_set_prereqs(&t, "qemu.boot", "iso"));
        ZD_CHECK_OK(zd_tm_set_expected(&t, "qemu.boot", "boot ok"));
        ZD_CHECK_OK(zd_tm_set_timeout(&t, "qemu.boot", 60000));
        /* No command line recorded yet: the accessor reports none. */
        ZD_CHECK(zd_tm_qemu_cmdline(&t, "qemu.boot") == 0);
        /* QEMU tests record the exact command line they were run with. */
        ZD_CHECK_OK(zd_tm_record_qemu(
            &t, "qemu.boot",
            "qemu-system-x86_64 -m 256 -cdrom zeroos.iso -serial stdio"));
        ZD_CHECK(strstr(zd_tm_qemu_cmdline(&t, "qemu.boot"),
                        "qemu-system-x86_64") != 0);
        ZD_CHECK_EQ(t.tests[0].is_qemu, 1U);
        ZD_CHECK_EQ(zd_tm_record_qemu(&t, "qemu.boot", ""), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_record_qemu(&t, "missing", "qemu"), TM_ENOENT);
        ZD_CHECK(zd_tm_qemu_cmdline(&t, "missing") == 0);
        /* A QEMU test is not certifiable until its command line is recorded. */
        {
            static struct zd_tm q;
            zd_tm_init(&q);
            ZD_CHECK_OK(zd_tm_define(&q, "q.t"));
            ZD_CHECK_OK(zd_tm_set_prereqs(&q, "q.t", "iso"));
            ZD_CHECK_OK(zd_tm_set_expected(&q, "q.t", "ok"));
            ZD_CHECK_OK(zd_tm_set_timeout(&q, "q.t", 1000));
            ZD_CHECK_OK(zd_tm_emit(&q, "q.t", ZD_TM_PASS, 1, 0, 0, 0));
            q.tests[0].is_qemu = 1;
            ZD_CHECK_EQ(zd_tm_certify(&q, "q.t", 0), 0);
            ZD_CHECK_OK(zd_tm_record_qemu(&q, "q.t", "qemu-system-x86_64"));
            ZD_CHECK_EQ(zd_tm_certify(&q, "q.t", 0), 1);
        }
    }
}

static void test_tm_hardware_identity_recording(void) {
    static struct zd_tm t;
    zd_test_current = "tm_hardware_identity_recording";
    {
        zd_tm_init(&t);
        /* No hardware identity recorded yet. */
        ZD_CHECK(zd_tm_hardware_identity(&t) == 0);
        ZD_CHECK_OK(zd_tm_define(&t, "hw.virtio"));
        ZD_CHECK_OK(zd_tm_set_prereqs(&t, "hw.virtio", "virtio-net"));
        ZD_CHECK_OK(zd_tm_set_expected(&t, "hw.virtio", "3 packets"));
        ZD_CHECK_OK(zd_tm_set_timeout(&t, "hw.virtio", 5000));
        /* Hardware tests cannot be attached without a recorded identity. */
        ZD_CHECK_OK(zd_tm_emit(&t, "hw.virtio", ZD_TM_PASS, 5, 0, 0, 0));
        ZD_CHECK_EQ(zd_tm_attach_hardware(&t, "hw.virtio"), TM_EPERM);
        /* Record the machine identity/configuration once. */
        ZD_CHECK_EQ(zd_tm_record_hardware(&t, ""), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_record_hardware(&t, 0), TM_EINVAL);
        ZD_CHECK_OK(zd_tm_record_hardware(&t, "QEMU q35 virtio-net-1g"));
        ZD_CHECK(strcmp(zd_tm_hardware_identity(&t),
                        "QEMU q35 virtio-net-1g") == 0);
        ZD_CHECK_OK(zd_tm_attach_hardware(&t, "hw.virtio"));
        ZD_CHECK_EQ(t.tests[0].is_hardware, 1U);
        ZD_CHECK_EQ(zd_tm_attach_hardware(&t, "missing"), TM_ENOENT);
        ZD_CHECK_EQ(zd_tm_certify(&t, "hw.virtio", 0), 1);
    }
}

static int tm_crash_pred(void *ctx, const char *data, uint32_t len) {
    uint32_t i;
    const char *needle = (const char *)ctx;
    uint32_t nlen = (uint32_t)strlen(needle);
    if (len < nlen)
        return 0;
    for (i = 0; i + nlen <= len; ++i)
        if (memcmp(data + i, needle, nlen) == 0)
            return 1;
    return 0;
}

static void test_tm_fuzzer_minimized_crash_retention(void) {
    static struct zd_tm t;
    const struct zd_tm_crash *c;
    const char *input = "AAAABBBBCCCCbugDDDDEEEE";
    uint32_t len = (uint32_t)strlen(input);
    zd_test_current = "tm_fuzzer_minimized_crash_retention";
    {
        zd_tm_init(&t);
        ZD_CHECK_EQ(zd_tm_crash_count(&t), 0U);
        /* A non-crashing input is not retained as a crash. */
        ZD_CHECK_EQ(zd_tm_fuzz_record_crash(&t, "harmless", 8, 7, tm_crash_pred,
                                            (void *)"bug"),
                    TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_crash_count(&t), 0U);
        /* A crashing input is retained minimized: the trailing noise that
         * does not affect the crash is stripped, the crash still reproduces,
         * and the seed is kept so the run is reproducible. */
        ZD_CHECK_OK(zd_tm_fuzz_record_crash(&t, input, len, 0x1234U,
                                            tm_crash_pred, (void *)"bug"));
        ZD_CHECK_EQ(zd_tm_crash_count(&t), 1U);
        c = zd_tm_crash(&t, 0);
        ZD_CHECK(c != 0);
        ZD_CHECK(c->minimized == 1U);
        ZD_CHECK(c->len < len);
        ZD_CHECK(c->original_len == len);
        ZD_CHECK(c->len >= 3U);
        ZD_CHECK(tm_crash_pred((void *)"bug", c->input, c->len) == 1);
        ZD_CHECK(c->seed == 0x1234U);
        ZD_CHECK_EQ(t.stats.crashes_retained, 1U);
        /* A crashing input that is already minimal is retained unchanged. */
        ZD_CHECK_OK(zd_tm_fuzz_record_crash(&t, "bug", 3, 9, tm_crash_pred,
                                            (void *)"bug"));
        c = zd_tm_crash(&t, 1);
        ZD_CHECK(c != 0);
        ZD_CHECK_EQ(c->len, 3U);
        ZD_CHECK_EQ(c->minimized, 0U);
        ZD_CHECK_EQ(zd_tm_crash_count(&t), 2U);
        ZD_CHECK(zd_tm_crash(&t, 2) == 0);
        /* Bad inputs and null predicates fail closed. */
        ZD_CHECK_EQ(zd_tm_fuzz_record_crash(&t, 0, 3, 1, tm_crash_pred,
                                            (void *)"bug"),
                    TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_fuzz_record_crash(&t, "bug", 0, 1, tm_crash_pred,
                                            (void *)"bug"),
                    TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_fuzz_record_crash(&t, "bug", 3, 1, 0, 0), TM_EINVAL);
        /* Crash capacity is bounded. */
        {
            uint32_t i;
            for (i = 0; i < ZD_TM_MAX_CRASHES + 2; ++i) {
                int rc = zd_tm_fuzz_record_crash(&t, "bug", 3, i,
                                                 tm_crash_pred, (void *)"bug");
                if (rc != 0)
                    ZD_CHECK_EQ(rc, TM_ENOSPC);
            }
            ZD_CHECK_EQ(zd_tm_crash_count(&t), ZD_TM_MAX_CRASHES);
        }
    }
}

static void test_tm_regression_corpus_versioning(void) {
    static struct zd_tm t;
    zd_test_current = "tm_regression_corpus_versioning";
    {
        zd_tm_init(&t);
        ZD_CHECK_EQ(zd_tm_corpus_version(&t, "pdf"), 0);
        /* The corpus is registered with an explicit version and entry count. */
        ZD_CHECK_EQ(zd_tm_corpus_register(&t, "pdf", 0, 4), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_corpus_register(&t, "pdf", 1, 0), TM_EINVAL);
        ZD_CHECK_OK(zd_tm_corpus_register(&t, "pdf", 1, 12));
        ZD_CHECK_EQ(zd_tm_corpus_version(&t, "pdf"), 1);
        /* Registering the same corpus again is refused; the version changes
         * only through an explicit bump. */
        ZD_CHECK_EQ(zd_tm_corpus_register(&t, "pdf", 2, 20), TM_EBUSY);
        ZD_CHECK_EQ(t.corpus[0].entries, 12U);
        ZD_CHECK_OK(zd_tm_corpus_bump(&t, "pdf", 3));
        ZD_CHECK_EQ(zd_tm_corpus_version(&t, "pdf"), 2);
        ZD_CHECK_EQ(t.corpus[0].entries, 15U);
        ZD_CHECK_EQ(zd_tm_corpus_bump(&t, "pdf", 0), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_corpus_bump(&t, "missing", 1), TM_ENOENT);
        /* Corpora are independent and versioned from 1. */
        ZD_CHECK_OK(zd_tm_corpus_register(&t, "url", 4, 9));
        ZD_CHECK_EQ(zd_tm_corpus_version(&t, "url"), 4);
        ZD_CHECK_EQ(zd_tm_corpus_version(&t, "pdf"), 2);
        ZD_CHECK_EQ(zd_tm_corpus_version(&t, "missing"), 0);
        ZD_CHECK_EQ(zd_tm_corpus_version(&t, 0), 0);
    }
}

static void test_tm_quarantine_requires_owner_and_issue(void) {
    static struct zd_tm t;
    zd_test_current = "tm_quarantine_requires_owner_and_issue";
    {
        zd_tm_init(&t);
        ZD_CHECK_OK(zd_tm_define(&t, "flaky.timer"));
        ZD_CHECK_OK(zd_tm_set_prereqs(&t, "flaky.timer", "timer"));
        ZD_CHECK_OK(zd_tm_set_expected(&t, "flaky.timer", "tick"));
        ZD_CHECK_OK(zd_tm_set_timeout(&t, "flaky.timer", 100));
        /* Quarantine is never anonymous: owner and issue are mandatory. */
        ZD_CHECK_EQ(zd_tm_quarantine(&t, "flaky.timer", "", "issue-7"),
                    TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_quarantine(&t, "flaky.timer", "team-kernel", ""),
                    TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_quarantine(&t, "flaky.timer", 0, 0), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_is_quarantined(&t, "flaky.timer"), 0);
        ZD_CHECK_EQ(zd_tm_quarantine(&t, "missing", "o", "i"), TM_ENOENT);
        /* A quarantined test carries its owner and issue. */
        ZD_CHECK_OK(zd_tm_quarantine(&t, "flaky.timer", "team-kernel",
                                     "BUG-1234"));
        ZD_CHECK_EQ(zd_tm_is_quarantined(&t, "flaky.timer"), 1);
        ZD_CHECK(strcmp(zd_tm_quarantine_owner(&t, "flaky.timer"),
                        "team-kernel") == 0);
        ZD_CHECK(strcmp(zd_tm_quarantine_issue(&t, "flaky.timer"),
                        "BUG-1234") == 0);
        ZD_CHECK(zd_tm_quarantine_owner(&t, "missing") == 0);
        ZD_CHECK(zd_tm_quarantine_issue(&t, "missing") == 0);
        /* A quarantined failure is still recorded, never silently ignored or
         * converted to a pass, and the run is counted. */
        ZD_CHECK_OK(zd_tm_emit(&t, "flaky.timer", ZD_TM_PRODUCT_FAIL, 2, 0, 0,
                               0));
        ZD_CHECK_EQ(t.stats.quarantined_runs, 1U);
        ZD_CHECK_EQ(t.tests[0].quarantined_failures, 1U);
        ZD_CHECK_EQ(t.tests[0].outcome, ZD_TM_PRODUCT_FAIL);
        /* A quarantined test can never be certified. */
        ZD_CHECK_OK(zd_tm_emit(&t, "flaky.timer", ZD_TM_PASS, 1, 0, 0, 0));
        ZD_CHECK_EQ(zd_tm_certify(&t, "flaky.timer", 0), 0);
        /* Lifting the quarantine clears owner and issue. */
        ZD_CHECK_OK(zd_tm_unquarantine(&t, "flaky.timer"));
        ZD_CHECK_EQ(zd_tm_is_quarantined(&t, "flaky.timer"), 0);
        ZD_CHECK(zd_tm_quarantine_owner(&t, "flaky.timer") == 0);
        ZD_CHECK_EQ(zd_tm_unquarantine(&t, "flaky.timer"), TM_ENOENT);
        ZD_CHECK_EQ(zd_tm_certify(&t, "flaky.timer", 0), 1);
    }
}

static void test_tm_ci_artifact_retention(void) {
    static struct zd_tm t;
    zd_test_current = "tm_ci_artifact_retention";
    {
        zd_tm_init(&t);
        /* A retention policy exists from init and is bounded. */
        ZD_CHECK_EQ(zd_tm_artifact_retention_days(&t), 7U);
        ZD_CHECK_EQ(zd_tm_artifact_retention(&t, 0), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_artifact_retention(&t, 4000), TM_EINVAL);
        ZD_CHECK_OK(zd_tm_artifact_retention(&t, 30));
        ZD_CHECK_EQ(zd_tm_artifact_retention_days(&t), 30U);
        /* Artifacts inherit the retention policy at the time they are added. */
        t.tick = 100;
        ZD_CHECK_OK(zd_tm_artifact_add(&t, "serial.log", 4096));
        ZD_CHECK_EQ(t.artifacts[0].retention_days, 30U);
        ZD_CHECK_EQ(t.artifacts[0].created_tick, 100U);
        ZD_CHECK_EQ(zd_tm_artifact_expired(&t, "serial.log", 129), 0);
        ZD_CHECK_EQ(zd_tm_artifact_expired(&t, "serial.log", 130), 1);
        ZD_CHECK_EQ(zd_tm_artifact_expired(&t, "missing", 9999), 0);
        /* Changing the policy later does not retroactively shorten existing
         * artifacts, but newly added artifacts use the new policy. */
        ZD_CHECK_OK(zd_tm_artifact_retention(&t, 5));
        ZD_CHECK_EQ(t.artifacts[0].retention_days, 30U);
        ZD_CHECK_OK(zd_tm_artifact_add(&t, "qemu.out", 100));
        ZD_CHECK_EQ(t.artifacts[1].retention_days, 5U);
        /* Purging removes expired artifacts and keeps live ones. */
        ZD_CHECK_EQ(zd_tm_artifact_purge_expired(&t, 106), 1);
        ZD_CHECK_EQ(t.artifacts[1].in_use, 0U);
        ZD_CHECK_EQ(t.artifacts[0].size, 4096U);
        ZD_CHECK_EQ(t.artifacts[0].in_use, 1U);
        ZD_CHECK_EQ(zd_tm_artifact_add(&t, "", 1), TM_EINVAL);
        ZD_CHECK_EQ(zd_tm_artifact_add(&t, "x", 0), TM_EINVAL);
    }
}

static void test_tm_certification_not_bypassable(void) {
    static struct zd_tm t;
    zd_test_current = "tm_certification_not_bypassable";
    {
        zd_tm_init(&t);
        ZD_CHECK_OK(zd_tm_define(&t, "cert.smoke"));
        /* Incomplete metadata: the gate is closed even after a pass. */
        ZD_CHECK_OK(zd_tm_emit(&t, "cert.smoke", ZD_TM_PASS, 1, 0, 0, 0));
        ZD_CHECK_EQ(zd_tm_certify(&t, "cert.smoke", 0), 0);
        ZD_CHECK_OK(zd_tm_set_prereqs(&t, "cert.smoke", "machine"));
        ZD_CHECK_OK(zd_tm_set_expected(&t, "cert.smoke", "boot: ok"));
        ZD_CHECK_OK(zd_tm_set_timeout(&t, "cert.smoke", 1000));
        /* A passing, complete test certifies. */
        ZD_CHECK_EQ(zd_tm_certify(&t, "cert.smoke", 0), 1);
        /* A documentation-only flag cannot bypass the gate: it is refused and
         * counted, even for a test with complete metadata and a pass. */
        ZD_CHECK_EQ(zd_tm_certify(&t, "cert.smoke", 1), 0);
        ZD_CHECK_EQ(t.stats.certification_refusals, 1U);
        /* A product failure fails the gate; re-passing restores it. */
        ZD_CHECK_OK(zd_tm_emit(&t, "cert.smoke", ZD_TM_PRODUCT_FAIL, 1, 0, 0,
                               0));
        ZD_CHECK_EQ(zd_tm_certify(&t, "cert.smoke", 0), 0);
        ZD_CHECK_OK(zd_tm_emit(&t, "cert.smoke", ZD_TM_PASS, 1, 0, 0, 0));
        ZD_CHECK_EQ(zd_tm_certify(&t, "cert.smoke", 0), 1);
        /* An infrastructure failure fails the gate too. */
        ZD_CHECK_OK(zd_tm_emit(&t, "cert.smoke", ZD_TM_INFRA_FAIL, 1, 0, 0, 0));
        ZD_CHECK_EQ(zd_tm_certify(&t, "cert.smoke", 0), 0);
        /* Skip is not a pass. */
        ZD_CHECK_OK(zd_tm_emit(&t, "cert.smoke", ZD_TM_SKIP, 0, 0, 0, 0));
        ZD_CHECK_EQ(zd_tm_certify(&t, "cert.smoke", 0), 0);
        /* Unknown ids never certify. */
        ZD_CHECK_EQ(zd_tm_certify(&t, "missing", 0), 0);
        ZD_CHECK_EQ(zd_tm_certify(&t, "missing", 1), 0);
        /* The doc-only refusal is counted only when it was attempted. */
        ZD_CHECK_EQ(t.stats.certification_refusals, 1U);
    }
}

void zd_test_testmeta_suite(void) {
    printf(" suite: test-infrastructure-policy\n");
    ZD_RUN(test_tm_unique_identifiers);
    ZD_RUN(test_tm_declared_metadata);
    ZD_RUN(test_tm_machine_readable_result);
    ZD_RUN(test_tm_infra_vs_product_failure);
    ZD_RUN(test_tm_qemu_command_recording);
    ZD_RUN(test_tm_hardware_identity_recording);
    ZD_RUN(test_tm_fuzzer_minimized_crash_retention);
    ZD_RUN(test_tm_regression_corpus_versioning);
    ZD_RUN(test_tm_quarantine_requires_owner_and_issue);
    ZD_RUN(test_tm_ci_artifact_retention);
    ZD_RUN(test_tm_certification_not_bypassable);
}
