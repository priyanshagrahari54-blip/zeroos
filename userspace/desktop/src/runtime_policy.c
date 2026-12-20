#include <zeroos/desktop/runtime_policy.h>

#define RP_EINVAL (-22)
#define RP_ENOENT (-2)
#define RP_EPERM (-3)
#define RP_EBUSY (-16)
#define RP_ENOSPC (-28)
#define RP_ENOSYS (-38)

static uint32_t rp_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static void rp_zero(void *dst, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; ++i)
        ((unsigned char *)dst)[i] = 0;
}

static int rp_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static void rp_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static int rp_name_ok(const char *name) {
    uint32_t i = 0;
    if (!name || !name[0])
        return 0;
    while (name[i]) {
        char c = name[i];
        if (c == '/' || c == '\\' || c == ':' || (unsigned char)c < 0x20 ||
            (unsigned char)c == 0x7F)
            return 0;
        if (i + 1 >= ZD_RP_NAME_CAP)
            return 0;
        ++i;
    }
    return 1;
}

static int rp_runtime_ok(enum zd_rp_runtime runtime) {
    return runtime == ZD_RP_RUNTIME_WINDOWS ||
           runtime == ZD_RP_RUNTIME_ANDROID;
}

static struct zd_rp_process *rp_proc(struct zd_rp *rp, uint32_t pid) {
    uint32_t i;
    for (i = 0; i < ZD_RP_MAX_PROCS; ++i)
        if (rp->procs[i].in_use && rp->procs[i].pid == pid)
            return &rp->procs[i];
    return 0;
}

static struct zd_rp_limits *rp_limit(struct zd_rp *rp,
                                     enum zd_rp_runtime runtime,
                                     const char *app) {
    uint32_t i;
    if (!app || !app[0])
        return 0;
    for (i = 0; i < ZD_RP_MAX_LIMITS; ++i)
        if (rp->limits[i].active && rp->limits[i].runtime == runtime &&
            rp_eq(rp->limits[i].app, app))
            return &rp->limits[i];
    return 0;
}

static uint64_t rp_limit_max(const struct zd_rp_limits *l,
                             enum zd_rp_res_kind kind) {
    switch (kind) {
    case ZD_RP_RES_CPU_TICKS:
        return l->cpu_ticks;
    case ZD_RP_RES_MEMORY:
        return l->memory_bytes;
    case ZD_RP_RES_HANDLES:
        return l->handles;
    case ZD_RP_RES_SOCKETS:
        return l->sockets;
    default:
        return 0;
    }
}

static uint64_t rp_limit_used(const struct zd_rp_limits *l,
                              enum zd_rp_res_kind kind) {
    switch (kind) {
    case ZD_RP_RES_CPU_TICKS:
        return l->cpu_used;
    case ZD_RP_RES_MEMORY:
        return l->memory_used;
    case ZD_RP_RES_HANDLES:
        return l->handles_used;
    case ZD_RP_RES_SOCKETS:
        return l->sockets_used;
    default:
        return 0;
    }
}

static void rp_limit_store(struct zd_rp_limits *l, enum zd_rp_res_kind kind,
                           uint64_t value) {
    switch (kind) {
    case ZD_RP_RES_CPU_TICKS:
        l->cpu_used = value;
        break;
    case ZD_RP_RES_MEMORY:
        l->memory_used = value;
        break;
    case ZD_RP_RES_HANDLES:
        l->handles_used = (uint32_t)value;
        break;
    case ZD_RP_RES_SOCKETS:
        l->sockets_used = (uint32_t)value;
        break;
    default:
        break;
    }
}

static void rp_diag_add(struct zd_rp *rp, enum zd_rp_runtime runtime,
                        uint32_t guest_nr, uint32_t pid, uint32_t code,
                        uint64_t tick) {
    uint32_t slot = rp->diag_head % ZD_RP_MAX_DIAGS;
    rp->diags[slot].runtime = runtime;
    rp->diags[slot].guest_nr = guest_nr;
    rp->diags[slot].pid = pid;
    rp->diags[slot].code = code;
    rp->diags[slot].tick = tick;
    rp->diag_head = (rp->diag_head + 1U) % ZD_RP_MAX_DIAGS;
    if (rp->diag_count < ZD_RP_MAX_DIAGS)
        ++rp->diag_count;
}

void zd_rp_init(struct zd_rp *rp) {
    if (!rp)
        return;
    rp_zero(rp, (uint32_t)sizeof(*rp));
    rp->next_pid = 1;
    rp->next_blob = 1;
    rp->next_gfx_tick = 1;
    rp->runtimes[ZD_RP_RUNTIME_WINDOWS].state = ZD_RP_STATE_DORMANT;
    rp->runtimes[ZD_RP_RUNTIME_ANDROID].state = ZD_RP_STATE_DORMANT;
}

/* ---- startup cost + dormancy ---- */

int zd_rp_runtime_start(struct zd_rp *rp, enum zd_rp_runtime runtime,
                        uint64_t ticks) {
    struct zd_rp_runtime_state *rs;
    uint64_t budget;
    if (!rp || !rp_runtime_ok(runtime))
        return RP_EINVAL;
    rs = &rp->runtimes[runtime];
    if (rs->state == ZD_RP_STATE_ACTIVE)
        return RP_EBUSY;
    budget = rs->starts == 0 ? ZD_RP_STARTUP_COLD_BUDGET_TICKS
                             : ZD_RP_STARTUP_WARM_BUDGET_TICKS;
    if (ticks > budget) {
        ++rs->over_budget;
        return RP_ENOSPC; /* over the startup budget: stay dormant */
    }
    if (rs->starts == 0)
        rs->cold_start_ticks = ticks;
    else
        rs->warm_start_ticks = ticks;
    ++rs->starts;
    rs->state = ZD_RP_STATE_ACTIVE;
    rs->resident_bytes = ZD_RP_WARM_RESIDENT_BYTES;
    return 0;
}

int zd_rp_runtime_stop(struct zd_rp *rp, enum zd_rp_runtime runtime) {
    struct zd_rp_runtime_state *rs;
    if (!rp || !rp_runtime_ok(runtime))
        return RP_EINVAL;
    rs = &rp->runtimes[runtime];
    if (rs->state == ZD_RP_STATE_DORMANT)
        return 0;
    rs->state = ZD_RP_STATE_DORMANT;
    rs->resident_bytes = 0;
    ++rs->stops;
    return 0;
}

int zd_rp_runtime_dormant(const struct zd_rp *rp,
                          enum zd_rp_runtime runtime) {
    if (!rp || !rp_runtime_ok(runtime))
        return 0;
    ((struct zd_rp *)rp)->stats.dormant_checks++;
    return rp->runtimes[runtime].state == ZD_RP_STATE_DORMANT &&
           rp->runtimes[runtime].resident_bytes == 0;
}

enum zd_rp_state zd_rp_runtime_get_state(const struct zd_rp *rp,
                                         enum zd_rp_runtime runtime) {
    if (!rp || !rp_runtime_ok(runtime))
        return ZD_RP_STATE_DORMANT;
    return rp->runtimes[runtime].state;
}

uint64_t zd_rp_runtime_resident(const struct zd_rp *rp,
                                enum zd_rp_runtime runtime) {
    if (!rp || !rp_runtime_ok(runtime))
        return 0;
    return rp->runtimes[runtime].resident_bytes;
}

/* ---- process isolation ---- */

int zd_rp_process_create(struct zd_rp *rp, enum zd_rp_runtime runtime,
                         const char *app, uint32_t *pid_out) {
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime) || !rp_name_ok(app))
        return RP_EINVAL;
    if (rp->runtimes[runtime].state == ZD_RP_STATE_DORMANT)
        return RP_EBUSY; /* the runtime must be loaded first */
    for (i = 0; i < ZD_RP_MAX_PROCS; ++i) {
        if (!rp->procs[i].in_use) {
            struct zd_rp_process *p = &rp->procs[i];
            p->in_use = 1;
            p->pid = rp->next_pid++;
            p->uid = ZD_RP_UID_BASE + i;
            p->address_space = (runtime == ZD_RP_RUNTIME_WINDOWS ? 0x10000000U
                                                                 : 0x20000000U) +
                               p->pid;
            p->runtime = runtime;
            rp_copy(p->app, app, sizeof(p->app));
            if (pid_out)
                *pid_out = p->pid;
            return 0;
        }
    }
    return RP_ENOSPC;
}

int zd_rp_process_destroy(struct zd_rp *rp, uint32_t pid) {
    struct zd_rp_process *p;
    uint32_t i;
    if (!rp || pid == 0)
        return RP_EINVAL;
    p = rp_proc(rp, pid);
    if (!p)
        return RP_ENOENT;
    for (i = 0; i < ZD_RP_MAX_MEM; ++i)
        if (rp->mem[i].in_use && rp->mem[i].pid == pid)
            rp->mem[i].in_use = 0;
    p->in_use = 0;
    return 0;
}

const struct zd_rp_process *zd_rp_process_find(const struct zd_rp *rp,
                                               uint32_t pid) {
    uint32_t i;
    if (!rp)
        return 0;
    for (i = 0; i < ZD_RP_MAX_PROCS; ++i)
        if (rp->procs[i].in_use && rp->procs[i].pid == pid)
            return &rp->procs[i];
    return 0;
}

int zd_rp_process_isolated(const struct zd_rp *rp, uint32_t a, uint32_t b) {
    const struct zd_rp_process *pa = zd_rp_process_find(rp, a);
    const struct zd_rp_process *pb = zd_rp_process_find(rp, b);
    if (!pa || !pb)
        return 0;
    if (a == b)
        return 0;
    return pa->address_space != pb->address_space &&
           pa->uid != pb->uid && pa->pid != pb->pid;
}

int zd_rp_process_access(struct zd_rp *rp, uint32_t actor, uint32_t target) {
    struct zd_rp_process *pa, *pt;
    if (!rp)
        return RP_EINVAL;
    pa = rp_proc(rp, actor);
    pt = rp_proc(rp, target);
    if (!pa || !pt)
        return RP_ENOENT;
    if (actor == target)
        return 0;
    ++rp->stats.process_denied;
    return RP_EPERM;
}

/* ---- foreign-code memory permissions (W^X) ---- */

static struct zd_rp_mem_region *rp_mem_find(struct zd_rp *rp, uint32_t pid,
                                            uint64_t addr) {
    uint32_t i;
    for (i = 0; i < ZD_RP_MAX_MEM; ++i)
        if (rp->mem[i].in_use && rp->mem[i].pid == pid &&
            rp->mem[i].addr == addr)
            return &rp->mem[i];
    return 0;
}

static int rp_mem_perms_valid(uint32_t perms) {
    if (perms == 0 || (perms & ~(ZD_RP_MEM_R | ZD_RP_MEM_W | ZD_RP_MEM_X)))
        return 0;
    /* W^X: never writable and executable at the same time. */
    if ((perms & ZD_RP_MEM_W) && (perms & ZD_RP_MEM_X))
        return 0;
    return 1;
}

int zd_rp_mem_map(struct zd_rp *rp, uint32_t pid, uint64_t addr,
                  uint64_t len, uint32_t perms) {
    uint32_t i;
    if (!rp || !rp_proc(rp, pid) || len == 0 || addr == 0)
        return RP_EINVAL;
    if (!rp_mem_perms_valid(perms)) {
        ++rp->stats.wx_denied;
        return RP_EPERM;
    }
    if (rp_mem_find(rp, pid, addr))
        return RP_EBUSY;
    for (i = 0; i < ZD_RP_MAX_MEM; ++i) {
        if (!rp->mem[i].in_use) {
            rp->mem[i].in_use = 1;
            rp->mem[i].pid = pid;
            rp->mem[i].addr = addr;
            rp->mem[i].len = len;
            rp->mem[i].perms = perms;
            return 0;
        }
    }
    return RP_ENOSPC;
}

int zd_rp_mem_protect(struct zd_rp *rp, uint32_t pid, uint64_t addr,
                      uint32_t perms) {
    struct zd_rp_mem_region *r;
    if (!rp)
        return RP_EINVAL;
    r = rp_mem_find(rp, pid, addr);
    if (!r)
        return RP_ENOENT;
    if (!rp_mem_perms_valid(perms)) {
        ++rp->stats.wx_denied;
        return RP_EPERM;
    }
    r->perms = perms;
    return 0;
}

int zd_rp_mem_unmap(struct zd_rp *rp, uint32_t pid, uint64_t addr) {
    struct zd_rp_mem_region *r;
    if (!rp)
        return RP_EINVAL;
    r = rp_mem_find(rp, pid, addr);
    if (!r)
        return RP_ENOENT;
    r->in_use = 0;
    return 0;
}

int zd_rp_mem_executable(const struct zd_rp *rp, uint32_t pid, uint64_t addr) {
    uint32_t i;
    if (!rp)
        return 0;
    for (i = 0; i < ZD_RP_MAX_MEM; ++i) {
        const struct zd_rp_mem_region *r = &rp->mem[i];
        if (r->in_use && r->pid == pid && addr >= r->addr &&
            addr < r->addr + r->len)
            return (r->perms & ZD_RP_MEM_X) != 0;
    }
    return 0;
}

/* ---- syscall/API translation boundary ---- */

int zd_rp_syscall_register(struct zd_rp *rp, enum zd_rp_runtime runtime,
                           uint32_t guest_nr, uint32_t host_nr,
                           uint32_t arg_count) {
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime) || host_nr == 0 || arg_count > 6)
        return RP_EINVAL;
    for (i = 0; i < ZD_RP_MAX_SYSCALLS; ++i) {
        if (rp->syscalls[i].in_use &&
            rp->syscalls[i].runtime == runtime &&
            rp->syscalls[i].guest_nr == guest_nr)
            return RP_EBUSY; /* a guest call maps to exactly one host call */
    }
    for (i = 0; i < ZD_RP_MAX_SYSCALLS; ++i) {
        if (!rp->syscalls[i].in_use) {
            rp->syscalls[i].in_use = 1;
            rp->syscalls[i].runtime = runtime;
            rp->syscalls[i].guest_nr = guest_nr;
            rp->syscalls[i].host_nr = host_nr;
            rp->syscalls[i].arg_count = arg_count;
            return 0;
        }
    }
    return RP_ENOSPC;
}

int zd_rp_syscall_translate(struct zd_rp *rp, enum zd_rp_runtime runtime,
                            uint32_t guest_nr, uint32_t *host_nr_out) {
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime))
        return RP_EINVAL;
    for (i = 0; i < ZD_RP_MAX_SYSCALLS; ++i) {
        if (rp->syscalls[i].in_use &&
            rp->syscalls[i].runtime == runtime &&
            rp->syscalls[i].guest_nr == guest_nr) {
            if (host_nr_out)
                *host_nr_out = rp->syscalls[i].host_nr;
            return 0;
        }
    }
    ++rp->stats.syscall_unmapped;
    rp_diag_add(rp, runtime, guest_nr, 0, (uint32_t)RP_ENOSYS, 0);
    return RP_ENOSYS;
}

int zd_rp_syscall_invoke(struct zd_rp *rp, uint32_t pid, uint32_t guest_nr,
                         uint32_t argc, uint64_t tick, uint32_t *host_nr_out) {
    struct zd_rp_process *p;
    uint32_t i;
    if (!rp || pid == 0)
        return RP_EINVAL;
    p = rp_proc(rp, pid);
    if (!p)
        return RP_ENOENT;
    for (i = 0; i < ZD_RP_MAX_SYSCALLS; ++i) {
        struct zd_rp_syscall_map *m = &rp->syscalls[i];
        if (m->in_use && m->runtime == p->runtime &&
            m->guest_nr == guest_nr) {
            if (m->arg_count != argc) {
                rp_diag_add(rp, p->runtime, guest_nr, pid, (uint32_t)RP_EINVAL,
                            tick);
                return RP_EINVAL;
            }
            if (host_nr_out)
                *host_nr_out = m->host_nr;
            return 0;
        }
    }
    ++rp->stats.syscall_unmapped;
    rp_diag_add(rp, p->runtime, guest_nr, pid, (uint32_t)RP_ENOSYS, tick);
    return RP_ENOSYS;
}

/* ---- unsupported-call diagnostics ---- */

uint32_t zd_rp_diagnostic_count(const struct zd_rp *rp) {
    if (!rp)
        return 0;
    return rp->diag_count;
}

int zd_rp_diagnostic_get(const struct zd_rp *rp, uint32_t index,
                         struct zd_rp_diag *out) {
    uint32_t oldest;
    if (!rp || !out || index >= rp->diag_count)
        return RP_EINVAL;
    /* newest-last ordering over the ring */
    if (rp->diag_count < ZD_RP_MAX_DIAGS)
        oldest = 0;
    else
        oldest = rp->diag_head;
    *out = rp->diags[(oldest + index) % ZD_RP_MAX_DIAGS];
    return 0;
}

/* ---- shutdown cleanup ---- */

int zd_rp_shutdown(struct zd_rp *rp, enum zd_rp_runtime runtime) {
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime))
        return RP_EINVAL;
    for (i = 0; i < ZD_RP_MAX_PROCS; ++i) {
        if (rp->procs[i].in_use && rp->procs[i].runtime == runtime) {
            uint32_t pid = rp->procs[i].pid;
            uint32_t m;
            for (m = 0; m < ZD_RP_MAX_MEM; ++m)
                if (rp->mem[m].in_use && rp->mem[m].pid == pid)
                    rp->mem[m].in_use = 0;
            rp->procs[i].in_use = 0;
        }
    }
    for (i = 0; i < ZD_RP_MAX_LIMITS; ++i) {
        if (rp->limits[i].active && rp->limits[i].runtime == runtime) {
            rp->limits[i].cpu_used = 0;
            rp->limits[i].memory_used = 0;
            rp->limits[i].handles_used = 0;
            rp->limits[i].sockets_used = 0;
        }
    }
    /* the graphics translation cache is shared: flush it on full shutdown */
    if (runtime == ZD_RP_RUNTIME_ANDROID || runtime == ZD_RP_RUNTIME_WINDOWS) {
        uint32_t other = runtime == ZD_RP_RUNTIME_WINDOWS
                             ? ZD_RP_RUNTIME_ANDROID : ZD_RP_RUNTIME_WINDOWS;
        if (rp->runtimes[other].state == ZD_RP_STATE_DORMANT)
            zd_rp_gfx_clear(rp);
    }
    rp->runtimes[runtime].state = ZD_RP_STATE_DORMANT;
    rp->runtimes[runtime].resident_bytes = 0;
    ++rp->stats.shutdowns;
    return 0;
}

int zd_rp_shutdown_clean(const struct zd_rp *rp,
                         enum zd_rp_runtime runtime) {
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime))
        return 0;
    if (rp->runtimes[runtime].state != ZD_RP_STATE_DORMANT ||
        rp->runtimes[runtime].resident_bytes != 0)
        return 0;
    for (i = 0; i < ZD_RP_MAX_PROCS; ++i)
        if (rp->procs[i].in_use && rp->procs[i].runtime == runtime)
            return 0;
    for (i = 0; i < ZD_RP_MAX_MEM; ++i)
        if (rp->mem[i].in_use) {
            const struct zd_rp_process *p = zd_rp_process_find(rp, rp->mem[i].pid);
            if (p && p->runtime == runtime)
                return 0;
        }
    return 1;
}

/* ---- per-app resource limits ---- */

int zd_rp_limits_set(struct zd_rp *rp, enum zd_rp_runtime runtime,
                     const char *app, const struct zd_rp_limits *limits) {
    struct zd_rp_limits *l;
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime) || !rp_name_ok(app) || !limits)
        return RP_EINVAL;
    l = rp_limit(rp, runtime, app);
    if (!l) {
        for (i = 0; i < ZD_RP_MAX_LIMITS; ++i) {
            if (!rp->limits[i].active) {
                l = &rp->limits[i];
                rp_zero(l, (uint32_t)sizeof(*l));
                l->active = 1;
                l->runtime = runtime;
                rp_copy(l->app, app, sizeof(l->app));
                break;
            }
        }
    }
    if (!l)
        return RP_ENOSPC;
    l->cpu_ticks = limits->cpu_ticks;
    l->memory_bytes = limits->memory_bytes;
    l->handles = limits->handles;
    l->sockets = limits->sockets;
    return 0;
}

const struct zd_rp_limits *zd_rp_limits_find(const struct zd_rp *rp,
                                             enum zd_rp_runtime runtime,
                                             const char *app) {
    struct zd_rp_limits *l;
    if (!rp)
        return 0;
    l = rp_limit((struct zd_rp *)rp, runtime, app);
    return l;
}

int zd_rp_limits_charge(struct zd_rp *rp, enum zd_rp_runtime runtime,
                        const char *app, enum zd_rp_res_kind kind,
                        uint64_t amount) {
    struct zd_rp_limits *l;
    uint64_t max, used;
    if (!rp || !rp_runtime_ok(runtime) ||
        kind < 0 || kind >= ZD_RP_RES_COUNT)
        return RP_EINVAL;
    l = rp_limit(rp, runtime, app);
    if (!l)
        return RP_ENOENT;
    max = rp_limit_max(l, kind);
    used = rp_limit_used(l, kind);
    /* A zero limit means unlimited; anything else is a hard ceiling. */
    if (max != 0 && (amount > max || used > max - amount)) {
        ++rp->stats.limits_exceeded;
        return RP_ENOSPC;
    }
    rp_limit_store(l, kind, used + amount);
    return 0;
}

int zd_rp_limits_release(struct zd_rp *rp, enum zd_rp_runtime runtime,
                         const char *app, enum zd_rp_res_kind kind,
                         uint64_t amount) {
    struct zd_rp_limits *l;
    uint64_t used;
    if (!rp || !rp_runtime_ok(runtime) ||
        kind < 0 || kind >= ZD_RP_RES_COUNT)
        return RP_EINVAL;
    l = rp_limit(rp, runtime, app);
    if (!l)
        return RP_ENOENT;
    used = rp_limit_used(l, kind);
    rp_limit_store(l, kind, amount >= used ? 0 : used - amount);
    return 0;
}

/* ---- graphics translation cache ---- */

static void zd_rp_gfx_clear_entry(struct zd_rp *rp, uint32_t i) {
    rp->gfx[i].in_use = 0;
    rp->gfx[i].bytes = 0;
}

int zd_rp_gfx_put(struct zd_rp *rp, const char *key, uint64_t bytes,
                  uint64_t *blob_id_out) {
    uint32_t i, klen, oldest = 0, have_oldest = 0;
    uint32_t k;
    if (!rp || !key || !key[0] || bytes == 0)
        return RP_EINVAL;
    klen = rp_len(key);
    if (klen >= ZD_RP_GFX_KEY_CAP)
        return RP_EINVAL;
    if (bytes > ZD_RP_GFX_CACHE_MAX_BYTES)
        return RP_ENOSPC;
    for (k = 0; k < ZD_RP_GFX_SLOTS; ++k) {
        if (rp->gfx[k].in_use && rp->gfx[k].key_len == klen &&
            rp_eq(rp->gfx[k].key, key)) {
            if (rp->gfx_used >= rp->gfx[k].bytes)
                rp->gfx_used -= rp->gfx[k].bytes;
            rp->gfx[k].bytes = bytes;
            rp->gfx[k].last_use = rp->next_gfx_tick++;
            rp->gfx_used += bytes;
            while (rp->gfx_used > ZD_RP_GFX_CACHE_MAX_BYTES) {
                uint32_t victim = 0;
                uint32_t have = 0;
                for (i = 0; i < ZD_RP_GFX_SLOTS; ++i) {
                    if (!rp->gfx[i].in_use || i == k)
                        continue;
                    if (!have || rp->gfx[i].last_use <
                                     rp->gfx[victim].last_use) {
                        victim = i;
                        have = 1;
                    }
                }
                if (!have)
                    break;
                rp->gfx_used -= rp->gfx[victim].bytes;
                zd_rp_gfx_clear_entry(rp, victim);
                ++rp->stats.gfx_evictions;
            }
            if (blob_id_out)
                *blob_id_out = rp->gfx[k].blob_id;
            return 0;
        }
    }
    for (i = 0; i < ZD_RP_GFX_SLOTS; ++i)
        if (!rp->gfx[i].in_use) {
            rp->gfx[i].in_use = 1;
            rp_copy(rp->gfx[i].key, key, sizeof(rp->gfx[i].key));
            rp->gfx[i].key_len = klen;
            rp->gfx[i].bytes = bytes;
            rp->gfx[i].blob_id = rp->next_blob++;
            rp->gfx[i].last_use = rp->next_gfx_tick++;
            rp->gfx_used += bytes;
            if (blob_id_out)
                *blob_id_out = rp->gfx[i].blob_id;
            return 0;
        }
    /* cache full: evict the least recently used entry */
    for (i = 0; i < ZD_RP_GFX_SLOTS; ++i) {
        if (!have_oldest || rp->gfx[i].last_use <
                                rp->gfx[oldest].last_use) {
            oldest = i;
            have_oldest = 1;
        }
    }
    if (rp->gfx_used >= rp->gfx[oldest].bytes)
        rp->gfx_used -= rp->gfx[oldest].bytes;
    else
        rp->gfx_used = 0;
    zd_rp_gfx_clear_entry(rp, oldest);
    ++rp->stats.gfx_evictions;
    rp->gfx[oldest].in_use = 1;
    rp_copy(rp->gfx[oldest].key, key, sizeof(rp->gfx[oldest].key));
    rp->gfx[oldest].key_len = klen;
    rp->gfx[oldest].bytes = bytes;
    rp->gfx[oldest].blob_id = rp->next_blob++;
    rp->gfx[oldest].last_use = rp->next_gfx_tick++;
    rp->gfx_used += bytes;
    if (blob_id_out)
        *blob_id_out = rp->gfx[oldest].blob_id;
    return 0;
}

int zd_rp_gfx_get(struct zd_rp *rp, const char *key, uint64_t *blob_id_out) {
    uint32_t i, klen;
    if (!rp || !key || !key[0])
        return RP_EINVAL;
    klen = rp_len(key);
    for (i = 0; i < ZD_RP_GFX_SLOTS; ++i) {
        if (rp->gfx[i].in_use && rp->gfx[i].key_len == klen &&
            rp_eq(rp->gfx[i].key, key)) {
            rp->gfx[i].last_use = rp->next_gfx_tick++;
            ++rp->stats.gfx_hits;
            if (blob_id_out)
                *blob_id_out = rp->gfx[i].blob_id;
            return 1;
        }
    }
    ++rp->stats.gfx_misses;
    return 0;
}

uint64_t zd_rp_gfx_used(const struct zd_rp *rp) {
    if (!rp)
        return 0;
    return rp->gfx_used;
}

int zd_rp_gfx_clear(struct zd_rp *rp) {
    uint32_t i;
    if (!rp)
        return RP_EINVAL;
    for (i = 0; i < ZD_RP_GFX_SLOTS; ++i)
        zd_rp_gfx_clear_entry(rp, i);
    rp->gfx_used = 0;
    return 0;
}

/* ---- filesystem mapping security ---- */

int zd_rp_fs_map(struct zd_rp *rp, enum zd_rp_runtime runtime,
                 const char *app, const char *guest_path, char *out,
                 uint32_t out_cap) {
    uint32_t i, n;
    const char *sub;
    char root[ZD_RP_PATH_CAP];
    if (!rp || !rp_runtime_ok(runtime) || !rp_name_ok(app) ||
        !guest_path || !out || out_cap < 32)
        return RP_EINVAL;
    if (!guest_path[0] || guest_path[0] != '/') {
        ++rp->stats.fs_rejected;
        return RP_EINVAL;
    }
    /* reject traversal components, device prefixes and alternate streams */
    for (i = 0; guest_path[i]; ++i) {
        if (guest_path[i] == '\\' || guest_path[i] == ':') {
            ++rp->stats.fs_rejected;
            return RP_EINVAL;
        }
        if (guest_path[i] == '.' && guest_path[i + 1] == '.') {
            ++rp->stats.fs_rejected;
            return RP_EINVAL;
        }
        if (guest_path[i] == '/' && guest_path[i + 1] == '/' &&
            guest_path[i + 2] == '/') {
            ++rp->stats.fs_rejected;
            return RP_EINVAL;
        }
    }
    if (guest_path[1] == 'd' && guest_path[2] == 'e' &&
        guest_path[3] == 'v' && guest_path[4] == '/') {
        ++rp->stats.fs_rejected;
        return RP_EPERM; /* raw devices are out of scope for guest apps */
    }
    if (runtime == ZD_RP_RUNTIME_WINDOWS) {
        root[0] = '/';
        root[1] = 0;
        rp_copy(root, "/data/compat/win/", sizeof(root));
        n = rp_len(root);
        rp_copy(root + n, app, sizeof(root) - n);
    } else {
        rp_copy(root, "/data/android/data/", sizeof(root));
        n = rp_len(root);
        rp_copy(root + n, app, sizeof(root) - n);
    }
    /* the guest path is relative to the mapped root: strip a known prefix */
    sub = guest_path;
    if (runtime == ZD_RP_RUNTIME_ANDROID) {
        if (rp_len(guest_path) >= 7 && guest_path[1] == 's' &&
            guest_path[2] == 'd' && guest_path[3] == 'c' &&
            guest_path[4] == 'a' && guest_path[5] == 'r' &&
            guest_path[6] == 'd')
            sub = guest_path + 7;
        else if (rp_len(guest_path) >= 11 && guest_path[1] == 'd' &&
                 guest_path[2] == 'a' && guest_path[3] == 't' &&
                 guest_path[4] == 'a' && guest_path[5] == '/' &&
                 guest_path[6] == 'd' && guest_path[7] == 'a' &&
                 guest_path[8] == 't' && guest_path[9] == 'a' &&
                 guest_path[10] == '/')
            sub = guest_path + 11;
        else if (rp_len(guest_path) >= 6 && guest_path[1] == 'd' &&
                 guest_path[2] == 'a' && guest_path[3] == 't' &&
                 guest_path[4] == 'a' && guest_path[5] == '/')
            sub = guest_path + 6;
    } else if (rp_len(guest_path) >= 3 && guest_path[1] == 'C' &&
               guest_path[2] == '/') {
        sub = guest_path + 2;
    }
    while (*sub == '/')
        ++sub;
    if (rp_len(root) + 1 + rp_len(sub) + 1 > out_cap) {
        ++rp->stats.fs_rejected;
        return RP_ENOSPC;
    }
    rp_copy(out, root, out_cap);
    n = rp_len(out);
    out[n] = '/';
    out[n + 1] = 0;
    rp_copy(out + n + 1, sub, out_cap - n - 1);
    ++rp->stats.fs_mapped;
    return 0;
}

int zd_rp_fs_within_app(const char *mapped, const char *app) {
    static const char *const roots[] = {"/data/android/data/",
                                        "/data/compat/win/"};
    char prefix[ZD_RP_PATH_CAP];
    uint32_t r, n, i;
    if (!mapped || !rp_name_ok(app))
        return 0;
    for (r = 0; r < 2; ++r) {
        rp_copy(prefix, roots[r], sizeof(prefix));
        n = rp_len(prefix);
        rp_copy(prefix + n, app, sizeof(prefix) - n);
        n = rp_len(prefix);
        for (i = 0; i < n; ++i)
            if (mapped[i] != prefix[i])
                break;
        if (i != n)
            continue;
        /* the next character must be a separator or the end: not a sibling
         * app whose name shares this app's prefix (app "note" vs "notes") */
        return mapped[n] == 0 || mapped[n] == '/';
    }
    return 0;
}

/* ---- network mapping security ---- */

int zd_rp_net_map_register(struct zd_rp *rp, enum zd_rp_runtime runtime,
                           const char *host, uint32_t guest_port,
                           uint32_t host_port) {
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime) || !host || !host[0] ||
        guest_port == 0 || host_port == 0)
        return RP_EINVAL;
    if (!rp_eq(host, "127.0.0.1")) {
        ++rp->stats.net_denied;
        return RP_EPERM; /* only loopback maps; host services stay private */
    }
    for (i = 0; i < ZD_RP_NET_SLOTS; ++i) {
        if (rp->net[i].in_use && rp->net[i].runtime == runtime &&
            rp->net[i].guest_port == guest_port) {
            rp->net[i].host_port = host_port;
            ++rp->stats.net_mapped;
            return 0;
        }
    }
    for (i = 0; i < ZD_RP_NET_SLOTS; ++i) {
        if (!rp->net[i].in_use) {
            rp->net[i].in_use = 1;
            rp->net[i].runtime = runtime;
            rp_copy(rp->net[i].host, host, sizeof(rp->net[i].host));
            rp->net[i].guest_port = guest_port;
            rp->net[i].host_port = host_port;
            ++rp->stats.net_mapped;
            return 0;
        }
    }
    return RP_ENOSPC;
}

int zd_rp_net_connect(struct zd_rp *rp, enum zd_rp_runtime runtime,
                      const char *app, const char *host, uint32_t port) {
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime) || !rp_name_ok(app))
        return RP_EINVAL;
    if (!host || !host[0] || port == 0) {
        ++rp->stats.net_denied;
        return RP_EINVAL;
    }
    for (i = 0; i < ZD_RP_NET_SLOTS; ++i) {
        if (rp->net[i].in_use && rp->net[i].runtime == runtime &&
            rp->net[i].guest_port == port &&
            rp_eq(rp->net[i].host, host))
            return 0;
    }
    ++rp->stats.net_denied;
    return RP_EPERM; /* unmapped destination: LAN/raw access is denied */
}

int zd_rp_net_socket_class(enum zd_rp_runtime runtime, uint32_t socket_class) {
    if (!rp_runtime_ok(runtime))
        return RP_EINVAL;
    /* 0 = streamed loopback socket, 1 = datagram loopback; raw classes 2+ are
     * never exposed to guest runtimes. */
    if (socket_class <= 1)
        return 0;
    return RP_ENOSYS;
}

/* ---- runtime update compatibility ---- */

int zd_rp_runtime_declare(struct zd_rp *rp, enum zd_rp_runtime runtime,
                          const char *version, uint32_t api_level,
                          uint32_t host_api_min, uint32_t host_api_max) {
    if (!rp || !rp_runtime_ok(runtime) || !version || !version[0] ||
        rp_len(version) >= ZD_RP_VERSION_CAP)
        return RP_EINVAL;
    if (host_api_min < ZD_RP_HOST_API_MIN ||
        host_api_max > ZD_RP_HOST_API_MAX ||
        host_api_min > host_api_max)
        return RP_EINVAL;
    if (api_level < host_api_min || api_level > host_api_max)
        return RP_EINVAL;
    rp->versions[runtime].declared = 1;
    rp_copy(rp->versions[runtime].version, version,
            sizeof(rp->versions[runtime].version));
    rp->versions[runtime].api_level = api_level;
    rp->versions[runtime].host_api_min = host_api_min;
    rp->versions[runtime].host_api_max = host_api_max;
    return 0;
}

int zd_rp_app_compatible(const struct zd_rp *rp, enum zd_rp_runtime runtime,
                         uint32_t app_target_api) {
    if (!rp || !rp_runtime_ok(runtime) || app_target_api == 0)
        return 0;
    if (!rp->versions[runtime].declared)
        return 0;
    if (app_target_api < rp->versions[runtime].host_api_min)
        return 1; /* legacy apps keep working through the compatibility floor */
    return app_target_api <= rp->versions[runtime].api_level;
}

int zd_rp_runtime_update(struct zd_rp *rp, enum zd_rp_runtime runtime,
                         const char *new_version, uint32_t new_api_level) {
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime) || !new_version || !new_version[0] ||
        rp_len(new_version) >= ZD_RP_VERSION_CAP)
        return RP_EINVAL;
    if (!rp->versions[runtime].declared) {
        ++rp->stats.update_rejected;
        return RP_EBUSY;
    }
    if (new_api_level < rp->versions[runtime].host_api_min ||
        new_api_level > rp->versions[runtime].host_api_max) {
        ++rp->stats.update_rejected;
        return RP_ENOSYS; /* outside the host API range */
    }
    for (i = 0; i < ZD_RP_MATRIX_SLOTS; ++i) {
        const struct zd_rp_matrix_row *row = &rp->matrix[i];
        if (row->in_use && row->runtime == runtime &&
            row->status != ZD_RP_COMPAT_UNSUPPORTED &&
            row->guest_api > new_api_level) {
            ++rp->stats.update_rejected;
            return RP_ENOSYS; /* would drop a feature an app already uses */
        }
    }
    rp_copy(rp->versions[runtime].version, new_version,
            sizeof(rp->versions[runtime].version));
    rp->versions[runtime].api_level = new_api_level;
    ++rp->stats.updates;
    return 0;
}

/* ---- versioned compatibility matrices ---- */

int zd_rp_matrix_add(struct zd_rp *rp, enum zd_rp_runtime runtime,
                     uint32_t guest_api, uint32_t host_api,
                     const char *feature, enum zd_rp_compat_status status) {
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime) || guest_api == 0 || host_api == 0 ||
        !rp_name_ok(feature))
        return RP_EINVAL;
    if (status != ZD_RP_COMPAT_UNSUPPORTED &&
        status != ZD_RP_COMPAT_PARTIAL && status != ZD_RP_COMPAT_SUPPORTED)
        return RP_EINVAL;
    if (host_api < ZD_RP_HOST_API_MIN || host_api > ZD_RP_HOST_API_MAX) {
        ++rp->stats.matrix_rows;
        return RP_EINVAL; /* rows only exist for host APIs that exist */
    }
    for (i = 0; i < ZD_RP_MATRIX_SLOTS; ++i) {
        if (rp->matrix[i].in_use && rp->matrix[i].runtime == runtime &&
            rp->matrix[i].guest_api == guest_api &&
            rp->matrix[i].host_api == host_api &&
            rp_eq(rp->matrix[i].feature, feature)) {
            rp->matrix[i].status = status;
            return 0;
        }
    }
    for (i = 0; i < ZD_RP_MATRIX_SLOTS; ++i) {
        if (!rp->matrix[i].in_use) {
            rp->matrix[i].in_use = 1;
            rp->matrix[i].runtime = runtime;
            rp->matrix[i].guest_api = guest_api;
            rp->matrix[i].host_api = host_api;
            rp->matrix[i].status = status;
            rp_copy(rp->matrix[i].feature, feature,
                    sizeof(rp->matrix[i].feature));
            if (rp->versions[runtime].declared)
                rp_copy(rp->matrix[i].host_version,
                        rp->versions[runtime].version,
                        sizeof(rp->matrix[i].host_version));
            ++rp->stats.matrix_rows;
            return 0;
        }
    }
    return RP_ENOSPC;
}

const struct zd_rp_matrix_row *zd_rp_matrix_find(
    const struct zd_rp *rp, enum zd_rp_runtime runtime, uint32_t guest_api,
    uint32_t host_api, const char *feature) {
    uint32_t i;
    if (!rp || !rp_runtime_ok(runtime) || guest_api == 0 || host_api == 0 ||
        !feature || !feature[0])
        return 0;
    for (i = 0; i < ZD_RP_MATRIX_SLOTS; ++i)
        if (rp->matrix[i].in_use && rp->matrix[i].runtime == runtime &&
            rp->matrix[i].guest_api == guest_api &&
            rp->matrix[i].host_api == host_api &&
            rp_eq(rp->matrix[i].feature, feature))
            return &rp->matrix[i];
    return 0;
}

int zd_rp_matrix_query(const struct zd_rp *rp, enum zd_rp_runtime runtime,
                       uint32_t guest_api, uint32_t host_api,
                       const char *feature,
                       enum zd_rp_compat_status *status_out) {
    const struct zd_rp_matrix_row *row;
    if (!rp || !rp_runtime_ok(runtime) || guest_api == 0 || host_api == 0 ||
        !feature || !feature[0] || !status_out)
        return RP_EINVAL; /* generic queries are refused */
    row = zd_rp_matrix_find(rp, runtime, guest_api, host_api, feature);
    if (!row)
        return 0;
    *status_out = row->status;
    return 1;
}

uint32_t zd_rp_matrix_row_count(const struct zd_rp *rp) {
    uint32_t i, n = 0;
    if (!rp)
        return 0;
    for (i = 0; i < ZD_RP_MATRIX_SLOTS; ++i)
        if (rp->matrix[i].in_use)
            ++n;
    return n;
}
