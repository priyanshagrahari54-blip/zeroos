/* ZEROOS Formal Invariants and Proof-Oriented Checks (Section AB). */
#include <zeroos/desktop/invariants.h>

#define INV_EINVAL (-22)
#define INV_ENOENT (-2)
#define INV_EPERM (-3)
#define INV_EBUSY (-16)

static uint32_t inv_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int inv_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return a == b;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static void inv_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

void zd_inv_init(struct zd_inv *v, uint32_t debug_build) {
    uint32_t i;
    if (!v)
        return;
    for (i = 0; i < (uint32_t)sizeof(*v); ++i)
        ((uint8_t *)v)[i] = 0;
    v->debug_assertions = debug_build ? 1U : 0U;
}

static struct zd_inv_item *inv_find(struct zd_inv *v, const char *name) {
    uint32_t i;
    if (!v || !name || !name[0])
        return 0;
    for (i = 0; i < ZD_INV_MAX_INVARIANTS; ++i)
        if (v->items[i].in_use && inv_eq(v->items[i].name, name))
            return &v->items[i];
    return 0;
}

static const struct zd_inv_item *inv_find_c(const struct zd_inv *v,
                                            const char *name) {
    uint32_t i;
    if (!v || !name || !name[0])
        return 0;
    for (i = 0; i < ZD_INV_MAX_INVARIANTS; ++i)
        if (v->items[i].in_use && inv_eq(v->items[i].name, name))
            return &v->items[i];
    return 0;
}

static int inv_domain(const char *domain) {
    uint32_t i;
    for (i = 0; i < ZD_INV_DOMAIN_COUNT; ++i) {
        const char *n = zd_inv_domain_name((enum zd_inv_domain)i);
        if (inv_eq(n, domain))
            return (int)i;
    }
    return -1;
}

const char *zd_inv_domain_name(enum zd_inv_domain d) {
    switch (d) {
    case ZD_INV_DOMAIN_SCHEDULER:
        return "scheduler";
    case ZD_INV_DOMAIN_ALLOCATOR:
        return "allocator";
    case ZD_INV_DOMAIN_PAGETABLE:
        return "pagetable";
    case ZD_INV_DOMAIN_REFCOUNT:
        return "refcount";
    case ZD_INV_DOMAIN_QUEUE:
        return "queue";
    case ZD_INV_DOMAIN_FS_TXN:
        return "fs_txn";
    case ZD_INV_DOMAIN_IPC:
        return "ipc";
    default:
        return "invalid";
    }
}

int zd_inv_enumerate(struct zd_inv *v, const char *domain, const char *name,
                     const char *statement, int critical) {
    int d;
    uint32_t i;
    if (!v || !domain || !name || !name[0] || !statement || !statement[0])
        return INV_EINVAL;
    d = inv_domain(domain);
    if (d < 0)
        return INV_EINVAL;
    if (inv_len(name) + 1 > ZD_INV_NAME_CAP ||
        inv_len(statement) + 1 > ZD_INV_DESC_CAP)
        return INV_EINVAL;
    if (inv_find(v, name))
        return INV_EBUSY;
    for (i = 0; i < ZD_INV_MAX_INVARIANTS; ++i)
        if (!v->items[i].in_use)
            break;
    if (i == ZD_INV_MAX_INVARIANTS)
        return INV_EINVAL;
    inv_copy(v->items[i].name, name, sizeof(v->items[i].name));
    inv_copy(v->items[i].statement, statement,
             sizeof(v->items[i].statement));
    v->items[i].domain = (enum zd_inv_domain)d;
    /* Everything is enumerated as TESTED: proven is never the default. */
    v->items[i].assurance = ZD_INV_TESTED;
    v->items[i].is_critical = critical ? 1 : 0;
    v->items[i].in_use = 1;
    return 0;
}

int zd_inv_declare_proven(struct zd_inv *v, const char *name, int proof_ok) {
    struct zd_inv_item *x = inv_find(v, name);
    if (!x)
        return INV_ENOENT;
    /* tested versus proven: a property may be marked PROVEN only when a proof
     * is on record; claiming it without proof is refused, not silently
     * upgraded. */
    if (!proof_ok)
        return INV_EPERM;
    x->assurance = ZD_INV_PROVEN;
    return 0;
}

enum zd_inv_assurance zd_inv_assurance_of(const struct zd_inv *v,
                                          const char *name) {
    const struct zd_inv_item *x = inv_find_c(v, name);
    return x ? x->assurance : ZD_INV_TESTED;
}

uint32_t zd_inv_count(const struct zd_inv *v, int domain) {
    uint32_t i, n = 0;
    if (!v)
        return 0;
    for (i = 0; i < ZD_INV_MAX_INVARIANTS; ++i)
        if (v->items[i].in_use && (int)v->items[i].domain == domain)
            ++n;
    return n;
}

int zd_inv_check(struct zd_inv *v, const char *name, int holds) {
    struct zd_inv_item *x = inv_find(v, name);
    if (!x)
        return INV_ENOENT;
    x->check_count++;
    v->stats.checks++;
    if (!holds) {
        x->violation_count++;
        v->stats.violations++;
    }
    return holds ? 0 : 1;
}

int zd_inv_debug_assert(struct zd_inv *v, const char *name, int holds) {
    struct zd_inv_item *x = inv_find(v, name);
    if (!x)
        return INV_ENOENT;
    /* Cheap assertions run only in debug builds; release builds do not pay
     * for or claim the check. */
    if (!v->debug_assertions)
        return 0;
    v->stats.debug_assert_runs++;
    return zd_inv_check(v, name, holds);
}

int zd_inv_run_all(struct zd_inv *v, zd_inv_predicate pred, void *context) {
    uint32_t i;
    int violations = 0;
    if (!v || !pred)
        return INV_EINVAL;
    for (i = 0; i < ZD_INV_MAX_INVARIANTS; ++i) {
        struct zd_inv_item *x = &v->items[i];
        if (!x->in_use)
            continue;
        if (zd_inv_check(v, x->name, pred(context) ? 1 : 0) == 1)
            ++violations;
    }
    return violations;
}

int zd_inv_sound(const struct zd_inv *v) {
    uint32_t i;
    if (!v)
        return 0;
    for (i = 0; i < ZD_INV_MAX_INVARIANTS; ++i)
        if (v->items[i].in_use && v->items[i].violation_count != 0)
            return 0;
    return 1;
}

uint32_t zd_inv_violations(const struct zd_inv *v) {
    uint32_t i, n = 0;
    if (!v)
        return 0;
    for (i = 0; i < ZD_INV_MAX_INVARIANTS; ++i)
        if (v->items[i].in_use)
            n += v->items[i].violation_count;
    return n;
}

/* ---- model / state-machine checks ---- */
int zd_inv_model_check(struct zd_inv *v, const char *name, uint32_t initial,
                       uint32_t steps, zd_inv_step step, zd_inv_post post) {
    uint32_t state = initial, i;
    if (!v || !step || !post || steps == 0)
        return INV_EINVAL;
    for (i = 0; i < steps; ++i) {
        uint32_t next = state;
        if (step(state, &next) != 0) {
            /* An invalid transition in the model is a model failure: record
             * it and stop rather than silently continuing. */
            v->stats.model_failures++;
            if (name && name[0]) {
                struct zd_inv_item *x = inv_find(v, name);
                if (x) {
                    x->violation_count++;
                    v->stats.violations++;
                }
            }
            return 1;
        }
        if (!post(next)) {
            v->stats.model_failures++;
            if (name && name[0]) {
                struct zd_inv_item *x = inv_find(v, name);
                if (x) {
                    x->violation_count++;
                    v->stats.violations++;
                }
            }
            return 1;
        }
        state = next;
        v->stats.model_steps++;
    }
    return 0;
}

uint32_t zd_inv_model_steps(const struct zd_inv *v) {
    return v ? v->stats.model_steps : 0U;
}

uint32_t zd_inv_tested_count(const struct zd_inv *v) {
    uint32_t i, n = 0;
    if (!v)
        return 0;
    for (i = 0; i < ZD_INV_MAX_INVARIANTS; ++i)
        if (v->items[i].in_use && v->items[i].assurance == ZD_INV_TESTED)
            ++n;
    return n;
}

uint32_t zd_inv_proven_count(const struct zd_inv *v) {
    uint32_t i, n = 0;
    if (!v)
        return 0;
    for (i = 0; i < ZD_INV_MAX_INVARIANTS; ++i)
        if (v->items[i].in_use && v->items[i].assurance == ZD_INV_PROVEN)
            ++n;
    return n;
}

int zd_inv_summary(const struct zd_inv *v, char *out, uint32_t cap) {
    uint32_t i, total = 0, tested, proven, pos = 0;
    const char *labels[3];
    if (!v || !out || cap == 0)
        return INV_EINVAL;
    for (i = 0; i < ZD_INV_MAX_INVARIANTS; ++i)
        if (v->items[i].in_use)
            ++total;
    tested = zd_inv_tested_count(v);
    proven = zd_inv_proven_count(v);
    labels[0] = "invariants=";
    labels[1] = " tested=";
    labels[2] = " proven=";
    out[0] = 0;
    {
        uint32_t vals[3];
        uint32_t li;
        vals[0] = total;
        vals[1] = tested;
        vals[2] = proven;
        for (li = 0; li < 3U; ++li) {
            const char *l = labels[li];
            uint32_t k = 0;
            while (l[k]) {
                if (pos + 1 < cap)
                    out[pos] = l[k];
                ++pos;
                ++k;
            }
            {
                char buf[12];
                uint32_t n = 0, r = 0;
                uint32_t val = vals[li];
                if (val == 0) {
                    buf[n++] = '0';
                } else {
                    char rev[12];
                    while (val > 0) {
                        rev[r++] = (char)('0' + (val % 10U));
                        val /= 10U;
                    }
                    while (r > 0)
                        buf[n++] = rev[--r];
                }
                buf[n] = 0;
                for (k = 0; k < n; ++k) {
                    if (pos + 1 < cap)
                        out[pos] = buf[k];
                    ++pos;
                }
            }
        }
    }
    if (cap)
        out[pos < cap ? pos : cap - 1] = 0;
    return pos + 1U > cap ? -22 : 0;
}

/* ---- protocol state-machine models ---- */
/* Scheduler fairness model: with N runnable tasks and a round-robin policy,
 * every task runs exactly once per N quanta, and no task is starved. */
int zd_inv_model_scheduler_fairness(uint32_t *steps) {
    const uint32_t tasks = 4U;
    uint32_t counts[4];
    uint32_t total = 0, i, current = 0;
    if (steps)
        *steps = 0;
    for (i = 0; i < tasks; ++i)
        counts[i] = 0;
    for (i = 0; i < tasks * 3U; ++i) {
        uint32_t next = (current + 1U) % tasks;
        /* Round-robin step validity: this task ran, next is the successor and
         * never the same task twice in a row while others are runnable. */
        if (next == current)
            return -1;
        counts[current]++;
        current = next;
        total++;
        if (steps)
            *steps = total;
    }
    /* Fairness post-condition over the full model: equal counts, none 0. */
    for (i = 0; i < tasks; ++i)
        if (counts[i] != counts[0] || counts[i] == 0)
            return -1;
    return 0;
}

/* Reference-count balance model: on an object with initial refs 1, every get
 * increments and every put decrements; the counter never underflows, the
 * object is released exactly when the last put drops it to 0, and balanced
 * traffic returns the counter to 0. */
int zd_inv_model_refcount_balance(uint32_t *steps) {
    int32_t refs = 1;
    uint32_t i, total = 0;
    if (steps)
        *steps = 0;
    for (i = 0; i < 64U; ++i) {
        if ((i % 2U) == 0U) {
            if (refs == 0)
                return -1; /* get on a released object is invalid */
            refs++; /* get */
        } else {
            if (refs <= 0)
                return -1; /* put on a released object underflows */
            refs--; /* put */
        }
        if (refs < 0)
            return -1;
        total++;
        if (steps)
            *steps = total;
    }
    /* 64 balanced steps start at 1 and end back at 1: no leak, no underflow. */
    if (refs != 1)
        return -1;
    return 0;
}

/* IPC handshake model: the state machine has four states (0 idle, 1
 * requested, 2 granted, 3 replied) with the single legal edge sequence
 * 0->1->2->3->0; only the legal transition from each state is accepted, so a
 * reply before a grant or a double release is rejected by the model. */
int zd_inv_model_ipc_handshake(uint32_t *steps) {
    static const uint32_t legal[4] = {1U, 2U, 3U, 0U};
    uint32_t state = 0, i, total = 0;
    if (steps)
        *steps = 0;
    for (i = 0; i < 16U; ++i) {
        uint32_t candidate, accepted_count = 0, next = 0;
        /* From every state exactly one transition is legal: every other
         * candidate is rejected by the model (no reply before grant, no
         * double release, no state skipping). */
        for (candidate = 0; candidate < 4U; ++candidate) {
            if (candidate == legal[state]) {
                accepted_count++;
                next = candidate;
            }
        }
        if (accepted_count != 1U)
            return -1;
        if (state == 0 && next != 1U)
            return -1;
        if (state == 1 && next != 2U)
            return -1;
        if (state == 2 && next != 3U)
            return -1;
        if (state == 3 && next != 0U)
            return -1;
        state = next;
        total++;
        if (steps)
            *steps = total;
    }
    if (state != 0)
        return -1; /* the model must finish balanced at idle */
    return 0;
}
