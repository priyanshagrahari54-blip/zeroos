/* ZEROOS Test Infrastructure Policy (Section AA).
 *
 * Closes the TEST INFRASTRUCTURE gap: unique test identifiers, declared
 * prerequisites, expected output and timeout for every test, a machine-readable
 * result record, infrastructure-failure vs product-failure classification,
 * QEMU command-line recording, hardware identity recording, minimized fuzzer
 * crashing-input retention, versioned regression corpus, recorded randomized
 * seeds, flaky-test quarantine with owner and issue (never silently ignored),
 * CI artifact retention policy and a certification gate that cannot be
 * bypassed by a documentation-only flag. Freestanding, fixed capacity, no
 * heap. Error codes are the negative syscall errno subset: -22 EINVAL,
 * -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_TESTMETA_H
#define ZEROOS_DESKTOP_TESTMETA_H

#include <stdint.h>

#define ZD_TM_MAX_TESTS 24
#define ZD_TM_MAX_CORPUS 8
#define ZD_TM_MAX_CRASHES 4
#define ZD_TM_MAX_ARTIFACTS 8
#define ZD_TM_ID_CAP 48
#define ZD_TM_TEXT_CAP 64
#define ZD_TM_CMD_CAP 160
#define ZD_TM_CRASH_CAP 32
#define ZD_TM_OWNER_CAP 32
#define ZD_TM_ISSUE_CAP 40
#define ZD_TM_MAX_TIMEOUT_MS 86400000U /* one day */

enum zd_tm_outcome {
    ZD_TM_NONE = 0,
    ZD_TM_PASS = 1,
    ZD_TM_PRODUCT_FAIL = 2,
    ZD_TM_INFRA_FAIL = 3,
    ZD_TM_SKIP = 4
};

typedef int (*zd_tm_crash_predicate)(void *context, const char *data,
                                     uint32_t len);

struct zd_tm_test {
    char id[ZD_TM_ID_CAP];
    char prereqs[ZD_TM_TEXT_CAP];
    char expected[ZD_TM_TEXT_CAP];
    uint32_t timeout_ms;
    uint32_t seed;
    uint32_t seed_declared;
    uint32_t duration_ms;
    enum zd_tm_outcome outcome;
    uint32_t quarantined;
    char owner[ZD_TM_OWNER_CAP];
    char issue[ZD_TM_ISSUE_CAP];
    uint32_t quarantined_failures;
    uint32_t qemu_recorded;
    char qemu_cmdline[ZD_TM_CMD_CAP];
    uint32_t is_qemu;
    uint32_t is_hardware;
    uint8_t in_use;
};

struct zd_tm_crash {
    char input[ZD_TM_CRASH_CAP];
    uint32_t len;
    uint32_t original_len;
    uint32_t minimized;
    uint32_t seed;
    uint8_t in_use;
};

struct zd_tm_corpus {
    char name[ZD_TM_TEXT_CAP];
    uint32_t version;
    uint32_t entries;
    uint8_t in_use;
};

struct zd_tm_artifact {
    char name[ZD_TM_TEXT_CAP];
    uint32_t size;
    uint32_t retention_days;
    uint32_t created_tick;
    uint8_t in_use;
};

struct zd_tm {
    struct zd_tm_test tests[ZD_TM_MAX_TESTS];
    struct zd_tm_crash crashes[ZD_TM_MAX_CRASHES];
    struct zd_tm_corpus corpus[ZD_TM_MAX_CORPUS];
    struct zd_tm_artifact artifacts[ZD_TM_MAX_ARTIFACTS];
    char hardware_identity[ZD_TM_TEXT_CAP];
    uint32_t hardware_recorded;
    uint32_t artifact_retention_days;
    uint32_t tick;
    struct {
        uint32_t results_emitted;
        uint32_t product_failures;
        uint32_t infra_failures;
        uint32_t quarantined_runs;
        uint32_t crashes_retained;
        uint32_t certification_refusals;
        uint32_t duplicate_ids;
    } stats;
};

void zd_tm_init(struct zd_tm *t);

/* ---- test declaration ---- */
int zd_tm_define(struct zd_tm *t, const char *id);
int zd_tm_set_prereqs(struct zd_tm *t, const char *id, const char *prereqs);
int zd_tm_set_expected(struct zd_tm *t, const char *id, const char *expected);
int zd_tm_set_timeout(struct zd_tm *t, const char *id, uint32_t timeout_ms);
int zd_tm_set_seed(struct zd_tm *t, const char *id, uint32_t seed);
uint32_t zd_tm_seed(const struct zd_tm *t, const char *id);
/* 1 when every declared requirement (prereqs, expected, timeout) is set. */
int zd_tm_complete(const struct zd_tm *t, const char *id);
/* Number of declared tests missing at least one declared requirement. */
uint32_t zd_tm_incomplete_count(const struct zd_tm *t);

/* ---- results ---- */
/* Records an outcome and, when out is provided, emits the machine-readable
 * single-line JSON record (deterministic field order, durations and seeds
 * included). infra_fault classifies a failure as infrastructure rather than
 * product. Returns 0, or -22 for an unknown id/outcome. */
int zd_tm_emit(struct zd_tm *t, const char *id, enum zd_tm_outcome outcome,
               uint32_t duration_ms, int infra_fault, char *out,
               uint32_t out_cap);
const char *zd_tm_outcome_name(enum zd_tm_outcome outcome);

/* ---- QEMU command line and hardware identity ---- */
int zd_tm_record_qemu(struct zd_tm *t, const char *id, const char *cmdline);
const char *zd_tm_qemu_cmdline(const struct zd_tm *t, const char *id);
int zd_tm_record_hardware(struct zd_tm *t, const char *identity);
const char *zd_tm_hardware_identity(const struct zd_tm *t);
int zd_tm_attach_hardware(struct zd_tm *t, const char *id);

/* ---- fuzz crashes and regression corpus ---- */
/* Retains a minimized crashing input: delta-debugging removes bytes from the
 * tail while the predicate reports the input still crashes, then records the
 * smallest input together with the seed that produced it. */
int zd_tm_fuzz_record_crash(struct zd_tm *t, const char *input, uint32_t len,
                            uint32_t seed, zd_tm_crash_predicate pred,
                            void *context);
const struct zd_tm_crash *zd_tm_crash(const struct zd_tm *t, uint32_t index);
uint32_t zd_tm_crash_count(const struct zd_tm *t);

int zd_tm_corpus_register(struct zd_tm *t, const char *name, uint32_t version,
                          uint32_t entries);
int zd_tm_corpus_bump(struct zd_tm *t, const char *name, uint32_t add_entries);
int zd_tm_corpus_version(const struct zd_tm *t, const char *name);

/* ---- flaky quarantine ---- */
/* Quarantine always requires an owner and an issue reference; a quarantined
 * failure is still recorded (never silently ignored or converted to pass). */
int zd_tm_quarantine(struct zd_tm *t, const char *id, const char *owner,
                     const char *issue);
int zd_tm_unquarantine(struct zd_tm *t, const char *id);
int zd_tm_is_quarantined(const struct zd_tm *t, const char *id);
const char *zd_tm_quarantine_owner(const struct zd_tm *t, const char *id);
const char *zd_tm_quarantine_issue(const struct zd_tm *t, const char *id);

/* ---- CI artifact retention ---- */
int zd_tm_artifact_retention(struct zd_tm *t, uint32_t days);
uint32_t zd_tm_artifact_retention_days(const struct zd_tm *t);
int zd_tm_artifact_add(struct zd_tm *t, const char *name, uint32_t size);
int zd_tm_artifact_expired(const struct zd_tm *t, const char *name,
                           uint32_t now_tick);
int zd_tm_artifact_purge_expired(struct zd_tm *t, uint32_t now_tick);

/* ---- certification gate ---- */
/* Returns 1 only when the test has a PASS result, complete declared metadata
 * and is not quarantined. A documentation-only flag never satisfies the gate:
 * it is explicitly refused and counted. */
int zd_tm_certify(const struct zd_tm *t, const char *id, int doc_only_flag);

#endif /* ZEROOS_DESKTOP_TESTMETA_H */
