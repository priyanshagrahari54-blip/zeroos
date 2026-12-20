/* ZEROOS Formal Invariants and Proof-Oriented Checks (Section AB).
 *
 * Closes the FORMAL INVARIANTS / PROOF-ORIENTED CHECKS gap: an enumerated,
 * checkable catalogue of the scheduler, allocator, page-table, reference-count,
 * queue, filesystem transaction and IPC invariants, cheap invariant assertions
 * runnable in debug builds, executable tests for the critical ones, small
 * model/state-machine checks for the complex protocols, and an explicit,
 * machine-checked distinction between properties that are tested by these
 * checks and properties that are formally proven (none are claimed beyond what
 * this catalogue actually checks). Freestanding, fixed capacity, no heap.
 * Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY.
 */
#ifndef ZEROOS_DESKTOP_INVARIANTS_H
#define ZEROOS_DESKTOP_INVARIANTS_H

#include <stdint.h>

#define ZD_INV_MAX_INVARIANTS 24
#define ZD_INV_NAME_CAP 40
#define ZD_INV_DESC_CAP 80
#define ZD_INV_MAX_PROOFS 12
#define ZD_INV_MODEL_CAP 48

enum zd_inv_domain {
    ZD_INV_DOMAIN_SCHEDULER = 0,
    ZD_INV_DOMAIN_ALLOCATOR,
    ZD_INV_DOMAIN_PAGETABLE,
    ZD_INV_DOMAIN_REFCOUNT,
    ZD_INV_DOMAIN_QUEUE,
    ZD_INV_DOMAIN_FS_TXN,
    ZD_INV_DOMAIN_IPC,
    ZD_INV_DOMAIN_COUNT
};

enum zd_inv_assurance {
    ZD_INV_TESTED = 0,    /* exercised by executable invariant checks */
    ZD_INV_PROVEN = 1     /* backed by a model proof on record */
};

struct zd_inv_item {
    char name[ZD_INV_NAME_CAP];
    char statement[ZD_INV_DESC_CAP];
    enum zd_inv_domain domain;
    enum zd_inv_assurance assurance;
    uint32_t check_count;
    uint32_t violation_count;
    uint8_t is_critical;
    uint8_t in_use;
};

struct zd_inv {
    struct zd_inv_item items[ZD_INV_MAX_INVARIANTS];
    uint32_t debug_assertions;
    struct {
        uint32_t checks;
        uint32_t violations;
        uint32_t debug_assert_runs;
        uint32_t model_steps;
        uint32_t model_failures;
    } stats;
};

void zd_inv_init(struct zd_inv *v, uint32_t debug_build);

/* ---- enumeration and registration ---- */
int zd_inv_enumerate(struct zd_inv *v, const char *domain, const char *name,
                     const char *statement, int critical);
/* Declares an invariant PROVEN only with a model proof on record: attempting
 * to declare PROVEN without proof_ok=1 is refused -3. */
int zd_inv_declare_proven(struct zd_inv *v, const char *name, int proof_ok);
enum zd_inv_assurance zd_inv_assurance_of(const struct zd_inv *v,
                                          const char *name);
uint32_t zd_inv_count(const struct zd_inv *v, int domain);
const char *zd_inv_domain_name(enum zd_inv_domain d);

/* ---- cheap checks and executable assertions ---- */
int zd_inv_check(struct zd_inv *v, const char *name, int holds);
int zd_inv_debug_assert(struct zd_inv *v, const char *name, int holds);
/* Runs every registered invariant predicate; returns the violation count. */
typedef int (*zd_inv_predicate)(void *context);
int zd_inv_run_all(struct zd_inv *v, zd_inv_predicate pred, void *context);
/* 0 when no invariant is currently violated (all violation_count == 0). */
int zd_inv_sound(const struct zd_inv *v);
uint32_t zd_inv_violations(const struct zd_inv *v);

/* ---- model / state-machine checks ---- */
/* Runs n steps of a deterministic finite state machine described by the
 * transition callback; verifies a post-condition after every step and counts
 * model failures. Returns 0 when every step held, 1 when a step failed. */
typedef int (*zd_inv_step)(uint32_t state, uint32_t *next);
typedef int (*zd_inv_post)(uint32_t state);
int zd_inv_model_check(struct zd_inv *v, const char *name, uint32_t initial,
                       uint32_t steps, zd_inv_step step, zd_inv_post post);
uint32_t zd_inv_model_steps(const struct zd_inv *v);

/* ---- tested versus proven ---- */
/* Writes a deterministic summary line: "invariants=N tested=T proven=P". */
int zd_inv_summary(const struct zd_inv *v, char *out, uint32_t cap);
uint32_t zd_inv_tested_count(const struct zd_inv *v);
uint32_t zd_inv_proven_count(const struct zd_inv *v);

/* ---- protocol state-machine models (executable) ---- */
/* Simple, checkable models of three complex protocols; each returns 0 when
 * the model holds over the entire state space exercised. */
int zd_inv_model_scheduler_fairness(uint32_t *steps);
int zd_inv_model_refcount_balance(uint32_t *steps);
int zd_inv_model_ipc_handshake(uint32_t *steps);

#endif /* ZEROOS_DESKTOP_INVARIANTS_H */
