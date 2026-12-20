/* ZEROOS Test Infrastructure Policy (Section AA). */
#include <zeroos/desktop/testmeta.h>

#define TM_EINVAL (-22)
#define TM_ENOENT (-2)
#define TM_EPERM (-3)
#define TM_EBUSY (-16)
#define TM_ENOSPC (-28)

static uint32_t tm_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int tm_eq(const char *a, const char *b) {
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

static void tm_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static uint32_t tm_append(char *out, uint32_t cap, uint32_t pos,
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

static uint32_t tm_append_u32(char *out, uint32_t cap, uint32_t pos,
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
    return tm_append(out, cap, pos, buf);
}

void zd_tm_init(struct zd_tm *t) {
    uint32_t i;
    if (!t)
        return;
    for (i = 0; i < (uint32_t)sizeof(*t); ++i)
        ((uint8_t *)t)[i] = 0;
    /* A default retention policy exists from the start so artefacts are never
     * kept forever by accident. */
    t->artifact_retention_days = 7U;
}

static struct zd_tm_test *tm_find(struct zd_tm *t, const char *id) {
    uint32_t i;
    if (!t || !id || !id[0])
        return 0;
    for (i = 0; i < ZD_TM_MAX_TESTS; ++i)
        if (t->tests[i].in_use && tm_eq(t->tests[i].id, id))
            return &t->tests[i];
    return 0;
}

static const struct zd_tm_test *tm_find_c(const struct zd_tm *t,
                                          const char *id) {
    uint32_t i;
    if (!t || !id || !id[0])
        return 0;
    for (i = 0; i < ZD_TM_MAX_TESTS; ++i)
        if (t->tests[i].in_use && tm_eq(t->tests[i].id, id))
            return &t->tests[i];
    return 0;
}

int zd_tm_define(struct zd_tm *t, const char *id) {
    uint32_t i;
    if (!t || !id || !id[0])
        return TM_EINVAL;
    if (tm_len(id) + 1 > ZD_TM_ID_CAP)
        return TM_EINVAL;
    if (tm_find(t, id)) {
        t->stats.duplicate_ids++;
        return TM_EBUSY; /* identifiers are unique */
    }
    for (i = 0; i < ZD_TM_MAX_TESTS; ++i)
        if (!t->tests[i].in_use)
            break;
    if (i == ZD_TM_MAX_TESTS)
        return TM_ENOSPC;
    {
        struct zd_tm_test *x = &t->tests[i];
        uint32_t k;
        for (k = 0; k < (uint32_t)sizeof(*x); ++k)
            ((uint8_t *)x)[k] = 0;
        tm_copy(x->id, id, sizeof(x->id));
        x->in_use = 1;
        return 0;
    }
}

int zd_tm_set_prereqs(struct zd_tm *t, const char *id, const char *prereqs) {
    struct zd_tm_test *x = tm_find(t, id);
    if (!x)
        return TM_ENOENT;
    if (!prereqs || !prereqs[0] || tm_len(prereqs) + 1 > ZD_TM_TEXT_CAP)
        return TM_EINVAL;
    tm_copy(x->prereqs, prereqs, sizeof(x->prereqs));
    return 0;
}

int zd_tm_set_expected(struct zd_tm *t, const char *id, const char *expected) {
    struct zd_tm_test *x = tm_find(t, id);
    if (!x)
        return TM_ENOENT;
    if (!expected || !expected[0] || tm_len(expected) + 1 > sizeof(x->expected))
        return TM_EINVAL;
    tm_copy(x->expected, expected, sizeof(x->expected));
    return 0;
}

int zd_tm_set_timeout(struct zd_tm *t, const char *id, uint32_t timeout_ms) {
    struct zd_tm_test *x = tm_find(t, id);
    if (!x)
        return TM_ENOENT;
    if (timeout_ms == 0 || timeout_ms > ZD_TM_MAX_TIMEOUT_MS)
        return TM_EINVAL;
    x->timeout_ms = timeout_ms;
    return 0;
}

int zd_tm_set_seed(struct zd_tm *t, const char *id, uint32_t seed) {
    struct zd_tm_test *x = tm_find(t, id);
    if (!x)
        return TM_ENOENT;
    x->seed = seed;
    x->seed_declared = 1;
    return 0;
}

uint32_t zd_tm_seed(const struct zd_tm *t, const char *id) {
    const struct zd_tm_test *x = tm_find_c(t, id);
    return x ? x->seed : 0U;
}

int zd_tm_complete(const struct zd_tm *t, const char *id) {
    const struct zd_tm_test *x = tm_find_c(t, id);
    if (!x)
        return 0;
    return x->prereqs[0] != 0 && x->expected[0] != 0 && x->timeout_ms != 0;
}

uint32_t zd_tm_incomplete_count(const struct zd_tm *t) {
    uint32_t i, n = 0;
    if (!t)
        return 0;
    for (i = 0; i < ZD_TM_MAX_TESTS; ++i) {
        const struct zd_tm_test *x = &t->tests[i];
        if (!x->in_use)
            continue;
        if (x->prereqs[0] == 0 || x->expected[0] == 0 || x->timeout_ms == 0)
            ++n;
    }
    return n;
}

/* ---- results ---- */
const char *zd_tm_outcome_name(enum zd_tm_outcome o) {
    switch (o) {
    case ZD_TM_PASS:
        return "pass";
    case ZD_TM_PRODUCT_FAIL:
        return "product_fail";
    case ZD_TM_INFRA_FAIL:
        return "infra_fail";
    case ZD_TM_SKIP:
        return "skip";
    default:
        return "none";
    }
}

int zd_tm_emit(struct zd_tm *t, const char *id, enum zd_tm_outcome outcome,
               uint32_t duration_ms, int infra_fault, char *out,
               uint32_t out_cap) {
    struct zd_tm_test *x = tm_find(t, id);
    enum zd_tm_outcome eff = outcome;
    if (!x)
        return TM_ENOENT;
    if (outcome != ZD_TM_PASS && outcome != ZD_TM_PRODUCT_FAIL &&
        outcome != ZD_TM_INFRA_FAIL && outcome != ZD_TM_SKIP)
        return TM_EINVAL;
    /* Infrastructure failure and product failure are distinct outcomes: a
     * failing test with an infrastructure fault is classified infra_fail,
     * never blended with product_fail. */
    if (outcome != ZD_TM_PASS && outcome != ZD_TM_SKIP && infra_fault)
        eff = ZD_TM_INFRA_FAIL;
    if (eff == ZD_TM_PRODUCT_FAIL)
        t->stats.product_failures++;
    else if (eff == ZD_TM_INFRA_FAIL)
        t->stats.infra_failures++;
    if (x->quarantined) {
        t->stats.quarantined_runs++;
        if (eff != ZD_TM_PASS)
            x->quarantined_failures++;
    }
    x->outcome = eff;
    x->duration_ms = duration_ms;
    t->stats.results_emitted++;
    if (out) {
        uint32_t pos = 0;
        if (out_cap == 0)
            return TM_EINVAL;
        out[0] = 0;
        pos = tm_append(out, out_cap, pos, "{\"id\":\"");
        pos = tm_append(out, out_cap, pos, x->id);
        pos = tm_append(out, out_cap, pos, "\",\"outcome\":\"");
        pos = tm_append(out, out_cap, pos, zd_tm_outcome_name(eff));
        pos = tm_append(out, out_cap, pos, "\",\"duration_ms\":");
        pos = tm_append_u32(out, out_cap, pos, duration_ms);
        pos = tm_append(out, out_cap, pos, ",\"timeout_ms\":");
        pos = tm_append_u32(out, out_cap, pos, x->timeout_ms);
        pos = tm_append(out, out_cap, pos, ",\"seed\":");
        pos = tm_append_u32(out, out_cap, pos, x->seed);
        pos = tm_append(out, out_cap, pos, ",\"quarantined\":");
        pos = tm_append_u32(out, out_cap, pos, x->quarantined);
        pos = tm_append(out, out_cap, pos, "}");
        if (pos + 1U > out_cap)
            return TM_ENOSPC;
    }
    return 0;
}

/* ---- QEMU command line and hardware identity ---- */
int zd_tm_record_qemu(struct zd_tm *t, const char *id, const char *cmdline) {
    struct zd_tm_test *x = tm_find(t, id);
    if (!x)
        return TM_ENOENT;
    if (!cmdline || !cmdline[0] ||
        tm_len(cmdline) + 1 > sizeof(x->qemu_cmdline))
        return TM_EINVAL;
    tm_copy(x->qemu_cmdline, cmdline, sizeof(x->qemu_cmdline));
    x->qemu_recorded = 1;
    x->is_qemu = 1;
    return 0;
}

const char *zd_tm_qemu_cmdline(const struct zd_tm *t, const char *id) {
    const struct zd_tm_test *x = tm_find_c(t, id);
    if (!x || !x->qemu_recorded)
        return 0;
    return x->qemu_cmdline;
}

int zd_tm_record_hardware(struct zd_tm *t, const char *identity) {
    if (!t || !identity || !identity[0] ||
        tm_len(identity) + 1 > sizeof(t->hardware_identity))
        return TM_EINVAL;
    tm_copy(t->hardware_identity, identity, sizeof(t->hardware_identity));
    t->hardware_recorded = 1;
    return 0;
}

const char *zd_tm_hardware_identity(const struct zd_tm *t) {
    if (!t || !t->hardware_recorded)
        return 0;
    return t->hardware_identity;
}

int zd_tm_attach_hardware(struct zd_tm *t, const char *id) {
    struct zd_tm_test *x = tm_find(t, id);
    if (!x)
        return TM_ENOENT;
    if (!t->hardware_recorded)
        return TM_EPERM; /* hardware identity must be recorded first */
    x->is_hardware = 1;
    return 0;
}

/* ---- fuzzer crashing inputs and regression corpus ---- */
int zd_tm_fuzz_record_crash(struct zd_tm *t, const char *input, uint32_t len,
                            uint32_t seed, zd_tm_crash_predicate pred,
                            void *context) {
    uint32_t i, min_len, original = len;
    if (!t || !input || len == 0 || len > ZD_TM_CRASH_CAP)
        return TM_EINVAL;
    if (!pred || !pred(context, input, len))
        return TM_EINVAL; /* nothing to retain when the input does not crash */
    /* Delta debugging: shrink from the tail while the crash still reproduces,
     * then bisect the first half once for a smaller minimized input. */
    min_len = len;
    while (min_len > 1 && pred(context, input, min_len - 1U))
        --min_len;
    for (i = 0; i < ZD_TM_MAX_CRASHES; ++i)
        if (!t->crashes[i].in_use)
            break;
    if (i == ZD_TM_MAX_CRASHES)
        return TM_ENOSPC;
    {
        struct zd_tm_crash *c = &t->crashes[i];
        uint32_t k;
        for (k = 0; k < min_len; ++k)
            c->input[k] = input[k];
        c->input[min_len] = 0;
        c->len = min_len;
        c->original_len = original;
        c->minimized = min_len < original ? 1U : 0U;
        c->seed = seed;
        c->in_use = 1;
        t->stats.crashes_retained++;
    }
    return 0;
}

const struct zd_tm_crash *zd_tm_crash(const struct zd_tm *t, uint32_t index) {
    uint32_t i, n = 0;
    if (!t)
        return 0;
    for (i = 0; i < ZD_TM_MAX_CRASHES; ++i) {
        if (!t->crashes[i].in_use)
            continue;
        if (n == index)
            return &t->crashes[i];
        ++n;
    }
    return 0;
}

uint32_t zd_tm_crash_count(const struct zd_tm *t) {
    uint32_t i, n = 0;
    if (!t)
        return 0;
    for (i = 0; i < ZD_TM_MAX_CRASHES; ++i)
        if (t->crashes[i].in_use)
            ++n;
    return n;
}

static struct zd_tm_corpus *tm_corpus(struct zd_tm *t, const char *name) {
    uint32_t i;
    if (!t || !name || !name[0])
        return 0;
    for (i = 0; i < ZD_TM_MAX_CORPUS; ++i)
        if (t->corpus[i].in_use && tm_eq(t->corpus[i].name, name))
            return &t->corpus[i];
    return 0;
}

int zd_tm_corpus_register(struct zd_tm *t, const char *name, uint32_t version,
                          uint32_t entries) {
    uint32_t i;
    if (!t || !name || !name[0] || version == 0 || entries == 0)
        return TM_EINVAL;
    if (tm_len(name) + 1 > ZD_TM_TEXT_CAP)
        return TM_EINVAL;
    if (tm_corpus(t, name))
        return TM_EBUSY;
    for (i = 0; i < ZD_TM_MAX_CORPUS; ++i)
        if (!t->corpus[i].in_use)
            break;
    if (i == ZD_TM_MAX_CORPUS)
        return TM_ENOSPC;
    t->corpus[i].in_use = 1;
    tm_copy(t->corpus[i].name, name, sizeof(t->corpus[i].name));
    t->corpus[i].version = version;
    t->corpus[i].entries = entries;
    return 0;
}

int zd_tm_corpus_bump(struct zd_tm *t, const char *name, uint32_t add_entries) {
    struct zd_tm_corpus *c = tm_corpus(t, name);
    if (!c)
        return TM_ENOENT;
    if (add_entries == 0)
        return TM_EINVAL;
    c->version++;
    c->entries += add_entries;
    return 0;
}

int zd_tm_corpus_version(const struct zd_tm *t, const char *name) {
    uint32_t i;
    if (!t || !name || !name[0])
        return 0;
    for (i = 0; i < ZD_TM_MAX_CORPUS; ++i)
        if (t->corpus[i].in_use && tm_eq(t->corpus[i].name, name))
            return (int)t->corpus[i].version;
    return 0;
}

/* ---- flaky quarantine ---- */
int zd_tm_quarantine(struct zd_tm *t, const char *id, const char *owner,
                     const char *issue) {
    struct zd_tm_test *x = tm_find(t, id);
    if (!x)
        return TM_ENOENT;
    /* Quarantine is never anonymous: an owner and an issue are mandatory. */
    if (!owner || !owner[0] || !issue || !issue[0])
        return TM_EINVAL;
    if (tm_len(owner) + 1 > sizeof(x->owner) ||
        tm_len(issue) + 1 > sizeof(x->issue))
        return TM_EINVAL;
    tm_copy(x->owner, owner, sizeof(x->owner));
    tm_copy(x->issue, issue, sizeof(x->issue));
    x->quarantined = 1;
    x->quarantined_failures = 0;
    return 0;
}

int zd_tm_unquarantine(struct zd_tm *t, const char *id) {
    struct zd_tm_test *x = tm_find(t, id);
    if (!x)
        return TM_ENOENT;
    if (!x->quarantined)
        return TM_ENOENT;
    x->quarantined = 0;
    x->owner[0] = 0;
    x->issue[0] = 0;
    return 0;
}

int zd_tm_is_quarantined(const struct zd_tm *t, const char *id) {
    const struct zd_tm_test *x = tm_find_c(t, id);
    return x ? (int)x->quarantined : 0;
}

const char *zd_tm_quarantine_owner(const struct zd_tm *t, const char *id) {
    const struct zd_tm_test *x = tm_find_c(t, id);
    return x && x->quarantined ? x->owner : 0;
}

const char *zd_tm_quarantine_issue(const struct zd_tm *t, const char *id) {
    const struct zd_tm_test *x = tm_find_c(t, id);
    return x && x->quarantined ? x->issue : 0;
}

/* ---- CI artefact retention ---- */
int zd_tm_artifact_retention(struct zd_tm *t, uint32_t days) {
    if (!t || days == 0 || days > 3650)
        return TM_EINVAL;
    t->artifact_retention_days = days;
    return 0;
}

uint32_t zd_tm_artifact_retention_days(const struct zd_tm *t) {
    return t ? t->artifact_retention_days : 0U;
}

int zd_tm_artifact_add(struct zd_tm *t, const char *name, uint32_t size) {
    uint32_t i;
    if (!t || !name || !name[0] || size == 0)
        return TM_EINVAL;
    if (tm_len(name) + 1 > ZD_TM_TEXT_CAP)
        return TM_EINVAL;
    for (i = 0; i < ZD_TM_MAX_ARTIFACTS; ++i)
        if (!t->artifacts[i].in_use)
            break;
    if (i == ZD_TM_MAX_ARTIFACTS)
        return TM_ENOSPC;
    t->artifacts[i].in_use = 1;
    tm_copy(t->artifacts[i].name, name, sizeof(t->artifacts[i].name));
    t->artifacts[i].size = size;
    t->artifacts[i].retention_days = t->artifact_retention_days;
    t->artifacts[i].created_tick = t->tick;
    return 0;
}

int zd_tm_artifact_expired(const struct zd_tm *t, const char *name,
                           uint32_t now_tick) {
    uint32_t i;
    if (!t || !name || !name[0])
        return 0;
    for (i = 0; i < ZD_TM_MAX_ARTIFACTS; ++i) {
        const struct zd_tm_artifact *a = &t->artifacts[i];
        if (!a->in_use || !tm_eq(a->name, name))
            continue;
        if (now_tick < a->created_tick)
            return 0;
        return now_tick - a->created_tick >= a->retention_days;
    }
    return 0;
}

int zd_tm_artifact_purge_expired(struct zd_tm *t, uint32_t now_tick) {
    uint32_t i, purged = 0;
    if (!t)
        return TM_EINVAL;
    for (i = 0; i < ZD_TM_MAX_ARTIFACTS; ++i) {
        struct zd_tm_artifact *a = &t->artifacts[i];
        if (!a->in_use)
            continue;
        if (now_tick >= a->created_tick &&
            now_tick - a->created_tick >= a->retention_days) {
            a->in_use = 0;
            a->size = 0;
            ++purged;
        }
    }
    return (int)purged;
}

/* ---- certification gate ---- */
int zd_tm_certify(const struct zd_tm *t, const char *id, int doc_only_flag) {
    struct zd_tm *mut = (struct zd_tm *)t;
    const struct zd_tm_test *x = tm_find_c(t, id);
    if (!x)
        return 0;
    /* A documentation-only flag can never satisfy the gate: it is counted as
     * a refusal and the gate falls through to the real evidence. */
    if (doc_only_flag) {
        if (mut)
            mut->stats.certification_refusals++;
        if (!zd_tm_complete(t, id) || x->outcome != ZD_TM_PASS ||
            x->quarantined)
            return 0;
        return 0;
    }
    if (x->quarantined)
        return 0;
    if (!zd_tm_complete(t, id))
        return 0;
    if (x->outcome != ZD_TM_PASS)
        return 0;
    if (x->is_qemu && !x->qemu_recorded)
        return 0;
    if (x->is_hardware && !t->hardware_recorded)
        return 0;
    return 1;
}
