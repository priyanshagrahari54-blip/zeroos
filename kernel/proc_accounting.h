#ifndef ZEROOS_PROC_ACCOUNTING_H
#define ZEROOS_PROC_ACCOUNTING_H

/*
 * Per-process resource accounting (Section G of
 * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md).
 *
 * One pure, host-testable core that every resource counter goes through, so
 * the invariants hold by construction instead of by convention:
 *
 *   1. Counters are 64-bit charges updated with atomic compare-and-swap. An
 *      add that would overflow saturates at ZEROOS_ACCT_MAX and reports
 *      PROC_ACCT_ERR_OVERFLOW; a subtract larger than the current charge is
 *      refused (never wraps). Accounting cannot overflow or underflow.
 *   2. Limits are 64-bit ceilings; ZEROOS_ACCT_LIMIT_UNLIMITED means no
 *      ceiling. A ceiling can never be lowered below the current charge, so
 *      `charge <= limit` is an invariant of the table.
 *   3. A runaway process is contained by the same table: CPU ticks, resident
 *      pages, open descriptors, IPC handles, shared-memory handles and
 *      children each have a charge and a ceiling, and a refusal is a clean
 *      error (never an OOM or a hang). Virtual size has no separate counter
 *      because mappings are eagerly populated (no demand paging): the
 *      address-space page ceiling is the virtual-size limit and RSS is the
 *      charge.
 *   4. When a CPU-tick charge reaches its ceiling the table raises
 *      `quota_exceeded`, the containment flag the scheduling path reads.
 *   5. Per-user ceilings are the sum of the charges of that user's live
 *      processes. A fixed table keyed by uid keeps the running total per
 *      user, so the ceiling check is O(1) and every charge updates both the
 *      process counter and the user counter atomically.
 *
 * The table needs no lock: every operation is a CAS loop on one counter, so
 * it is safe to call from any context (including under ipc_lock or
 * process_lock) without introducing a lock-order edge.
 */

#include "types.h"

#define ZEROOS_ACCT_MAX (~0ULL)
#define ZEROOS_ACCT_LIMIT_UNLIMITED (~0ULL)
#define ZEROOS_ACCT_MAX_USERS 16U

/* Which resource a charge applies to. Values are stable; slots index
 * directly into struct proc_accounting.charge[]. */
enum proc_acct_kind {
    PROC_ACCT_CPU_TICKS = 0,   /* scheduler ticks the process consumed */
    PROC_ACCT_RESIDENT_PAGES,  /* user address-space pages mapped (RSS) */
    PROC_ACCT_OPEN_FDS,        /* open file descriptors */
    PROC_ACCT_IPC_HANDLES,     /* live IPC capability handles */
    PROC_ACCT_SHM_HANDLES,     /* live shared-memory handles */
    PROC_ACCT_CHILDREN,        /* live child processes */
    PROC_ACCT_KIND_COUNT
};

/* One accounted process. */
struct proc_accounting {
    uint64_t charge[PROC_ACCT_KIND_COUNT];
    uint64_t limit[PROC_ACCT_KIND_COUNT];
    uint32_t quota_exceeded;   /* CPU-tick ceiling reached: contain this process */
};

/* Per-user aggregate table: sum of the charges of that uid's live processes.
 * uid1 stores uid+1 (0 = free slot), so uid 0 (root) is representable. */
struct proc_acct_user {
    uint32_t uid1;
    uint64_t charge[PROC_ACCT_KIND_COUNT];
    uint64_t limit[PROC_ACCT_KIND_COUNT];
};

struct proc_acct_table {
    struct proc_acct_user users[ZEROOS_ACCT_MAX_USERS];
};

/* Outcome of one accounting operation. */
enum proc_acct_result {
    PROC_ACCT_OK = 0,
    PROC_ACCT_ERR_OVERFLOW = -1,   /* add would wrap; saturates */
    PROC_ACCT_ERR_UNDERFLOW = -2,  /* subtract exceeds current charge */
    PROC_ACCT_ERR_LIMIT = -3,      /* add would exceed the ceiling */
    PROC_ACCT_ERR_INVALID = -4     /* bad kind or pointer */
};

void proc_acct_init(struct proc_accounting *acct);
int proc_acct_set_limit(struct proc_accounting *acct, enum proc_acct_kind kind,
                        uint64_t limit);
uint64_t proc_acct_limit(const struct proc_accounting *acct,
                         enum proc_acct_kind kind);
int proc_acct_charge(struct proc_accounting *acct, enum proc_acct_kind kind,
                     uint64_t amount);
int proc_acct_release(struct proc_accounting *acct, enum proc_acct_kind kind,
                      uint64_t amount);
uint64_t proc_acct_get(const struct proc_accounting *acct,
                       enum proc_acct_kind kind);
/* True when the table is pristine (no charges, no ceilings, no flag). */
int proc_acct_is_idle(const struct proc_accounting *acct);
/* Validates internal consistency (no charge exceeds a finite limit, the
 * containment flag is only set with a finite CPU ceiling). 1 = valid. */
int proc_acct_valid(const struct proc_accounting *acct);

/* Per-user aggregate accounting. The table is lock-free; a user slot is
 * claimed on first use and uid 0 is a valid user. */
void proc_acct_table_init(struct proc_acct_table *table);
int proc_acct_user_set_limit(struct proc_acct_table *table, uint32_t uid,
                             enum proc_acct_kind kind, uint64_t ceiling);
uint64_t proc_acct_user_limit(struct proc_acct_table *table, uint32_t uid,
                              enum proc_acct_kind kind);
uint64_t proc_acct_user_usage(struct proc_acct_table *table, uint32_t uid,
                              enum proc_acct_kind kind);
/* Charge that enforces both the process ceiling and the per-user ceiling,
 * updating both counters atomically (rolls the user counter back if the
 * process charge is refused). */
int proc_acct_charge_user(struct proc_accounting *acct,
                          struct proc_acct_table *table, uint32_t uid,
                          enum proc_acct_kind kind, uint64_t amount);
/* Release that also debits the per-user counter. */
int proc_acct_release_user(struct proc_accounting *acct,
                           struct proc_acct_table *table, uint32_t uid,
                           enum proc_acct_kind kind, uint64_t amount);
/* Re-book every outstanding charge of `acct` from `old_uid`'s aggregate to
 * `new_uid`'s. A credential change (SETCRED) calls this before switching the
 * process's uid, so a charge booked under the old user is never orphaned:
 * every later release debits the user aggregate the process belongs to at
 * that moment. Changes nothing and returns PROC_ACCT_ERR_LIMIT when the new
 * user's ceiling would be exceeded by the move. */
int proc_acct_user_migrate(struct proc_accounting *acct,
                           struct proc_acct_table *table,
                           uint32_t old_uid, uint32_t new_uid);

/* Boot-path self-test; returns 0 on success. */
int proc_acct_self_test(void);

#endif
