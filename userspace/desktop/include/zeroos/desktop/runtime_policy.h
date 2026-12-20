#ifndef ZEROOS_DESKTOP_RUNTIME_POLICY_H
#define ZEROOS_DESKTOP_RUNTIME_POLICY_H

/* Windows / Android runtime operational policy (Section U of
 * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md).
 *
 * Closes the runtime operational-detail bullets on top of the existing
 * compatibility cores (`userspace/compat/include/zeroos/compat/compat.h`,
 * `userspace/compat/include/zeroos/compat/android.h`):
 *
 *   - startup cost budget (cold/warm measured against explicit ceilings);
 *   - dormancy until a workload starts (zero resident bytes while dormant);
 *   - process isolation (unique pid/uid/address-space tag, cross-process
 *     access denied);
 *   - foreign-code memory permissions (W^X enforced, exec requires an
 *     explicit executable mapping);
 *   - syscall/API translation boundary (guest numbers only resolve through
 *     the registered translation table);
 *   - unsupported-call diagnostics (bounded ring with guest call, pid, code);
 *   - shutdown cleanup (processes, mappings, caches released, dormant again);
 *   - per-app resource limits (CPU ticks, memory, handles, sockets);
 *   - graphics translation cache (bounded LRU keyed by shader identity);
 *   - filesystem mapping security (app-scoped roots, traversal/device/stream
 *     rejection);
 *   - network mapping security (explicit loopback-only port mapping, raw
 *     socket refusal);
 *   - runtime update compatibility (API-level floor against installed apps,
 *     host API range check);
 *   - versioned compatibility matrices (explicit guest-API x host-API x
 *     feature rows — no generic claims).
 *
 * Documented in docs/ZEROOS_MASTER/RUNTIME_COMPAT_POLICY.md. Freestanding,
 * fixed capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM,
 * -16 EBUSY, -28 ENOSPC, -38 ENOSYS. */

#include <stdint.h>

#define ZD_RP_MAX_PROCS 8U
#define ZD_RP_MAX_MEM 16U
#define ZD_RP_MAX_SYSCALLS 32U
#define ZD_RP_MAX_DIAGS 32U
#define ZD_RP_MAX_LIMITS 8U
#define ZD_RP_GFX_SLOTS 16U
#define ZD_RP_GFX_KEY_CAP 16U
#define ZD_RP_NET_SLOTS 8U
#define ZD_RP_MATRIX_SLOTS 24U
#define ZD_RP_NAME_CAP 32U
#define ZD_RP_PATH_CAP 128U
#define ZD_RP_VERSION_CAP 24U

#define ZD_RP_STARTUP_COLD_BUDGET_TICKS 50ULL
#define ZD_RP_STARTUP_WARM_BUDGET_TICKS 10ULL
#define ZD_RP_WARM_RESIDENT_BYTES (1024ULL * 1024ULL)
#define ZD_RP_GFX_CACHE_MAX_BYTES (2ULL * 1024ULL * 1024ULL)
#define ZD_RP_HOST_API_MIN 30U
#define ZD_RP_HOST_API_MAX 36U
#define ZD_RP_UID_BASE 10000U

enum zd_rp_runtime {
    ZD_RP_RUNTIME_WINDOWS = 0,
    ZD_RP_RUNTIME_ANDROID = 1,
    ZD_RP_RUNTIME_COUNT = 2
};

enum zd_rp_state {
    ZD_RP_STATE_DORMANT = 0,
    ZD_RP_STATE_WARM,
    ZD_RP_STATE_ACTIVE
};

/* foreign-code memory permission bits */
#define ZD_RP_MEM_R (1U << 0)
#define ZD_RP_MEM_W (1U << 1)
#define ZD_RP_MEM_X (1U << 2)

enum zd_rp_res_kind {
    ZD_RP_RES_CPU_TICKS = 0,
    ZD_RP_RES_MEMORY,
    ZD_RP_RES_HANDLES,
    ZD_RP_RES_SOCKETS,
    ZD_RP_RES_COUNT
};

enum zd_rp_compat_status {
    ZD_RP_COMPAT_UNSUPPORTED = 0,
    ZD_RP_COMPAT_PARTIAL,
    ZD_RP_COMPAT_SUPPORTED
};

struct zd_rp_runtime_state {
    enum zd_rp_state state;
    uint64_t resident_bytes;
    uint64_t cold_start_ticks;
    uint64_t warm_start_ticks;
    uint32_t starts;
    uint32_t stops;
    uint32_t over_budget;
};

struct zd_rp_process {
    uint32_t in_use;
    uint32_t pid;
    uint32_t uid;
    uint32_t address_space;      /* unique tag per process */
    enum zd_rp_runtime runtime;
    char app[ZD_RP_NAME_CAP];
};

struct zd_rp_mem_region {
    uint32_t in_use;
    uint32_t pid;
    uint64_t addr;
    uint64_t len;
    uint32_t perms;
};

struct zd_rp_syscall_map {
    uint32_t in_use;
    enum zd_rp_runtime runtime;
    uint32_t guest_nr;
    uint32_t host_nr;
    uint32_t arg_count;
};

struct zd_rp_diag {
    enum zd_rp_runtime runtime;
    uint32_t guest_nr;
    uint32_t pid;
    uint32_t code;               /* negative errno of the refusal */
    uint64_t tick;
};

struct zd_rp_limits {
    uint32_t active;
    char app[ZD_RP_NAME_CAP];
    enum zd_rp_runtime runtime;
    uint64_t cpu_ticks;
    uint64_t cpu_used;
    uint64_t memory_bytes;
    uint64_t memory_used;
    uint32_t handles;
    uint32_t handles_used;
    uint32_t sockets;
    uint32_t sockets_used;
};

struct zd_rp_gfx_entry {
    uint32_t in_use;
    char key[ZD_RP_GFX_KEY_CAP];
    uint32_t key_len;
    uint64_t bytes;
    uint64_t blob_id;
    uint32_t last_use;
};

struct zd_rp_net_rule {
    uint32_t in_use;
    enum zd_rp_runtime runtime;
    char host[ZD_RP_NAME_CAP];
    uint32_t guest_port;
    uint32_t host_port;
};

struct zd_rp_runtime_version {
    uint32_t declared;
    char version[ZD_RP_VERSION_CAP];
    uint32_t api_level;
    uint32_t host_api_min;
    uint32_t host_api_max;
};

struct zd_rp_matrix_row {
    uint32_t in_use;
    enum zd_rp_runtime runtime;
    uint32_t guest_api;
    uint32_t host_api;
    enum zd_rp_compat_status status;
    char feature[ZD_RP_NAME_CAP];
    char host_version[ZD_RP_VERSION_CAP];
};

struct zd_rp {
    struct zd_rp_runtime_state runtimes[ZD_RP_RUNTIME_COUNT];
    struct zd_rp_runtime_version versions[ZD_RP_RUNTIME_COUNT];
    struct zd_rp_process procs[ZD_RP_MAX_PROCS];
    struct zd_rp_mem_region mem[ZD_RP_MAX_MEM];
    struct zd_rp_syscall_map syscalls[ZD_RP_MAX_SYSCALLS];
    struct zd_rp_diag diags[ZD_RP_MAX_DIAGS];
    struct zd_rp_limits limits[ZD_RP_MAX_LIMITS];
    struct zd_rp_gfx_entry gfx[ZD_RP_GFX_SLOTS];
    struct zd_rp_net_rule net[ZD_RP_NET_SLOTS];
    struct zd_rp_matrix_row matrix[ZD_RP_MATRIX_SLOTS];
    uint32_t next_pid;
    uint32_t next_blob;
    uint32_t next_gfx_tick;
    uint32_t diag_count;
    uint32_t diag_head;
    uint64_t gfx_used;
    struct {
        uint32_t dormant_checks;
        uint32_t process_denied;
        uint32_t wx_denied;
        uint32_t syscall_unmapped;
        uint32_t shutdowns;
        uint32_t limits_exceeded;
        uint32_t gfx_hits;
        uint32_t gfx_misses;
        uint32_t gfx_evictions;
        uint32_t fs_mapped;
        uint32_t fs_rejected;
        uint32_t net_mapped;
        uint32_t net_denied;
        uint32_t updates;
        uint32_t update_rejected;
        uint32_t matrix_rows;
    } stats;
};

void zd_rp_init(struct zd_rp *rp);

/* ---- startup cost + dormancy ---- */
/* Load the runtime for a workload: DORMANT/SUSPENDED -> ACTIVE, measuring
 * the start against the cold budget (first start) or the warm budget.
 * Over budget: -28, counted, the runtime stays dormant (fail closed). */
int zd_rp_runtime_start(struct zd_rp *rp, enum zd_rp_runtime runtime,
                        uint64_t ticks);
/* Release the runtime: back to DORMANT with zero resident bytes. */
int zd_rp_runtime_stop(struct zd_rp *rp, enum zd_rp_runtime runtime);
/* 1 when the runtime is dormant and holds zero resident bytes. */
int zd_rp_runtime_dormant(const struct zd_rp *rp, enum zd_rp_runtime runtime);
enum zd_rp_state zd_rp_runtime_get_state(const struct zd_rp *rp,
                                         enum zd_rp_runtime runtime);
uint64_t zd_rp_runtime_resident(const struct zd_rp *rp,
                                enum zd_rp_runtime runtime);

/* ---- process isolation ---- */
int zd_rp_process_create(struct zd_rp *rp, enum zd_rp_runtime runtime,
                         const char *app, uint32_t *pid_out);
int zd_rp_process_destroy(struct zd_rp *rp, uint32_t pid);
const struct zd_rp_process *zd_rp_process_find(const struct zd_rp *rp,
                                               uint32_t pid);
/* 1 when the two processes are distinct (isolated address spaces). */
int zd_rp_process_isolated(const struct zd_rp *rp, uint32_t a, uint32_t b);
/* Cross-process access check: only a process may touch its own address
 * space. Anything else returns -3 and is counted. */
int zd_rp_process_access(struct zd_rp *rp, uint32_t actor, uint32_t target);

/* ---- foreign-code memory permissions (W^X) ---- */
int zd_rp_mem_map(struct zd_rp *rp, uint32_t pid, uint64_t addr,
                  uint64_t len, uint32_t perms);
int zd_rp_mem_protect(struct zd_rp *rp, uint32_t pid, uint64_t addr,
                      uint32_t perms);
int zd_rp_mem_unmap(struct zd_rp *rp, uint32_t pid, uint64_t addr);
/* 1 when the address is mapped executable for that process. */
int zd_rp_mem_executable(const struct zd_rp *rp, uint32_t pid,
                         uint64_t addr);

/* ---- syscall/API translation boundary ---- */
int zd_rp_syscall_register(struct zd_rp *rp, enum zd_rp_runtime runtime,
                           uint32_t guest_nr, uint32_t host_nr,
                           uint32_t arg_count);
/* Translate a guest call through the boundary table. Unmapped calls return
 * -38 and record a diagnostic; nothing passes through untranslated. */
int zd_rp_syscall_translate(struct zd_rp *rp, enum zd_rp_runtime runtime,
                            uint32_t guest_nr, uint32_t *host_nr_out);
/* Validate an actual invocation: process exists, call mapped, and argument
 * count matches the translation row (-22 on mismatch, -38 unmapped). */
int zd_rp_syscall_invoke(struct zd_rp *rp, uint32_t pid, uint32_t guest_nr,
                         uint32_t argc, uint64_t tick, uint32_t *host_nr_out);

/* ---- unsupported-call diagnostics ---- */
uint32_t zd_rp_diagnostic_count(const struct zd_rp *rp);
int zd_rp_diagnostic_get(const struct zd_rp *rp, uint32_t index,
                         struct zd_rp_diag *out);

/* ---- shutdown cleanup ---- */
int zd_rp_shutdown(struct zd_rp *rp, enum zd_rp_runtime runtime);
/* 1 when the runtime has no live processes or mappings and is dormant. */
int zd_rp_shutdown_clean(const struct zd_rp *rp, enum zd_rp_runtime runtime);

/* ---- per-app resource limits ---- */
int zd_rp_limits_set(struct zd_rp *rp, enum zd_rp_runtime runtime,
                     const char *app, const struct zd_rp_limits *limits);
const struct zd_rp_limits *zd_rp_limits_find(const struct zd_rp *rp,
                                             enum zd_rp_runtime runtime,
                                             const char *app);
/* Charge amount of a resource class. Zero limit = unlimited. Over limit:
 * -28, counted, nothing is charged. */
int zd_rp_limits_charge(struct zd_rp *rp, enum zd_rp_runtime runtime,
                        const char *app, enum zd_rp_res_kind kind,
                        uint64_t amount);
int zd_rp_limits_release(struct zd_rp *rp, enum zd_rp_runtime runtime,
                         const char *app, enum zd_rp_res_kind kind,
                         uint64_t amount);

/* ---- graphics translation cache ---- */
int zd_rp_gfx_put(struct zd_rp *rp, const char *key, uint64_t bytes,
                  uint64_t *blob_id_out);
/* 1 on hit (refreshes LRU), 0 on miss. */
int zd_rp_gfx_get(struct zd_rp *rp, const char *key, uint64_t *blob_id_out);
uint64_t zd_rp_gfx_used(const struct zd_rp *rp);
int zd_rp_gfx_clear(struct zd_rp *rp);

/* ---- filesystem mapping security ---- */
/* Map a guest path into the app-scoped runtime root. Traversal components,
 * device prefixes, alternate data streams, drive tricks and empty paths are
 * rejected with -22 and counted. */
int zd_rp_fs_map(struct zd_rp *rp, enum zd_rp_runtime runtime,
                 const char *app, const char *guest_path, char *out,
                 uint32_t out_cap);
/* 1 when the mapped path stays inside the app's own root. */
int zd_rp_fs_within_app(const char *mapped, const char *app);

/* ---- network mapping security ---- */
/* Register an explicit loopback port mapping (host must be 127.0.0.1).
 * Anything else is refused -3: host services are never exposed. */
int zd_rp_net_map_register(struct zd_rp *rp, enum zd_rp_runtime runtime,
                           const char *host, uint32_t guest_port,
                           uint32_t host_port);
/* Guest connect check: allowed only for an explicit loopback mapping.
 * Unmapped hosts/ports (including LAN/broadcast) return -3 and are counted. */
int zd_rp_net_connect(struct zd_rp *rp, enum zd_rp_runtime runtime,
                      const char *app, const char *host, uint32_t port);
/* Socket class check: raw/unmapped socket classes are unsupported (-38). */
int zd_rp_net_socket_class(enum zd_rp_runtime runtime, uint32_t socket_class);

/* ---- runtime update compatibility ---- */
int zd_rp_runtime_declare(struct zd_rp *rp, enum zd_rp_runtime runtime,
                          const char *version, uint32_t api_level,
                          uint32_t host_api_min, uint32_t host_api_max);
/* 1 when the runtime API level satisfies the app's target API. */
int zd_rp_app_compatible(const struct zd_rp *rp, enum zd_rp_runtime runtime,
                         uint32_t app_target_api);
/* Update the runtime to a new API level. Refused -38 when the new level
 * drops below an installed app's target API, or when the level is outside
 * the declared host API range; counted. */
int zd_rp_runtime_update(struct zd_rp *rp, enum zd_rp_runtime runtime,
                         const char *new_version, uint32_t new_api_level);

/* ---- versioned compatibility matrices ---- */
/* Record one explicit compatibility row (guest_api x host_api x feature).
 * A row without a guest API or a feature name is refused -22: there are no
 * generic "supported" claims. The host version is stamped from the runtime
 * declaration. */
int zd_rp_matrix_add(struct zd_rp *rp, enum zd_rp_runtime runtime,
                     uint32_t guest_api, uint32_t host_api,
                     const char *feature, enum zd_rp_compat_status status);
/* Look up an exact row. 1 found (fills `status_out`), 0 not found, -22 when
 * the query is generic (missing feature / zero guest API). */
int zd_rp_matrix_query(const struct zd_rp *rp, enum zd_rp_runtime runtime,
                       uint32_t guest_api, uint32_t host_api,
                       const char *feature,
                       enum zd_rp_compat_status *status_out);
const struct zd_rp_matrix_row *zd_rp_matrix_find(
    const struct zd_rp *rp, enum zd_rp_runtime runtime, uint32_t guest_api,
    uint32_t host_api, const char *feature);
uint32_t zd_rp_matrix_row_count(const struct zd_rp *rp);

#endif /* ZEROOS_DESKTOP_RUNTIME_POLICY_H */
