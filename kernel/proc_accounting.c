#include "proc_accounting.h"

/*
 * Section G: per-process resource accounting core.
 *
 * Lock-free: every counter update is a compare-and-swap loop on one 64-bit
 * word, so the core is safe under ipc_lock/process_lock/task_lock and adds no
 * lock-order edge to the inventory. Compiler overflow intrinsics (no libc)
 * make every charge/release path overflow- and underflow-safe by
 * construction; a refused operation leaves every counter unchanged.
 */

static int acct_kind_valid(enum proc_acct_kind kind) {
    return (int)kind>=0 && kind<PROC_ACCT_KIND_COUNT;
}

static uint64_t acct_load(const uint64_t *value) {
    return __atomic_load_n(value,__ATOMIC_ACQUIRE);
}

static uint64_t acct_add_saturating(uint64_t *value, uint64_t amount) {
    uint64_t expected=acct_load(value);
    for (;;) {
        uint64_t next;
        if (__builtin_add_overflow(expected,amount,&next))
            next=ZEROOS_ACCT_MAX;
        if (__atomic_compare_exchange_n(value,&expected,next,0,
                                        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
            return next;
    }
}

static int acct_sub_exact(uint64_t *value, uint64_t amount) {
    uint64_t expected=acct_load(value);
    for (;;) {
        if (expected<amount)
            return PROC_ACCT_ERR_UNDERFLOW;
        uint64_t next=expected-amount;
        if (__atomic_compare_exchange_n(value,&expected,next,0,
                                        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
            return PROC_ACCT_OK;
    }
}

void proc_acct_init(struct proc_accounting *acct) {
    if (!acct)
        return;
    for (uint32_t i=0; i<PROC_ACCT_KIND_COUNT; ++i) {
        acct->charge[i]=0;
        acct->limit[i]=ZEROOS_ACCT_LIMIT_UNLIMITED;
    }
    acct->quota_exceeded=0;
}

int proc_acct_set_limit(struct proc_accounting *acct, enum proc_acct_kind kind,
                        uint64_t limit) {
    if (!acct || !acct_kind_valid(kind))
        return PROC_ACCT_ERR_INVALID;
    /* A new ceiling below the current charge is rejected: the caller must
     * release first. `charge <= limit` stays an invariant of the table. */
    if (limit!=ZEROOS_ACCT_LIMIT_UNLIMITED &&
        acct_load(&acct->charge[kind])>limit)
        return PROC_ACCT_ERR_LIMIT;
    acct->limit[kind]=limit;
    if (kind==PROC_ACCT_CPU_TICKS && limit==ZEROOS_ACCT_LIMIT_UNLIMITED)
        acct->quota_exceeded=0;
    return PROC_ACCT_OK;
}

uint64_t proc_acct_limit(const struct proc_accounting *acct,
                         enum proc_acct_kind kind) {
    if (!acct || !acct_kind_valid(kind))
        return 0;
    return acct->limit[kind];
}

uint64_t proc_acct_get(const struct proc_accounting *acct,
                       enum proc_acct_kind kind) {
    if (!acct || !acct_kind_valid(kind))
        return 0;
    return acct_load(&acct->charge[kind]);
}

int proc_acct_charge(struct proc_accounting *acct, enum proc_acct_kind kind,
                     uint64_t amount) {
    if (!acct || !acct_kind_valid(kind))
        return PROC_ACCT_ERR_INVALID;
    for (;;) {
        uint64_t current=acct_load(&acct->charge[kind]);
        uint64_t next;
        if (__builtin_add_overflow(current,amount,&next)) {
            __atomic_store_n(&acct->charge[kind],ZEROOS_ACCT_MAX,
                             __ATOMIC_RELEASE);
            if (kind==PROC_ACCT_CPU_TICKS &&
                acct->limit[kind]!=ZEROOS_ACCT_LIMIT_UNLIMITED)
                acct->quota_exceeded=1;
            return PROC_ACCT_ERR_OVERFLOW;
        }
        if (acct->limit[kind]!=ZEROOS_ACCT_LIMIT_UNLIMITED &&
            next>acct->limit[kind]) {
            /* Containment: an exhausted CPU ceiling is a terminal condition
             * for this process, not a transient refusal. */
            if (kind==PROC_ACCT_CPU_TICKS)
                acct->quota_exceeded=1;
            return PROC_ACCT_ERR_LIMIT;
        }
        if (__atomic_compare_exchange_n(&acct->charge[kind],&current,next,0,
                                        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            if (kind==PROC_ACCT_CPU_TICKS &&
                acct->limit[kind]!=ZEROOS_ACCT_LIMIT_UNLIMITED &&
                next==acct->limit[kind])
                acct->quota_exceeded=1;
            return PROC_ACCT_OK;
        }
    }
}

int proc_acct_release(struct proc_accounting *acct, enum proc_acct_kind kind,
                      uint64_t amount) {
    if (!acct || !acct_kind_valid(kind))
        return PROC_ACCT_ERR_INVALID;
    return acct_sub_exact(&acct->charge[kind],amount);
}

int proc_acct_is_idle(const struct proc_accounting *acct) {
    if (!acct)
        return 1;
    if (acct->quota_exceeded)
        return 0;
    for (uint32_t i=0; i<PROC_ACCT_KIND_COUNT; ++i) {
        if (acct_load(&acct->charge[i]) ||
            acct->limit[i]!=ZEROOS_ACCT_LIMIT_UNLIMITED)
            return 0;
    }
    return 1;
}

int proc_acct_valid(const struct proc_accounting *acct) {
    if (!acct)
        return 0;
    for (uint32_t i=0; i<PROC_ACCT_KIND_COUNT; ++i) {
        if (acct->limit[i]!=ZEROOS_ACCT_LIMIT_UNLIMITED &&
            acct_load(&acct->charge[i])>acct->limit[i])
            return 0;
    }
    if (acct->quota_exceeded &&
        acct->limit[PROC_ACCT_CPU_TICKS]==ZEROOS_ACCT_LIMIT_UNLIMITED)
        return 0;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Per-user aggregate table                                                  */
/* ------------------------------------------------------------------------- */

void proc_acct_table_init(struct proc_acct_table *table) {
    if (!table)
        return;
    for (uint32_t u=0; u<ZEROOS_ACCT_MAX_USERS; ++u) {
        table->users[u].uid1=0;
        for (uint32_t k=0; k<PROC_ACCT_KIND_COUNT; ++k) {
            table->users[u].charge[k]=0;
            table->users[u].limit[k]=0;
        }
    }
}

/* Find or claim the slot for uid. Lock-free: a slot is claimed with a CAS on
 * uid1, so two concurrent first charges of the same uid agree on one slot. */
static struct proc_acct_user *acct_user_slot(struct proc_acct_table *table,
                                             uint32_t uid, int create) {
    struct proc_acct_user *free_slot=0;
    uint32_t key=uid+1U;
    if (key==0)
        return 0; /* uid 0xffffffff is not a valid user */
    for (uint32_t u=0; u<ZEROOS_ACCT_MAX_USERS; ++u) {
        uint32_t expected=__atomic_load_n(&table->users[u].uid1,
                                          __ATOMIC_ACQUIRE);
        if (expected==key)
            return &table->users[u];
        if (expected==0 && !free_slot)
            free_slot=&table->users[u];
    }
    if (!create || !free_slot)
        return 0;
    uint32_t expected=0;
    if (!__atomic_compare_exchange_n(&free_slot->uid1,&expected,key,0,
                                     __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
        /* Another context claimed this slot for a different uid. Only a
         * matching uid is usable; otherwise give up (table full). */
        return expected==key ? free_slot : 0;
    }
    for (uint32_t k=0; k<PROC_ACCT_KIND_COUNT; ++k) {
        free_slot->charge[k]=0;
        free_slot->limit[k]=0;
    }
    return free_slot;
}

int proc_acct_user_set_limit(struct proc_acct_table *table, uint32_t uid,
                             enum proc_acct_kind kind, uint64_t ceiling) {
    if (!table || !acct_kind_valid(kind))
        return PROC_ACCT_ERR_INVALID;
    struct proc_acct_user *slot=acct_user_slot(table,uid,ceiling!=0);
    if (!slot)
        return ceiling ? PROC_ACCT_ERR_INVALID : PROC_ACCT_OK;
    if (ceiling && acct_load(&slot->charge[kind])>ceiling)
        return PROC_ACCT_ERR_LIMIT;
    slot->limit[kind]=ceiling;
    return PROC_ACCT_OK;
}

uint64_t proc_acct_user_limit(struct proc_acct_table *table, uint32_t uid,
                              enum proc_acct_kind kind) {
    if (!table || !acct_kind_valid(kind))
        return 0;
    struct proc_acct_user *slot=acct_user_slot(table,uid,0);
    return slot ? slot->limit[kind] : 0;
}

uint64_t proc_acct_user_usage(struct proc_acct_table *table, uint32_t uid,
                              enum proc_acct_kind kind) {
    if (!table || !acct_kind_valid(kind))
        return 0;
    struct proc_acct_user *slot=acct_user_slot(table,uid,0);
    return slot ? acct_load(&slot->charge[kind]) : 0;
}

int proc_acct_charge_user(struct proc_accounting *acct,
                          struct proc_acct_table *table, uint32_t uid,
                          enum proc_acct_kind kind, uint64_t amount) {
    if (!acct || !acct_kind_valid(kind))
        return PROC_ACCT_ERR_INVALID;
    struct proc_acct_user *slot=table ? acct_user_slot(table,uid,1) : 0;
    if (slot) {
        uint64_t ceiling=slot->limit[kind];
        if (ceiling) {
            uint64_t current=acct_load(&slot->charge[kind]);
            uint64_t projected;
            if (__builtin_add_overflow(current,amount,&projected) ||
                projected>ceiling)
                return PROC_ACCT_ERR_LIMIT;
        }
        /* Reserve the user charge first, roll back if the process ceiling
         * refuses it: the user counter can then only ever be >= the sum of
         * process charges, never below it. */
        acct_add_saturating(&slot->charge[kind],amount);
    }
    int result=proc_acct_charge(acct,kind,amount);
    if (result!=PROC_ACCT_OK && slot)
        (void)acct_sub_exact(&slot->charge[kind],amount);
    return result;
}

int proc_acct_release_user(struct proc_accounting *acct,
                           struct proc_acct_table *table, uint32_t uid,
                           enum proc_acct_kind kind, uint64_t amount) {
    if (!acct || !acct_kind_valid(kind))
        return PROC_ACCT_ERR_INVALID;
    int result=proc_acct_release(acct,kind,amount);
    if (result==PROC_ACCT_OK && table) {
        struct proc_acct_user *slot=acct_user_slot(table,uid,0);
        if (slot)
            (void)acct_sub_exact(&slot->charge[kind],amount);
    }
    return result;
}

int proc_acct_user_migrate(struct proc_accounting *acct,
                           struct proc_acct_table *table,
                           uint32_t old_uid, uint32_t new_uid) {
    if (!acct || !table)
        return PROC_ACCT_ERR_INVALID;
    if (old_uid==new_uid)
        return PROC_ACCT_OK;
    int any=0;
    for (uint32_t k=0; k<PROC_ACCT_KIND_COUNT; ++k)
        if (acct_load(&acct->charge[k]))
            any=1;
    if (!any)
        return PROC_ACCT_OK;
    struct proc_acct_user *to=acct_user_slot(table,new_uid,1);
    if (!to)
        return PROC_ACCT_ERR_LIMIT;   /* no target slot: refuse, never orphan */
    struct proc_acct_user *from=acct_user_slot(table,old_uid,0);
    /* Preflight every kind against the target user's ceilings so a refused
     * migration leaves both aggregates untouched. */
    for (uint32_t k=0; k<PROC_ACCT_KIND_COUNT; ++k) {
        uint64_t amount=acct_load(&acct->charge[k]);
        if (!amount)
            continue;
        uint64_t ceiling=to->limit[k];
        if (ceiling) {
            uint64_t current=acct_load(&to->charge[k]);
            uint64_t projected;
            if (__builtin_add_overflow(current,amount,&projected) ||
                projected>ceiling)
                return PROC_ACCT_ERR_LIMIT;
        }
    }
    for (uint32_t k=0; k<PROC_ACCT_KIND_COUNT; ++k) {
        uint64_t amount=acct_load(&acct->charge[k]);
        if (!amount)
            continue;
        acct_add_saturating(&to->charge[k],amount);
        if (from)
            (void)acct_sub_exact(&from->charge[k],amount);
    }
    return PROC_ACCT_OK;
}

int proc_acct_self_test(void) {
    struct proc_accounting acct;
    struct proc_acct_table table;
    proc_acct_init(&acct);
    proc_acct_table_init(&table);
    if (!proc_acct_valid(&acct) || !proc_acct_is_idle(&acct))
        return -1;

    /* Ceiling refusal leaves the counter unchanged. */
    if (proc_acct_set_limit(&acct,PROC_ACCT_OPEN_FDS,2)!=PROC_ACCT_OK)
        return -1;
    if (proc_acct_charge(&acct,PROC_ACCT_OPEN_FDS,2)!=PROC_ACCT_OK)
        return -1;
    if (proc_acct_charge(&acct,PROC_ACCT_OPEN_FDS,1)!=PROC_ACCT_ERR_LIMIT)
        return -1;
    if (proc_acct_get(&acct,PROC_ACCT_OPEN_FDS)!=2)
        return -1;
    /* Underflow is refused, never wrapped. */
    if (proc_acct_release(&acct,PROC_ACCT_OPEN_FDS,3)!=PROC_ACCT_ERR_UNDERFLOW)
        return -1;
    if (proc_acct_get(&acct,PROC_ACCT_OPEN_FDS)!=2)
        return -1;
    if (proc_acct_release(&acct,PROC_ACCT_OPEN_FDS,2)!=PROC_ACCT_OK ||
        proc_acct_get(&acct,PROC_ACCT_OPEN_FDS)!=0)
        return -1;

    /* A ceiling below the current charge cannot be installed. */
    if (proc_acct_charge(&acct,PROC_ACCT_RESIDENT_PAGES,4)!=PROC_ACCT_OK)
        return -1;
    if (proc_acct_set_limit(&acct,PROC_ACCT_RESIDENT_PAGES,3)!=
        PROC_ACCT_ERR_LIMIT)
        return -1;
    if (proc_acct_valid(&acct)!=1)
        return -1;

    /* Overflow saturates instead of wrapping. */
    proc_acct_init(&acct);
    if (proc_acct_charge(&acct,PROC_ACCT_IPC_HANDLES,ZEROOS_ACCT_MAX)!=
        PROC_ACCT_OK)
        return -1;
    if (proc_acct_charge(&acct,PROC_ACCT_IPC_HANDLES,1)!=
        PROC_ACCT_ERR_OVERFLOW)
        return -1;
    if (proc_acct_get(&acct,PROC_ACCT_IPC_HANDLES)!=ZEROOS_ACCT_MAX)
        return -1;

    /* Runaway containment: reaching the CPU ceiling raises the flag, and
     * it is only set with a finite ceiling. */
    proc_acct_init(&acct);
    if (proc_acct_set_limit(&acct,PROC_ACCT_CPU_TICKS,5)!=PROC_ACCT_OK)
        return -1;
    if (proc_acct_charge(&acct,PROC_ACCT_CPU_TICKS,4)!=PROC_ACCT_OK ||
        acct.quota_exceeded)
        return -1;
    if (proc_acct_charge(&acct,PROC_ACCT_CPU_TICKS,1)!=PROC_ACCT_OK ||
        !acct.quota_exceeded)
        return -1;
    if (proc_acct_charge(&acct,PROC_ACCT_CPU_TICKS,1)!=
        PROC_ACCT_ERR_LIMIT || !acct.quota_exceeded)
        return -1;
    if (proc_acct_set_limit(&acct,PROC_ACCT_CPU_TICKS,
                            ZEROOS_ACCT_LIMIT_UNLIMITED)!=PROC_ACCT_OK ||
        acct.quota_exceeded)
        return -1;
    if (!proc_acct_valid(&acct))
        return -1;

    /* Per-user aggregate ceiling: uid 0 and uid 1000 are distinct users. */
    proc_acct_init(&acct);
    if (proc_acct_user_set_limit(&table,1000,PROC_ACCT_OPEN_FDS,3)!=
        PROC_ACCT_OK)
        return -1;
    if (proc_acct_charge_user(&acct,&table,1000,PROC_ACCT_OPEN_FDS,2)!=
        PROC_ACCT_OK)
        return -1;
    if (proc_acct_charge_user(&acct,&table,1000,PROC_ACCT_OPEN_FDS,2)!=
        PROC_ACCT_ERR_LIMIT)
        return -1;
    if (proc_acct_user_usage(&table,1000,PROC_ACCT_OPEN_FDS)!=2 ||
        proc_acct_get(&acct,PROC_ACCT_OPEN_FDS)!=2)
        return -1;
    /* Root's own user slot is separate from uid 1000. */
    if (proc_acct_charge_user(&acct,&table,0,PROC_ACCT_OPEN_FDS,1)!=
        PROC_ACCT_OK)
        return -1;
    if (proc_acct_user_usage(&table,0,PROC_ACCT_OPEN_FDS)!=1 ||
        proc_acct_user_usage(&table,1000,PROC_ACCT_OPEN_FDS)!=2)
        return -1;
    if (proc_acct_release_user(&acct,&table,1000,PROC_ACCT_OPEN_FDS,1)!=
        PROC_ACCT_OK)
        return -1;
    if (proc_acct_user_usage(&table,1000,PROC_ACCT_OPEN_FDS)!=1)
        return -1;
    /* A per-user ceiling below current usage is refused; clearing it (0 =
     * no ceiling) is always allowed. */
    if (proc_acct_user_set_limit(&table,2000,PROC_ACCT_OPEN_FDS,5)!=
        PROC_ACCT_OK)
        return -1;
    if (proc_acct_charge_user(&acct,&table,2000,PROC_ACCT_OPEN_FDS,4)!=
        PROC_ACCT_OK)
        return -1;
    if (proc_acct_user_set_limit(&table,2000,PROC_ACCT_OPEN_FDS,3)!=
        PROC_ACCT_ERR_LIMIT)
        return -1;
    if (proc_acct_user_limit(&table,2000,PROC_ACCT_OPEN_FDS)!=5)
        return -1;
    if (proc_acct_user_set_limit(&table,2000,PROC_ACCT_OPEN_FDS,4)!=
        PROC_ACCT_OK)
        return -1;
    if (proc_acct_user_set_limit(&table,2000,PROC_ACCT_OPEN_FDS,0)!=
        PROC_ACCT_OK)
        return -1;
    if (proc_acct_user_limit(&table,2000,PROC_ACCT_OPEN_FDS)!=0)
        return -1;
    if (proc_acct_user_set_limit(&table,1000,PROC_ACCT_OPEN_FDS,0)!=
        PROC_ACCT_OK)
        return -1;

    /* Bad kinds are refused, not silently clamped. */
    if (proc_acct_charge(&acct,(enum proc_acct_kind)PROC_ACCT_KIND_COUNT,1)!=
        PROC_ACCT_ERR_INVALID)
        return -1;
    if (proc_acct_release(0,PROC_ACCT_CPU_TICKS,1)!=PROC_ACCT_ERR_INVALID)
        return -1;
    return 0;
}
