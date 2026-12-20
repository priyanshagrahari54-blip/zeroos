/* ZEROOS Observability and Operations Policy (Section Z).
 *
 * Closes the OBSERVABILITY / OPERATIONS gap: explicit health states for every
 * long-lived service, a startup dependency graph with cycle refusal, restart
 * policy, crash-loop backoff, watchdog policy, liveness/readiness diagnostics,
 * debug-build resource-leak detectors, latency histograms, trace sampling,
 * a bounded persistent diagnostics store, a support-bundle format and a
 * reproducible bug-report capture. Freestanding, fixed capacity, no heap.
 * Error codes are the negative syscall errno subset: -22 EINVAL, -2 ENOENT,
 * -3 EPERM, -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_OBSERVABILITY_H
#define ZEROOS_DESKTOP_OBSERVABILITY_H

#include <stdint.h>

#define ZD_OPS_MAX_SERVICES 16
#define ZD_OPS_NAME_CAP 24
#define ZD_OPS_MAX_DEPS 8
#define ZD_OPS_LATENCY_BUCKETS 8
#define ZD_OPS_DIAG_CAP 256
#define ZD_OPS_MAX_RESOURCES 6
#define ZD_OPS_BUNDLE_CAP 512

#define ZD_OPS_BASE_BACKOFF_NS 100000000ULL
#define ZD_OPS_MAX_BACKOFF_NS 2000000000ULL
#define ZD_OPS_HEALTH_WINDOW_NS 60000000000ULL
#define ZD_OPS_SUPPORT_BUNDLE_VERSION 1U

enum zd_ops_health {
    ZD_OPS_HEALTH_UNKNOWN = 0,
    ZD_OPS_HEALTH_STARTING = 1,
    ZD_OPS_HEALTH_READY = 2,
    ZD_OPS_HEALTH_DEGRADED = 3,
    ZD_OPS_HEALTH_FAILED = 4,
    ZD_OPS_HEALTH_STOPPED = 5,
    ZD_OPS_HEALTH_COUNT = 6
};

enum zd_ops_restart_policy {
    ZD_OPS_RESTART_NEVER = 0,
    ZD_OPS_RESTART_ON_FAILURE = 1,
    ZD_OPS_RESTART_ALWAYS = 2
};

enum zd_ops_resource_kind {
    ZD_OPS_RES_FILES = 0,
    ZD_OPS_RES_SOCKETS = 1,
    ZD_OPS_RES_HANDLES = 2,
    ZD_OPS_RES_BUFFERS = 3,
    ZD_OPS_RES_CALLBACKS = 4,
    ZD_OPS_RES_TIMERS = 5,
    ZD_OPS_RES_COUNT = 6
};

struct zd_ops_dep {
    uint32_t service;
    uint8_t optional;
    uint8_t in_use;
};

struct zd_ops_service {
    uint32_t id;
    char name[ZD_OPS_NAME_CAP];
    enum zd_ops_restart_policy policy;
    uint32_t max_restarts;
    uint64_t backoff_base_ns;
    uint64_t backoff_cap_ns;
    uint64_t heartbeat_interval_ns;
    uint64_t last_heartbeat_ns;
    uint64_t last_restart_ns;
    uint64_t current_backoff_ns;
    uint64_t restart_pending_until;
    enum zd_ops_health health;
    uint32_t restart_count;
    uint32_t crash_loop_giveups;
    uint32_t watchdog_trips;
    uint8_t restart_pending;
    uint8_t in_use;
    struct zd_ops_dep deps[ZD_OPS_MAX_DEPS];
    /* per-service latency histogram (upper bounds 1ms..2s, then overflow) */
    uint64_t latency[ZD_OPS_LATENCY_BUCKETS];
    uint64_t latency_count;
};

struct zd_ops {
    struct zd_ops_service services[ZD_OPS_MAX_SERVICES];
    uint32_t next_id;
    uint32_t debug_build;
    uint32_t trace_rate_pct;
    uint64_t trace_events;
    uint64_t trace_sampled;
    uint32_t diag_size;
    uint32_t diag_cap;
    uint32_t diag_trimmed;
    char diag[ZD_OPS_DIAG_CAP];
    int64_t resources[ZD_OPS_RES_COUNT];
    int64_t resource_peak[ZD_OPS_RES_COUNT];
    uint32_t leak_reports;
    uint32_t cycle_refusals;
    uint32_t overlap_refusals;
    struct {
        uint32_t restarts;
        uint32_t giveups;
        uint32_t watchdog_escalations;
        uint32_t ready_checks;
        uint32_t ready_failures;
        uint32_t trace_decisions;
        uint32_t bundles;
        uint32_t bug_reports;
    } stats;
};

void zd_ops_init(struct zd_ops *o, uint32_t debug_build);

/* ---- service health states ---- */
int zd_ops_register(struct zd_ops *o, const char *name,
                    enum zd_ops_restart_policy policy, uint32_t max_restarts,
                    uint32_t *out_id);
int zd_ops_unregister(struct zd_ops *o, uint32_t id);
int zd_ops_set_health(struct zd_ops *o, uint32_t id, enum zd_ops_health h);
enum zd_ops_health zd_ops_health(const struct zd_ops *o, uint32_t id);
const char *zd_ops_health_name(enum zd_ops_health h);

/* ---- startup dependency graph ---- */
int zd_ops_dep_add(struct zd_ops *o, uint32_t service, uint32_t depends_on,
                   int optional);
/* Deterministic topological order (dependencies before dependents). Returns
 * the number of services written, or -22 on a cycle and -2 on a missing
 * dependency. */
int zd_ops_startup_order(const struct zd_ops *o, uint32_t *out,
                         uint32_t cap);

/* ---- restart policy / crash-loop backoff ---- */
/* Returns the delay in nanos until the restart may run (0 = run now), or a
 * negative errno: -3 when the policy forbids a restart, -2 for unknown id. */
int zd_ops_restart_request(struct zd_ops *o, uint32_t id, uint64_t now_ns,
                           uint64_t *out_delay_ns);
/* Completes a due restart: clears the pending flag and marks the service
 * STARTING. Returns -16 when no restart is due yet. */
int zd_ops_restart_complete(struct zd_ops *o, uint32_t id, uint64_t now_ns);

/* ---- watchdog policy ---- */
int zd_ops_watchdog_set(struct zd_ops *o, uint32_t id, uint64_t interval_ns);
int zd_ops_note_heartbeat(struct zd_ops *o, uint32_t id, uint64_t now_ns);
/* Heartbeat timeout policy: a stalled service is marked DEGRADED and a
 * restart is scheduled per its policy; returns 1 when tripped, 0 when fine. */
int zd_ops_watchdog_check(struct zd_ops *o, uint32_t id, uint64_t now_ns);

/* ---- liveness / readiness ---- */
int zd_ops_liveness(const struct zd_ops *o, uint32_t id, uint64_t now_ns);
int zd_ops_readiness(const struct zd_ops *o, uint32_t id);

/* ---- debug-build resource leak detectors ---- */
int zd_ops_resource_add(struct zd_ops *o, enum zd_ops_resource_kind kind,
                        int64_t count);
int zd_ops_resource_release(struct zd_ops *o, enum zd_ops_resource_kind kind,
                            int64_t count);
/* Returns 1 when any tracked resource is nonzero (a leak); only debug builds
 * report leaks (-3 for release builds) and only debug builds track them. */
int zd_ops_leak_check(struct zd_ops *o);

/* ---- latency histograms ---- */
int zd_ops_latency_record(struct zd_ops *o, uint32_t id, uint64_t ns);
/* Percentile p in [0,100] over recorded samples; 0 samples -> 0. */
uint64_t zd_ops_latency_percentile(const struct zd_ops *o, uint32_t id,
                                    uint32_t p);

/* ---- trace sampling ---- */
int zd_ops_trace_set(struct zd_ops *o, uint32_t rate_pct);
/* Deterministic sampling: every event is decided from the event ordinal, so
 * the same trace always yields the same sample set. Returns 1 to sample. */
int zd_ops_trace_decide(struct zd_ops *o);

/* ---- persistent diagnostics store (bounded) ---- */
int zd_ops_diag_append(struct zd_ops *o, const char *line);
uint32_t zd_ops_diag_size(const struct zd_ops *o);
const char *zd_ops_diag_text(const struct zd_ops *o);

/* ---- support bundle and reproducible bug report ---- */
int zd_ops_support_bundle(const struct zd_ops *o, char *out, uint32_t cap);
int zd_ops_bug_report(const struct zd_ops *o, char *out, uint32_t cap);

#endif /* ZEROOS_DESKTOP_OBSERVABILITY_H */
