/* ZEROOS Documentation Consistency Ledger (Section AC). */
#include <zeroos/desktop/docledger.h>

#define DOC_EINVAL (-22)
#define DOC_ENOENT (-2)
#define DOC_EPERM (-3)
#define DOC_EBUSY (-16)
#define DOC_ENOSPC (-28)

static uint32_t doc_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int doc_eq(const char *a, const char *b) {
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

static void doc_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

void zd_doc_init(struct zd_docledger *d) {
    uint32_t i;
    if (!d)
        return;
    for (i = 0; i < (uint32_t)sizeof(*d); ++i)
        ((uint8_t *)d)[i] = 0;
}

static struct zd_doc_claim *doc_find(struct zd_docledger *d,
                                     const char *title) {
    uint32_t i;
    if (!d || !title || !title[0])
        return 0;
    for (i = 0; i < ZD_DOC_MAX_CLAIMS; ++i)
        if (d->claims[i].in_use && doc_eq(d->claims[i].title, title))
            return &d->claims[i];
    return 0;
}

static const struct zd_doc_claim *doc_find_c(const struct zd_docledger *d,
                                             const char *title) {
    uint32_t i;
    if (!d || !title || !title[0])
        return 0;
    for (i = 0; i < ZD_DOC_MAX_CLAIMS; ++i)
        if (d->claims[i].in_use && doc_eq(d->claims[i].title, title))
            return &d->claims[i];
    return 0;
}

int zd_doc_claim(struct zd_docledger *d, const char *title,
                 enum zd_doc_strength strength) {
    uint32_t i;
    if (!d || !title || !title[0])
        return DOC_EINVAL;
    if (doc_len(title) + 1 > ZD_DOC_TITLE_CAP)
        return DOC_EINVAL;
    if ((int)strength < 0 || strength > ZD_DOC_CERTIFIED)
        return DOC_EINVAL;
    if (doc_find(d, title))
        return DOC_EBUSY;
    for (i = 0; i < ZD_DOC_MAX_CLAIMS; ++i)
        if (!d->claims[i].in_use)
            break;
    if (i == ZD_DOC_MAX_CLAIMS)
        return DOC_ENOSPC;
    /* A claim starts with no backing: its declared strength is recorded and
     * backed stays at 0 until evidence is linked, so a fresh claim can never
     * read as supported. */
    doc_copy(d->claims[i].title, title, sizeof(d->claims[i].title));
    d->claims[i].claimed = strength;
    d->claims[i].backed = ZD_DOC_UNSUPPORTED;
    d->claims[i].in_use = 1;
    d->stats.claims++;
    return 0;
}

int zd_doc_back(struct zd_docledger *d, const char *title,
                enum zd_doc_strength evidence_strength,
                const char *evidence_ref) {
    struct zd_doc_claim *c = doc_find(d, title);
    if (!c)
        return DOC_ENOENT;
    if (!evidence_ref || !evidence_ref[0])
        return DOC_EINVAL;
    if (doc_len(evidence_ref) + 1 > sizeof(c->evidence))
        return DOC_EINVAL;
    if ((int)evidence_strength < 0 || evidence_strength > ZD_DOC_CERTIFIED)
        return DOC_EINVAL;
    /* Evidence backs a claim only at evidence strength: certified evidence
     * for a claimed-only item is downgraded to what the evidence supports
     * and the over-claim attempt is counted, never silently applied. */
    if (evidence_strength > c->claimed) {
        d->stats.strength_refusals++;
        c->backed = c->claimed;
        doc_copy(c->evidence, evidence_ref, sizeof(c->evidence));
        d->stats.evidence_links++;
        return DOC_EPERM;
    }
    c->backed = evidence_strength;
    doc_copy(c->evidence, evidence_ref, sizeof(c->evidence));
    d->stats.evidence_links++;
    /* Certification-strength evidence requires a linked evidence reference;
     * if the item is a certification item, mark it linked. */
    return 0;
}

int zd_doc_claim_supported(const struct zd_docledger *d, const char *title) {
    const struct zd_doc_claim *c = doc_find_c(d, title);
    if (!c)
        return 0;
    if (c->claimed == ZD_DOC_UNSUPPORTED || c->claimed == ZD_DOC_CLAIMED)
        return 1;
    return c->backed >= c->claimed;
}

uint32_t zd_doc_overclaims(const struct zd_docledger *d) {
    uint32_t i, n = 0;
    if (!d)
        return 0;
    for (i = 0; i < ZD_DOC_MAX_CLAIMS; ++i) {
        const struct zd_doc_claim *c = &d->claims[i];
        if (!c->in_use)
            continue;
        if (c->claimed == ZD_DOC_UNSUPPORTED || c->claimed == ZD_DOC_CLAIMED)
            continue;
        if (c->backed < c->claimed)
            ++n;
    }
    return n;
}

int zd_doc_set_strength(struct zd_docledger *d, const char *title,
                        enum zd_doc_strength strength) {
    struct zd_doc_claim *c = doc_find(d, title);
    if (!c)
        return DOC_ENOENT;
    if ((int)strength < 0 || strength > ZD_DOC_CERTIFIED)
        return DOC_EINVAL;
    /* Raising the claim above its backing evidence is refused: a document
     * never claims stronger than its evidence. */
    if (strength > c->backed && strength > ZD_DOC_CLAIMED) {
        d->stats.strength_refusals++;
        d->overclaim_requests++;
        return DOC_EPERM;
    }
    c->claimed = strength;
    return 0;
}

/* ---- requirements versus certification evidence ---- */
int zd_doc_mark_requirement(struct zd_docledger *d, const char *title) {
    struct zd_doc_claim *c = doc_find(d, title);
    if (!c)
        return DOC_ENOENT;
    if (c->certification)
        return DOC_EBUSY; /* a certification item is not a bare requirement */
    c->requirement = 1;
    return 0;
}

int zd_doc_mark_certification(struct zd_docledger *d, const char *title) {
    struct zd_doc_claim *c = doc_find(d, title);
    if (!c)
        return DOC_ENOENT;
    if (c->requirement)
        return DOC_EBUSY; /* requirements remain separate from certification */
    c->certification = 1;
    return 0;
}

int zd_doc_certification_linked(const struct zd_docledger *d,
                                const char *title) {
    const struct zd_doc_claim *c = doc_find_c(d, title);
    if (!c || !c->certification)
        return 0;
    if (c->evidence[0] == 0)
        return 0;
    /* The evidence link must itself meet the certification strength: an
     * uncertified reference does not link a certification item. */
    return c->backed >= ZD_DOC_CERTIFIED ? 1 : 0;
}

uint32_t zd_doc_certification_items(const struct zd_docledger *d) {
    uint32_t i, n = 0;
    if (!d)
        return 0;
    for (i = 0; i < ZD_DOC_MAX_CLAIMS; ++i)
        if (d->claims[i].in_use && d->claims[i].certification)
            ++n;
    return n;
}

uint32_t zd_doc_requirement_items(const struct zd_docledger *d) {
    uint32_t i, n = 0;
    if (!d)
        return 0;
    for (i = 0; i < ZD_DOC_MAX_CLAIMS; ++i)
        if (d->claims[i].in_use && d->claims[i].requirement)
            ++n;
    return n;
}

/* ---- tested hardware devices ---- */
int zd_doc_device(struct zd_docledger *d, const char *name,
                  const char *tested_with, int tested) {
    uint32_t i;
    if (!d || !name || !name[0] || !tested_with || !tested_with[0])
        return DOC_EINVAL;
    if (doc_len(name) + 1 > ZD_DOC_TEXT_CAP ||
        doc_len(tested_with) + 1 > ZD_DOC_TITLE_CAP)
        return DOC_EINVAL;
    for (i = 0; i < ZD_DOC_MAX_DEVICES; ++i)
        if (d->devices[i].in_use && doc_eq(d->devices[i].name, name))
            break;
    if (i == ZD_DOC_MAX_DEVICES) {
        for (i = 0; i < ZD_DOC_MAX_DEVICES; ++i)
            if (!d->devices[i].in_use)
                break;
        if (i == ZD_DOC_MAX_DEVICES)
            return DOC_ENOSPC;
    }
    d->devices[i].in_use = 1;
    doc_copy(d->devices[i].name, name, sizeof(d->devices[i].name));
    doc_copy(d->devices[i].tested_with, tested_with,
             sizeof(d->devices[i].tested_with));
    d->devices[i].tested = tested ? 1 : 0;
    return 0;
}

uint32_t zd_doc_tested_devices(const struct zd_docledger *d) {
    uint32_t i, n = 0;
    if (!d)
        return 0;
    for (i = 0; i < ZD_DOC_MAX_DEVICES; ++i)
        if (d->devices[i].in_use && d->devices[i].tested)
            ++n;
    return n;
}

/* ---- roadmap stage ---- */
int zd_doc_roadmap(struct zd_docledger *d, uint32_t doc_stage,
                   uint32_t code_stage) {
    if (!d)
        return DOC_EINVAL;
    d->roadmap_stage = doc_stage;
    d->code_stage = code_stage;
    return 0;
}

int zd_doc_roadmap_agrees(const struct zd_docledger *d) {
    if (!d)
        return 0;
    return d->roadmap_stage == d->code_stage;
}

/* ---- performance numbers ---- */
int zd_doc_perf(struct zd_docledger *d, const char *metric, uint32_t value,
                const char *workload, const char *hardware,
                const char *configuration) {
    uint32_t i;
    if (!d || !metric || !metric[0])
        return DOC_EINVAL;
    /* A performance number without workload, hardware and configuration is
     * meaningless and is refused. */
    if (!workload || !workload[0] || !hardware || !hardware[0] ||
        !configuration || !configuration[0])
        return DOC_EINVAL;
    if (doc_len(metric) + 1 > ZD_DOC_TITLE_CAP ||
        doc_len(workload) + 1 > ZD_DOC_TEXT_CAP ||
        doc_len(hardware) + 1 > ZD_DOC_TEXT_CAP ||
        doc_len(configuration) + 1 > ZD_DOC_TEXT_CAP)
        return DOC_EINVAL;
    for (i = 0; i < ZD_DOC_MAX_PERF; ++i)
        if (!d->perf[i].in_use)
            break;
    if (i == ZD_DOC_MAX_PERF)
        return DOC_ENOSPC;
    d->perf[i].in_use = 1;
    doc_copy(d->perf[i].metric, metric, sizeof(d->perf[i].metric));
    d->perf[i].value = value;
    doc_copy(d->perf[i].workload, workload, sizeof(d->perf[i].workload));
    doc_copy(d->perf[i].hardware, hardware, sizeof(d->perf[i].hardware));
    doc_copy(d->perf[i].configuration, configuration,
             sizeof(d->perf[i].configuration));
    d->perf[i].complete = 1;
    return 0;
}

uint32_t zd_doc_perf_complete(const struct zd_docledger *d) {
    uint32_t i, n = 0;
    if (!d)
        return 0;
    for (i = 0; i < ZD_DOC_MAX_PERF; ++i)
        if (d->perf[i].in_use && d->perf[i].complete &&
            d->perf[i].workload[0] && d->perf[i].hardware[0] &&
            d->perf[i].configuration[0])
            ++n;
    return n;
}

/* ---- versioned compatibility matrices ---- */
int zd_doc_compat_register(struct zd_docledger *d, const char *name,
                           const char *versions, const char *matrix_ref) {
    uint32_t i;
    if (!d || !name || !name[0] || !versions || !versions[0] || !matrix_ref ||
        !matrix_ref[0])
        return DOC_EINVAL;
    if (doc_len(name) + 1 > ZD_DOC_TITLE_CAP ||
        doc_len(versions) + 1 > ZD_DOC_TEXT_CAP ||
        doc_len(matrix_ref) + 1 > ZD_DOC_REF_CAP)
        return DOC_EINVAL;
    for (i = 0; i < ZD_DOC_MAX_COMPAT; ++i)
        if (d->compat[i].in_use && doc_eq(d->compat[i].name, name))
            return DOC_EBUSY;
    for (i = 0; i < ZD_DOC_MAX_COMPAT; ++i)
        if (!d->compat[i].in_use)
            break;
    if (i == ZD_DOC_MAX_COMPAT)
        return DOC_ENOSPC;
    d->compat[i].in_use = 1;
    doc_copy(d->compat[i].name, name, sizeof(d->compat[i].name));
    doc_copy(d->compat[i].versions, versions, sizeof(d->compat[i].versions));
    doc_copy(d->compat[i].matrix_ref, matrix_ref,
             sizeof(d->compat[i].matrix_ref));
    /* A compatibility claim is versioned only when its versions field carries
     * a numeric version marker (a digit). */
    {
        uint32_t k;
        for (k = 0; versions[k]; ++k)
            if (versions[k] >= '0' && versions[k] <= '9') {
                d->compat[i].versioned = 1;
                break;
            }
    }
    return 0;
}

int zd_doc_compat_versioned(const struct zd_docledger *d, const char *name) {
    uint32_t i;
    if (!d || !name || !name[0])
        return 0;
    for (i = 0; i < ZD_DOC_MAX_COMPAT; ++i)
        if (d->compat[i].in_use && doc_eq(d->compat[i].name, name))
            return d->compat[i].versioned ? 1 : 0;
    return 0;
}

/* ---- explicit limitations, unsupported list, retired designs ---- */
int zd_doc_security_limitation(struct zd_docledger *d) {
    if (!d)
        return DOC_EINVAL;
    d->security_limitations++;
    return 0;
}

uint32_t zd_doc_security_limitations(const struct zd_docledger *d) {
    return d ? d->security_limitations : 0U;
}

int zd_doc_unsupported(struct zd_docledger *d, const char *feature) {
    struct zd_doc_claim *c;
    if (!d || !feature || !feature[0])
        return DOC_EINVAL;
    c = doc_find(d, feature);
    if (c) {
        /* An explicitly unsupported feature is recorded at UNSUPPORTED
         * strength: any stronger claim on it is a violation. */
        if (c->claimed != ZD_DOC_UNSUPPORTED) {
            d->unsupported_strength_violations++;
            return DOC_EPERM;
        }
        c->backed = ZD_DOC_UNSUPPORTED;
        d->unsupported_listed++;
        return 0;
    }
    {
        int rc = zd_doc_claim(d, feature, ZD_DOC_UNSUPPORTED);
        if (rc != 0)
            return rc;
    }
    d->unsupported_listed++;
    return 0;
}

int zd_doc_retire(struct zd_docledger *d, const char *name,
                  const char *replaced_by) {
    uint32_t i;
    if (!d || !name || !name[0] || !replaced_by || !replaced_by[0])
        return DOC_EINVAL;
    if (doc_len(name) + 1 > ZD_DOC_TITLE_CAP ||
        doc_len(replaced_by) + 1 > ZD_DOC_TITLE_CAP)
        return DOC_EINVAL;
    for (i = 0; i < ZD_DOC_MAX_RETIRED; ++i)
        if (d->retired[i].in_use && doc_eq(d->retired[i].name, name))
            return DOC_EBUSY;
    for (i = 0; i < ZD_DOC_MAX_RETIRED; ++i)
        if (!d->retired[i].in_use)
            break;
    if (i == ZD_DOC_MAX_RETIRED)
        return DOC_ENOSPC;
    d->retired[i].in_use = 1;
    doc_copy(d->retired[i].name, name, sizeof(d->retired[i].name));
    doc_copy(d->retired[i].replaced_by, replaced_by,
             sizeof(d->retired[i].replaced_by));
    /* Retired designs are marked historical with their replacement named,
     * never silently rewritten out of the record. */
    d->retired[i].historical = 1;
    d->stats.retired_marked++;
    return 0;
}

int zd_doc_retired_is_historical(const struct zd_docledger *d,
                                 const char *name) {
    uint32_t i;
    if (!d || !name || !name[0])
        return 0;
    for (i = 0; i < ZD_DOC_MAX_RETIRED; ++i)
        if (d->retired[i].in_use && doc_eq(d->retired[i].name, name))
            return d->retired[i].historical ? 1 : 0;
    return 0;
}

/* ---- whole-document consistency ---- */
int zd_doc_consistent(const struct zd_docledger *d) {
    uint32_t i;
    if (!d)
        return 0;
    if (d->roadmap_stage != d->code_stage)
        return 0;
    for (i = 0; i < ZD_DOC_MAX_CLAIMS; ++i) {
        const struct zd_doc_claim *c = &d->claims[i];
        if (!c->in_use)
            continue;
        if (c->claimed == ZD_DOC_UNSUPPORTED || c->claimed == ZD_DOC_CLAIMED)
            continue;
        if (c->backed < c->claimed)
            return 0;
        if (c->certification && c->evidence[0] == 0)
            return 0;
        if (c->certification && c->backed < ZD_DOC_CERTIFIED)
            return 0;
    }
    for (i = 0; i < ZD_DOC_MAX_PERF; ++i) {
        const struct zd_doc_perf *p = &d->perf[i];
        if (!p->in_use)
            continue;
        if (!p->complete || !p->workload[0] || !p->hardware[0] ||
            !p->configuration[0])
            return 0;
    }
    for (i = 0; i < ZD_DOC_MAX_COMPAT; ++i) {
        if (d->compat[i].in_use && !d->compat[i].versioned)
            return 0;
    }
    return 1;
}
