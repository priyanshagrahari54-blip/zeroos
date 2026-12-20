/* ZEROOS Observability and Operations Policy (Section Z). */
#include <zeroos/desktop/observability.h>

#define OPS_EINVAL (-22)
#define OPS_ENOENT (-2)
#define OPS_EPERM (-3)
#define OPS_EBUSY (-16)
#define OPS_ENOSPC (-28)

static uint32_t ops_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static void ops_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static uint32_t ops_append(char *out, uint32_t cap, uint32_t pos,
                           const char *s) {
    uint32_t i = 0;
    while (s && s[i]) {
        if (pos + 1 < cap)
            out[pos] = s[i];
        ++pos;
        ++i;
    }
    if (cap)
        out[pos < cap ? pos : cap - 1] = 0;
    return pos;
}

static uint32_t ops_append_u32(char *out, uint32_t cap, uint32_t pos,
                               uint32_t v) {
    char buf[12];
    uint32_t n = 0;
    if (v == 0) {
        buf[n++] = '0';
    } else {
        char rev[12];
        uint32_t r = 0;
        while (v > 0) {
            rev[r++] = (char)('0' + (v % 10U));
            v /= 10U;
        }
        while (r > 0)
            buf[n++] = rev[--r];
    }
    buf[n] = 0;
    return ops_append(out, cap, pos, buf);
}

static uint32_t ops_append_u64(char *out, uint32_t cap, uint32_t pos,
                               uint64_t v) {
    char buf[24];
    uint32_t n = 0;
    if (v == 0) {
        buf[n++] = '0';
    } else {
        char rev[24];
        uint32_t r = 0;
        while (v > 0) {
            rev[r++] = (char)('0' + (unsigned)(v % 10U));
            v /= 10U;
        }
        while (r > 0)
            buf[n++] = rev[--r];
    }
    buf[n] = 0;
    return ops_append(out, cap, pos, buf);
}

void zd_ops_init(struct zd_ops *o, uint32_t debug_build) {
    uint32_t i;
    if (!o)
        return;
    for (i = 0; i < (uint32_t)sizeof(*o); ++i)
        ((uint8_t *)o)[i] = 0;
    o->next_id = 1;
    o->debug_build = debug_build ? 1U : 0U;
    o->diag_cap = ZD_OPS_DIAG_CAP - 1U;
    /* Trace sampling defaults to off: observability never costs the user
     * latency unless explicitly enabled. */
    o->trace_rate_pct = 0;
}

static struct zd_ops_service *ops_find(struct zd_ops *o, uint32_t id) {
    uint32_t i;
    if (!o || id == 0)
        return 0;
    for (i = 0; i < ZD_OPS_MAX_SERVICES; ++i)
        if (o->services[i].in_use && o->services[i].id == id)
            return &o->services[i];
    return 0;
}

static const struct zd_ops_service *ops_find_c(const struct zd_ops *o,
                                               uint32_t id) {
    uint32_t i;
    if (!o || id == 0)
        return 0;
    for (i = 0; i < ZD_OPS_MAX_SERVICES; ++i)
        if (o->services[i].in_use && o->services[i].id == id)
            return &o->services[i];
    return 0;
}

int zd_ops_register(struct zd_ops *o, const char *name,
                    enum zd_ops_restart_policy policy, uint32_t max_restarts,
                    uint32_t *out_id) {
    uint32_t i;
    if (!o || !name || !name[0])
        return OPS_EINVAL;
    if (policy != ZD_OPS_RESTART_NEVER && policy != ZD_OPS_RESTART_ON_FAILURE &&
        policy != ZD_OPS_RESTART_ALWAYS)
        return OPS_EINVAL;
    if (ops_len(name) + 1 > ZD_OPS_NAME_CAP)
        return OPS_EINVAL;
    for (i = 0; i < ZD_OPS_MAX_SERVICES; ++i)
        if (!o->services[i].in_use)
            break;
    if (i == ZD_OPS_MAX_SERVICES)
        return OPS_ENOSPC;
    {
        struct zd_ops_service *s = &o->services[i];
        uint32_t k;
        for (k = 0; k < (uint32_t)sizeof(*s); ++k)
            ((uint8_t *)s)[k] = 0;
        s->id = o->next_id++;
        ops_copy(s->name, name, sizeof(s->name));
        s->policy = policy;
        s->max_restarts = max_restarts;
        s->backoff_base_ns = ZD_OPS_BASE_BACKOFF_NS;
        s->backoff_cap_ns = ZD_OPS_MAX_BACKOFF_NS;
        s->health = ZD_OPS_HEALTH_STARTING;
        s->in_use = 1;
        if (out_id)
            *out_id = s->id;
        return 0;
    }
}

int zd_ops_unregister(struct zd_ops *o, uint32_t id) {
    struct zd_ops_service *s = ops_find(o, id);
    if (!s)
        return OPS_ENOENT;
    s->in_use = 0;
    s->health = ZD_OPS_HEALTH_STOPPED;
    return 0;
}

int zd_ops_set_health(struct zd_ops *o, uint32_t id, enum zd_ops_health h) {
    struct zd_ops_service *s = ops_find(o, id);
    if (!s)
        return OPS_ENOENT;
    if (h == ZD_OPS_HEALTH_UNKNOWN || (int)h >= (int)ZD_OPS_HEALTH_COUNT)
        return OPS_EINVAL;
    s->health = h;
    return 0;
}

enum zd_ops_health zd_ops_health(const struct zd_ops *o, uint32_t id) {
    const struct zd_ops_service *s = ops_find_c(o, id);
    return s ? s->health : ZD_OPS_HEALTH_UNKNOWN;
}

const char *zd_ops_health_name(enum zd_ops_health h) {
    switch (h) {
    case ZD_OPS_HEALTH_UNKNOWN:
        return "unknown";
    case ZD_OPS_HEALTH_STARTING:
        return "starting";
    case ZD_OPS_HEALTH_READY:
        return "ready";
    case ZD_OPS_HEALTH_DEGRADED:
        return "degraded";
    case ZD_OPS_HEALTH_FAILED:
        return "failed";
    case ZD_OPS_HEALTH_STOPPED:
        return "stopped";
    default:
        return "invalid";
    }
}

/* ---- startup dependency graph ---- */
int zd_ops_dep_add(struct zd_ops *o, uint32_t service, uint32_t depends_on,
                   int optional) {
    struct zd_ops_service *s;
    uint32_t i;
    if (!o || service == 0 || depends_on == 0)
        return OPS_EINVAL;
    if (service == depends_on)
        return OPS_EINVAL;
    s = ops_find(o, service);
    if (!s)
        return OPS_ENOENT;
    if (!ops_find_c(o, depends_on))
        return OPS_ENOENT;
    for (i = 0; i < ZD_OPS_MAX_DEPS; ++i)
        if (s->deps[i].in_use && s->deps[i].service == depends_on)
            return OPS_EBUSY;
    for (i = 0; i < ZD_OPS_MAX_DEPS; ++i)
        if (!s->deps[i].in_use) {
            s->deps[i].in_use = 1;
            s->deps[i].service = depends_on;
            s->deps[i].optional = optional ? 1 : 0;
            return 0;
        }
    return OPS_ENOSPC;
}

/* Returns 1 if `from` transitively depends on `target`. */
static int ops_reaches(const struct zd_ops *o, uint32_t from, uint32_t target,
                       uint32_t depth) {
    const struct zd_ops_service *s;
    uint32_t i;
    if (depth > ZD_OPS_MAX_SERVICES + 1U)
        return 0;
    s = ops_find_c(o, from);
    if (!s)
        return 0;
    for (i = 0; i < ZD_OPS_MAX_DEPS; ++i) {
        if (!s->deps[i].in_use)
            continue;
        if (s->deps[i].service == target)
            return 1;
        if (ops_reaches(o, s->deps[i].service, target, depth + 1U))
            return 1;
    }
    return 0;
}

int zd_ops_startup_order(const struct zd_ops *o, uint32_t *out, uint32_t cap) {
    uint32_t placed = 0, i, guard;
    uint8_t done[ZD_OPS_MAX_SERVICES];
    if (!o || !out)
        return OPS_EINVAL;
    for (i = 0; i < ZD_OPS_MAX_SERVICES; ++i)
        done[i] = 0;
    /* Cycle check: a dependency edge into a service that already depends on
     * it is a cycle and refuses the whole graph. */
    for (i = 0; i < ZD_OPS_MAX_SERVICES; ++i) {
        const struct zd_ops_service *s = &o->services[i];
        uint32_t k;
        if (!s->in_use)
            continue;
        for (k = 0; k < ZD_OPS_MAX_DEPS; ++k) {
            if (!s->deps[k].in_use)
                continue;
            if (s->deps[k].service == s->id ||
                ops_reaches(o, s->deps[k].service, s->id, 0))
                return OPS_EINVAL;
        }
    }
    /* Deterministic Kahn-style placement: repeatedly place services whose
     * dependencies are all placed; ties broken by id order. */
    for (guard = 0; guard < ZD_OPS_MAX_SERVICES; ++guard) {
        int progress = 0;
        for (i = 0; i < ZD_OPS_MAX_SERVICES; ++i) {
            const struct zd_ops_service *s = &o->services[i];
            uint32_t k;
            int ready = 1;
            if (!s->in_use || done[i])
                continue;
            for (k = 0; k < ZD_OPS_MAX_DEPS; ++k) {
                uint32_t j;
                if (!s->deps[k].in_use || s->deps[k].optional)
                    continue;
                for (j = 0; j < ZD_OPS_MAX_SERVICES; ++j) {
                    if (o->services[j].in_use && !done[j] &&
                        o->services[j].id == s->deps[k].service) {
                        ready = 0;
                        break;
                    }
                }
            }
            if (!ready)
                continue;
            if (placed >= cap)
                return OPS_ENOSPC;
            out[placed++] = s->id;
            done[i] = 1;
            progress = 1;
        }
        if (!progress)
            break;
    }
    return (int)placed;
}

/* ---- restart policy and crash-loop backoff ---- */
int zd_ops_restart_request(struct zd_ops *o, uint32_t id, uint64_t now_ns,
                           uint64_t *out_delay_ns) {
    struct zd_ops_service *s = ops_find(o, id);
    if (!s)
        return OPS_ENOENT;
    if (s->policy == ZD_OPS_RESTART_NEVER)
        return OPS_EPERM;
    /* Crash-loop protection: budget of restarts within the health window.
     * Once exhausted, the service gives up (stays FAILED) and requires an
     * explicit operator action (set_health READY) to arm again. */
    if (s->last_restart_ns != 0 &&
        now_ns - s->last_restart_ns > ZD_OPS_HEALTH_WINDOW_NS) {
        s->restart_count = 0;
    }
    if (s->restart_count >= s->max_restarts) {
        s->crash_loop_giveups++;
        s->health = ZD_OPS_HEALTH_FAILED;
        s->restart_pending = 0;
        o->stats.giveups++;
        return OPS_EPERM;
    }
    if (s->restart_pending && now_ns < s->restart_pending_until) {
        if (out_delay_ns)
            *out_delay_ns = s->restart_pending_until - now_ns;
        return OPS_EBUSY;
    }
    /* Exponential backoff: base << (restart_count), clamped to cap. */
    {
        uint64_t delay = s->backoff_base_ns;
        uint32_t n = s->restart_count;
        while (n > 0 && delay < s->backoff_cap_ns) {
            if (delay > s->backoff_cap_ns / 2U) {
                delay = s->backoff_cap_ns;
                break;
            }
            delay <<= 1;
            --n;
        }
        if (delay > s->backoff_cap_ns)
            delay = s->backoff_cap_ns;
        s->current_backoff_ns = delay;
        s->restart_pending_until = now_ns + delay;
        s->restart_pending = 1;
        if (out_delay_ns)
            *out_delay_ns = delay;
        return (int)(delay / 1000000ULL);
    }
}

int zd_ops_restart_complete(struct zd_ops *o, uint32_t id, uint64_t now_ns) {
    struct zd_ops_service *s = ops_find(o, id);
    if (!s)
        return OPS_ENOENT;
    if (!s->restart_pending || now_ns < s->restart_pending_until)
        return OPS_EBUSY;
    s->restart_pending = 0;
    s->restart_count++;
    s->last_restart_ns = now_ns;
    s->health = ZD_OPS_HEALTH_STARTING;
    o->stats.restarts++;
    return 0;
}

/* ---- watchdog ---- */
int zd_ops_watchdog_set(struct zd_ops *o, uint32_t id, uint64_t interval_ns) {
    struct zd_ops_service *s = ops_find(o, id);
    if (!s)
        return OPS_ENOENT;
    s->heartbeat_interval_ns = interval_ns;
    return 0;
}

int zd_ops_note_heartbeat(struct zd_ops *o, uint32_t id, uint64_t now_ns) {
    struct zd_ops_service *s = ops_find(o, id);
    if (!s)
        return OPS_ENOENT;
    s->last_heartbeat_ns = now_ns;
    if (s->health == ZD_OPS_HEALTH_DEGRADED)
        s->health = ZD_OPS_HEALTH_READY;
    return 0;
}

int zd_ops_watchdog_check(struct zd_ops *o, uint32_t id, uint64_t now_ns) {
    struct zd_ops_service *s = ops_find(o, id);
    if (!s)
        return OPS_ENOENT;
    if (s->heartbeat_interval_ns == 0 ||
        s->health == ZD_OPS_HEALTH_STOPPED ||
        s->health == ZD_OPS_HEALTH_FAILED)
        return 0;
    if (now_ns <= s->last_heartbeat_ns)
        return 0;
    if (now_ns - s->last_heartbeat_ns <= s->heartbeat_interval_ns)
        return 0;
    /* Heartbeat missed: the watchdog trips, the service is marked DEGRADED
     * and a restart is requested under its restart policy. */
    s->watchdog_trips++;
    s->health = ZD_OPS_HEALTH_DEGRADED;
    o->stats.watchdog_escalations++;
    (void)zd_ops_restart_request(o, id, now_ns, 0);
    return 1;
}

/* ---- liveness / readiness ---- */
int zd_ops_liveness(const struct zd_ops *o, uint32_t id, uint64_t now_ns) {
    const struct zd_ops_service *s = ops_find_c(o, id);
    if (!s)
        return 0;
    if (s->health == ZD_OPS_HEALTH_STOPPED ||
        s->health == ZD_OPS_HEALTH_FAILED)
        return 0;
    if (s->heartbeat_interval_ns != 0 && now_ns > s->last_heartbeat_ns &&
        now_ns - s->last_heartbeat_ns > s->heartbeat_interval_ns)
        return 0;
    return 1;
}

int zd_ops_readiness(const struct zd_ops *o, uint32_t id) {
    const struct zd_ops_service *s = ops_find_c(o, id);
    uint32_t k;
    struct zd_ops *mut = (struct zd_ops *)o;
    if (!s || s->health != ZD_OPS_HEALTH_READY) {
        if (mut)
            mut->stats.ready_failures++;
        return 0;
    }
    /* A service is ready only when all its non-optional dependencies are. */
    for (k = 0; k < ZD_OPS_MAX_DEPS; ++k) {
        const struct zd_ops_service *d;
        if (!s->deps[k].in_use || s->deps[k].optional)
            continue;
        d = ops_find_c(o, s->deps[k].service);
        if (!d || d->health != ZD_OPS_HEALTH_READY) {
            if (mut)
                mut->stats.ready_failures++;
            return 0;
        }
    }
    if (mut)
        mut->stats.ready_checks++;
    return 1;
}

/* ---- debug-build resource leak detection ---- */
int zd_ops_resource_add(struct zd_ops *o, enum zd_ops_resource_kind kind,
                        int64_t count) {
    if (!o || (int)kind < 0 || kind >= ZD_OPS_RES_COUNT || count < 0)
        return OPS_EINVAL;
    if (!o->debug_build)
        return 0; /* release builds do not track resources */
    o->resources[kind] += count;
    if (o->resources[kind] > o->resource_peak[kind])
        o->resource_peak[kind] = o->resources[kind];
    return 0;
}

int zd_ops_resource_release(struct zd_ops *o, enum zd_ops_resource_kind kind,
                            int64_t count) {
    if (!o || (int)kind < 0 || kind >= ZD_OPS_RES_COUNT || count < 0)
        return OPS_EINVAL;
    if (!o->debug_build)
        return 0;
    if (count > o->resources[kind])
        return OPS_EINVAL; /* cannot release more than was acquired */
    o->resources[kind] -= count;
    return 0;
}

int zd_ops_leak_check(struct zd_ops *o) {
    uint32_t i;
    if (!o)
        return OPS_EINVAL;
    if (!o->debug_build)
        return OPS_EPERM;
    for (i = 0; i < ZD_OPS_RES_COUNT; ++i)
        if (o->resources[i] != 0) {
            o->leak_reports++;
            return 1;
        }
    return 0;
}

/* ---- latency histograms ---- */
static const uint64_t ops_bucket_bounds[ZD_OPS_LATENCY_BUCKETS - 1] = {
    1000000ULL,    /* 1ms */
    4000000ULL,    /* 4ms */
    8000000ULL,    /* 8ms */
    16000000ULL,   /* 16ms */
    33000000ULL,   /* 33ms (one 30Hz frame) */
    100000000ULL,  /* 100ms */
    500000000ULL   /* 500ms */
};

int zd_ops_latency_record(struct zd_ops *o, uint32_t id, uint64_t ns) {
    struct zd_ops_service *s = ops_find(o, id);
    uint32_t i;
    if (!s)
        return OPS_ENOENT;
    for (i = 0; i < ZD_OPS_LATENCY_BUCKETS - 1U; ++i)
        if (ns <= ops_bucket_bounds[i]) {
            s->latency[i]++;
            s->latency_count++;
            return 0;
        }
    s->latency[ZD_OPS_LATENCY_BUCKETS - 1U]++;
    s->latency_count++;
    return 0;
}

uint64_t zd_ops_latency_percentile(const struct zd_ops *o, uint32_t id,
                                    uint32_t p) {
    const struct zd_ops_service *s = ops_find_c(o, id);
    uint64_t target, acc = 0;
    uint32_t i;
    if (!s || s->latency_count == 0 || p > 100)
        return 0;
    /* nearest-rank over the bucket counts. */
    target = (s->latency_count * p + 99U) / 100U;
    if (target == 0)
        target = 1;
    for (i = 0; i < ZD_OPS_LATENCY_BUCKETS; ++i) {
        acc += s->latency[i];
        if (acc >= target)
            return i < ZD_OPS_LATENCY_BUCKETS - 1U ? ops_bucket_bounds[i]
                                                   : 5000000000ULL;
    }
    return 5000000000ULL;
}

/* ---- trace sampling ---- */
int zd_ops_trace_set(struct zd_ops *o, uint32_t rate_pct) {
    if (!o)
        return OPS_EINVAL;
    if (rate_pct > 100)
        return OPS_EINVAL;
    o->trace_rate_pct = rate_pct;
    return 0;
}

int zd_ops_trace_decide(struct zd_ops *o) {
    int sample = 0;
    if (!o)
        return 0;
    o->trace_events++;
    o->stats.trace_decisions++;
    if (o->trace_rate_pct == 0)
        return 0;
    if (o->trace_rate_pct >= 100)
        sample = 1;
    else
        sample = ((o->trace_events - 1U) % (100U / o->trace_rate_pct)) == 0U;
    if (sample)
        o->trace_sampled++;
    return sample;
}

/* ---- persistent diagnostics store (bounded) ---- */
int zd_ops_diag_append(struct zd_ops *o, const char *line) {
    uint32_t len, i;
    if (!o || !line || !line[0])
        return OPS_EINVAL;
    len = ops_len(line);
    /* Bounded: when the store is full, the oldest contents are trimmed from
     * the front so the store never grows past its cap. */
    while (o->diag_size + len + 1U > o->diag_cap && o->diag_size > 0) {
        uint32_t drop = 1;
        while (drop < o->diag_size && o->diag[drop] != '\n')
            ++drop;
        if (o->diag[drop] == '\n')
            ++drop;
        for (i = drop; i < o->diag_size; ++i)
            o->diag[i - drop] = o->diag[i];
        o->diag_size -= drop;
        o->diag[o->diag_size] = 0;
        o->diag_trimmed++;
    }
    if (o->diag_size + len + 1U > o->diag_cap)
        return OPS_ENOSPC;
    for (i = 0; i < len; ++i)
        o->diag[o->diag_size++] = line[i];
    o->diag[o->diag_size++] = '\n';
    o->diag[o->diag_size] = 0;
    return 0;
}

uint32_t zd_ops_diag_size(const struct zd_ops *o) {
    return o ? o->diag_size : 0;
}

const char *zd_ops_diag_text(const struct zd_ops *o) {
    return o ? o->diag : 0;
}

/* ---- support bundle and reproducible bug report ---- */
int zd_ops_support_bundle(const struct zd_ops *o, char *out, uint32_t cap) {
    uint32_t pos = 0, i;
    if (!o || !out || cap == 0)
        return OPS_EINVAL;
    out[0] = 0;
    pos = ops_append(out, cap, pos, "ZEROOS-SUPPORT-BUNDLE v");
    pos = ops_append_u32(out, cap, pos, ZD_OPS_SUPPORT_BUNDLE_VERSION);
    pos = ops_append(out, cap, pos, "\nservices=");
    pos = ops_append_u32(out, cap, pos, ZD_OPS_MAX_SERVICES);
    pos = ops_append(out, cap, pos, "\ndiag_bytes=");
    pos = ops_append_u32(out, cap, pos, o->diag_size);
    pos = ops_append(out, cap, pos, "\ntrace_rate_pct=");
    pos = ops_append_u32(out, cap, pos, o->trace_rate_pct);
    for (i = 0; i < ZD_OPS_MAX_SERVICES; ++i) {
        const struct zd_ops_service *s = &o->services[i];
        if (!s->in_use)
            continue;
        pos = ops_append(out, cap, pos, "\nservice=");
        pos = ops_append(out, cap, pos, s->name);
        pos = ops_append(out, cap, pos, " state=");
        pos = ops_append(out, cap, pos, zd_ops_health_name(s->health));
        pos = ops_append(out, cap, pos, " restarts=");
        pos = ops_append_u32(out, cap, pos, s->restart_count);
        pos = ops_append(out, cap, pos, " giveups=");
        pos = ops_append_u32(out, cap, pos, s->crash_loop_giveups);
        pos = ops_append(out, cap, pos, " trips=");
        pos = ops_append_u32(out, cap, pos, s->watchdog_trips);
    }
    if (pos + 1U > cap)
        return OPS_ENOSPC;
    ((struct zd_ops *)o)->stats.bundles++;
    return 0;
}

int zd_ops_bug_report(const struct zd_ops *o, char *out, uint32_t cap) {
    uint32_t pos = 0;
    if (!o || !out || cap == 0)
        return OPS_EINVAL;
    out[0] = 0;
    /* Reproducible: the report captures only deterministic counters and the
     * bounded diagnostics tail, never wall-clock or address data. */
    pos = ops_append(out, cap, pos, "ZEROOS-BUG-REPORT v1\n");
    pos = ops_append(out, cap, pos, "debug_build=");
    pos = ops_append_u32(out, cap, pos, o->debug_build);
    pos = ops_append(out, cap, pos, "\ntrace_events=");
    pos = ops_append_u64(out, cap, pos, o->trace_events);
    pos = ops_append(out, cap, pos, "\ntrace_sampled=");
    pos = ops_append_u64(out, cap, pos, o->trace_sampled);
    pos = ops_append(out, cap, pos, "\nrestarts=");
    pos = ops_append_u32(out, cap, pos, o->stats.restarts);
    pos = ops_append(out, cap, pos, "\ngiveups=");
    pos = ops_append_u32(out, cap, pos, o->stats.giveups);
    pos = ops_append(out, cap, pos, "\nwatchdog_escalations=");
    pos = ops_append_u32(out, cap, pos, o->stats.watchdog_escalations);
    pos = ops_append(out, cap, pos, "\nready_failures=");
    pos = ops_append_u32(out, cap, pos, o->stats.ready_failures);
    pos = ops_append(out, cap, pos, "\ndiag=");
    pos = ops_append(out, cap, pos, o->diag);
    if (pos + 1U > cap)
        return OPS_ENOSPC;
    ((struct zd_ops *)o)->stats.bug_reports++;
    return 0;
}
