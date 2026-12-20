/* ZEROOS Documentation Consistency Ledger (Section AC).
 *
 * Closes the DOCUMENTATION CONSISTENCY gap: a machine-checkable evidence
 * ledger that refuses a claim stronger than its evidence, checks that
 * architecture and code agree, tracks tested hardware devices, reflects the
 * actual roadmap stage, keeps requirements separate from certification
 * evidence, requires workload/hardware/configuration for every performance
 * number, versioned compatibility matrices, explicit security limitations,
 * an explicit unsupported-feature list, evidence links for every
 * certification item and a historical marker for retired designs instead of a
 * silent rewrite. Freestanding, fixed capacity, no heap.
 * Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_DOCLEDGER_H
#define ZEROOS_DESKTOP_DOCLEDGER_H

#include <stdint.h>

#define ZD_DOC_MAX_CLAIMS 24
#define ZD_DOC_MAX_DEVICES 16
#define ZD_DOC_MAX_PERF 8
#define ZD_DOC_MAX_COMPAT 8
#define ZD_DOC_MAX_RETIRED 8
#define ZD_DOC_TITLE_CAP 48
#define ZD_DOC_TEXT_CAP 64
#define ZD_DOC_EVIDENCE_CAP 96
#define ZD_DOC_REF_CAP 48

enum zd_doc_strength {
    ZD_DOC_UNSUPPORTED = 0, /* explicitly listed as unsupported */
    ZD_DOC_CLAIMED = 1,     /* requirement/aspiration, not certified */
    ZD_DOC_TESTED = 2,      /* backed by an executable test */
    ZD_DOC_CERTIFIED = 3    /* certified, requires linked evidence */
};

struct zd_doc_claim {
    char title[ZD_DOC_TITLE_CAP];
    char evidence[ZD_DOC_EVIDENCE_CAP];
    enum zd_doc_strength claimed;
    enum zd_doc_strength backed;
    uint8_t requirement;
    uint8_t certification;
    uint8_t in_use;
};

struct zd_doc_device {
    char name[ZD_DOC_TEXT_CAP];
    char tested_with[ZD_DOC_TITLE_CAP];
    uint8_t tested;
    uint8_t in_use;
};

struct zd_doc_perf {
    char metric[ZD_DOC_TITLE_CAP];
    uint32_t value;
    char workload[ZD_DOC_TEXT_CAP];
    char hardware[ZD_DOC_TEXT_CAP];
    char configuration[ZD_DOC_TEXT_CAP];
    uint8_t complete;
    uint8_t in_use;
};

struct zd_doc_compat {
    char name[ZD_DOC_TITLE_CAP];
    char versions[ZD_DOC_TEXT_CAP];
    char matrix_ref[ZD_DOC_REF_CAP];
    uint8_t versioned;
    uint8_t in_use;
};

struct zd_doc_retired {
    char name[ZD_DOC_TITLE_CAP];
    char replaced_by[ZD_DOC_TITLE_CAP];
    uint8_t historical;
    uint8_t in_use;
};

struct zd_docledger {
    struct zd_doc_claim claims[ZD_DOC_MAX_CLAIMS];
    struct zd_doc_device devices[ZD_DOC_MAX_DEVICES];
    struct zd_doc_perf perf[ZD_DOC_MAX_PERF];
    struct zd_doc_compat compat[ZD_DOC_MAX_COMPAT];
    struct zd_doc_retired retired[ZD_DOC_MAX_RETIRED];
    uint32_t roadmap_stage;
    uint32_t code_stage;
    uint32_t security_limitations;
    uint32_t unsupported_listed;
    uint32_t unsupported_strength_violations;
    uint32_t overclaim_requests;
    struct {
        uint32_t claims;
        uint32_t evidence_links;
        uint32_t strength_refusals;
        uint32_t retired_marked;
    } stats;
};

void zd_doc_init(struct zd_docledger *d);

/* ---- claims, strength and evidence ---- */
int zd_doc_claim(struct zd_docledger *d, const char *title,
                 enum zd_doc_strength strength);
/* Backs a claim with executable evidence. A claim can never be backed at a
 * strength higher than its evidence: attempting to certify without evidence
 * is refused and counted, never silently accepted. */
int zd_doc_back(struct zd_docledger *d, const char *title,
                enum zd_doc_strength evidence_strength,
                const char *evidence_ref);
/* 1 when the claim's declared strength is supported by its backing evidence;
 * 0 when the document claims more than its evidence (over-claim). */
int zd_doc_claim_supported(const struct zd_docledger *d, const char *title);
uint32_t zd_doc_overclaims(const struct zd_docledger *d);
/* A claim stronger than its evidence is refused at claim time. */
int zd_doc_set_strength(struct zd_docledger *d, const char *title,
                        enum zd_doc_strength strength);

/* ---- requirements vs certification evidence ---- */
int zd_doc_mark_requirement(struct zd_docledger *d, const char *title);
int zd_doc_mark_certification(struct zd_docledger *d, const char *title);
/* 1 only when the item is a certification item AND has a linked evidence
 * reference; requirements are never counted as certification evidence. */
int zd_doc_certification_linked(const struct zd_docledger *d,
                                const char *title);
uint32_t zd_doc_certification_items(const struct zd_docledger *d);
uint32_t zd_doc_requirement_items(const struct zd_docledger *d);

/* ---- tested hardware devices ---- */
int zd_doc_device(struct zd_docledger *d, const char *name,
                  const char *tested_with, int tested);
uint32_t zd_doc_tested_devices(const struct zd_docledger *d);

/* ---- roadmap stage ---- */
int zd_doc_roadmap(struct zd_docledger *d, uint32_t doc_stage,
                   uint32_t code_stage);
int zd_doc_roadmap_agrees(const struct zd_docledger *d);

/* ---- performance numbers ---- */
/* Every performance number requires a workload, hardware and configuration:
 * an incomplete entry is refused rather than reported bare. */
int zd_doc_perf(struct zd_docledger *d, const char *metric, uint32_t value,
                const char *workload, const char *hardware,
                const char *configuration);
uint32_t zd_doc_perf_complete(const struct zd_docledger *d);

/* ---- versioned compatibility matrices ---- */
int zd_doc_compat_register(struct zd_docledger *d, const char *name,
                           const char *versions, const char *matrix_ref);
int zd_doc_compat_versioned(const struct zd_docledger *d, const char *name);

/* ---- explicit limitations, unsupported list, retired designs ---- */
int zd_doc_security_limitation(struct zd_docledger *d);
uint32_t zd_doc_security_limitations(const struct zd_docledger *d);
int zd_doc_unsupported(struct zd_docledger *d, const char *feature);
int zd_doc_retire(struct zd_docledger *d, const char *name,
                  const char *replaced_by);
int zd_doc_retired_is_historical(const struct zd_docledger *d,
                                 const char *name);

/* ---- whole-document consistency check ---- */
/* Returns 1 only when every claim is supported by its evidence, no
 * certification item is missing its evidence link, roadmap and code stages
 * agree, every performance entry is complete and every compatibility entry is
 * versioned. */
int zd_doc_consistent(const struct zd_docledger *d);

#endif /* ZEROOS_DESKTOP_DOCLEDGER_H */
