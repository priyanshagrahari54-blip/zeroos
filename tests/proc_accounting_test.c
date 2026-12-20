/* Host test for the Section G per-process resource accounting core. */
#include <assert.h>
#include <stdio.h>
#include "proc_accounting.h"

int main(void) {
    struct proc_accounting a;
    struct proc_acct_table table;

    /* --- pristine table --- */
    proc_acct_init(&a);
    proc_acct_table_init(&table);
    assert(proc_acct_valid(&a));
    assert(proc_acct_is_idle(&a));
    assert(proc_acct_get(&a, PROC_ACCT_CPU_TICKS) == 0);
    assert(proc_acct_limit(&a, PROC_ACCT_CPU_TICKS) == ZEROOS_ACCT_LIMIT_UNLIMITED);

    /* --- ceiling refusal leaves the counter unchanged --- */
    assert(proc_acct_set_limit(&a, PROC_ACCT_OPEN_FDS, 2) == PROC_ACCT_OK);
    assert(proc_acct_charge(&a, PROC_ACCT_OPEN_FDS, 2) == PROC_ACCT_OK);
    assert(proc_acct_charge(&a, PROC_ACCT_OPEN_FDS, 1) == PROC_ACCT_ERR_LIMIT);
    assert(proc_acct_get(&a, PROC_ACCT_OPEN_FDS) == 2);
    assert(proc_acct_valid(&a));

    /* --- subtract never wraps --- */
    assert(proc_acct_release(&a, PROC_ACCT_OPEN_FDS, 3) == PROC_ACCT_ERR_UNDERFLOW);
    assert(proc_acct_get(&a, PROC_ACCT_OPEN_FDS) == 2);
    assert(proc_acct_release(&a, PROC_ACCT_OPEN_FDS, 2) == PROC_ACCT_OK);
    assert(proc_acct_get(&a, PROC_ACCT_OPEN_FDS) == 0);

    /* --- a ceiling below current charge cannot be installed --- */
    assert(proc_acct_charge(&a, PROC_ACCT_RESIDENT_PAGES, 4) == PROC_ACCT_OK);
    assert(proc_acct_set_limit(&a, PROC_ACCT_RESIDENT_PAGES, 3) ==
           PROC_ACCT_ERR_LIMIT);
    assert(proc_acct_valid(&a));

    /* --- overflow saturates, never wraps --- */
    proc_acct_init(&a);
    assert(proc_acct_charge(&a, PROC_ACCT_IPC_HANDLES, ZEROOS_ACCT_MAX) ==
           PROC_ACCT_OK);
    assert(proc_acct_charge(&a, PROC_ACCT_IPC_HANDLES, 1) ==
           PROC_ACCT_ERR_OVERFLOW);
    assert(proc_acct_get(&a, PROC_ACCT_IPC_HANDLES) == ZEROOS_ACCT_MAX);
    assert(proc_acct_release(&a, PROC_ACCT_IPC_HANDLES, ZEROOS_ACCT_MAX) ==
           PROC_ACCT_OK);
    assert(proc_acct_get(&a, PROC_ACCT_IPC_HANDLES) == 0);

    /* --- runaway containment: the CPU ceiling raises the flag --- */
    proc_acct_init(&a);
    assert(proc_acct_set_limit(&a, PROC_ACCT_CPU_TICKS, 5) == PROC_ACCT_OK);
    assert(proc_acct_charge(&a, PROC_ACCT_CPU_TICKS, 4) == PROC_ACCT_OK);
    assert(a.quota_exceeded == 0);
    assert(proc_acct_charge(&a, PROC_ACCT_CPU_TICKS, 1) == PROC_ACCT_OK);
    assert(a.quota_exceeded == 1);
    assert(proc_acct_charge(&a, PROC_ACCT_CPU_TICKS, 1) == PROC_ACCT_ERR_LIMIT);
    assert(a.quota_exceeded == 1);
    assert(proc_acct_is_idle(&a) == 0);
    /* lifting the ceiling clears the flag */
    assert(proc_acct_set_limit(&a, PROC_ACCT_CPU_TICKS,
                               ZEROOS_ACCT_LIMIT_UNLIMITED) == PROC_ACCT_OK);
    assert(a.quota_exceeded == 0);
    assert(proc_acct_valid(&a));

    /* --- per-user aggregate ceiling with distinct uids (incl. root 0) --- */
    proc_acct_init(&a);
    assert(proc_acct_user_set_limit(&table, 1000, PROC_ACCT_OPEN_FDS, 3) ==
           PROC_ACCT_OK);
    assert(proc_acct_charge_user(&a, &table, 1000, PROC_ACCT_OPEN_FDS, 2) ==
           PROC_ACCT_OK);
    assert(proc_acct_charge_user(&a, &table, 1000, PROC_ACCT_OPEN_FDS, 2) ==
           PROC_ACCT_ERR_LIMIT);
    assert(proc_acct_user_usage(&table, 1000, PROC_ACCT_OPEN_FDS) == 2);
    assert(proc_acct_get(&a, PROC_ACCT_OPEN_FDS) == 2);
    assert(proc_acct_charge_user(&a, &table, 0, PROC_ACCT_OPEN_FDS, 1) ==
           PROC_ACCT_OK);
    assert(proc_acct_user_usage(&table, 0, PROC_ACCT_OPEN_FDS) == 1);
    assert(proc_acct_user_usage(&table, 1000, PROC_ACCT_OPEN_FDS) == 2);
    assert(proc_acct_release_user(&a, &table, 1000, PROC_ACCT_OPEN_FDS, 1) ==
           PROC_ACCT_OK);
    assert(proc_acct_user_usage(&table, 1000, PROC_ACCT_OPEN_FDS) == 1);
    assert(proc_acct_user_limit(&table, 1000, PROC_ACCT_OPEN_FDS) == 3);
    /* a per-user ceiling below current usage is refused; clearing is not */
    assert(proc_acct_user_set_limit(&table, 2000, PROC_ACCT_OPEN_FDS, 5) ==
           PROC_ACCT_OK);
    assert(proc_acct_charge_user(&a, &table, 2000, PROC_ACCT_OPEN_FDS, 4) ==
           PROC_ACCT_OK);
    assert(proc_acct_user_set_limit(&table, 2000, PROC_ACCT_OPEN_FDS, 3) ==
           PROC_ACCT_ERR_LIMIT);
    assert(proc_acct_user_limit(&table, 2000, PROC_ACCT_OPEN_FDS) == 5);
    assert(proc_acct_user_set_limit(&table, 2000, PROC_ACCT_OPEN_FDS, 4) ==
           PROC_ACCT_OK);
    assert(proc_acct_user_set_limit(&table, 2000, PROC_ACCT_OPEN_FDS, 0) ==
           PROC_ACCT_OK);
    assert(proc_acct_user_limit(&table, 2000, PROC_ACCT_OPEN_FDS) == 0);
    assert(proc_acct_user_set_limit(&table, 1000, PROC_ACCT_OPEN_FDS, 0) ==
           PROC_ACCT_OK);

    /* --- credential migration re-books outstanding charges (SETCRED) --- */
    proc_acct_init(&a);
    proc_acct_table_init(&table);
    assert(proc_acct_charge_user(&a, &table, 0, PROC_ACCT_OPEN_FDS, 2) ==
           PROC_ACCT_OK);
    assert(proc_acct_charge_user(&a, &table, 0, PROC_ACCT_CPU_TICKS, 5) ==
           PROC_ACCT_OK);
    assert(proc_acct_user_usage(&table, 0, PROC_ACCT_OPEN_FDS) == 2);
    assert(proc_acct_user_usage(&table, 0, PROC_ACCT_CPU_TICKS) == 5);
    assert(proc_acct_user_migrate(&a, &table, 0, 1000) == PROC_ACCT_OK);
    assert(proc_acct_user_usage(&table, 0, PROC_ACCT_OPEN_FDS) == 0);
    assert(proc_acct_user_usage(&table, 0, PROC_ACCT_CPU_TICKS) == 0);
    assert(proc_acct_user_usage(&table, 1000, PROC_ACCT_OPEN_FDS) == 2);
    assert(proc_acct_user_usage(&table, 1000, PROC_ACCT_CPU_TICKS) == 5);
    /* the process-side charges are untouched by the re-book */
    assert(proc_acct_get(&a, PROC_ACCT_OPEN_FDS) == 2);
    assert(proc_acct_get(&a, PROC_ACCT_CPU_TICKS) == 5);
    /* a release now debits the new user's aggregate exactly */
    assert(proc_acct_release_user(&a, &table, 1000, PROC_ACCT_OPEN_FDS, 1) ==
           PROC_ACCT_OK);
    assert(proc_acct_user_usage(&table, 1000, PROC_ACCT_OPEN_FDS) == 1);
    /* a target-user ceiling below the moved charge refuses the migration and
     * leaves both aggregates untouched (the process still holds 5 CPU ticks
     * and 1 open fd, so a CPU ceiling of 4 must block the whole move) */
    assert(proc_acct_user_set_limit(&table, 2000, PROC_ACCT_CPU_TICKS, 4) ==
           PROC_ACCT_OK);
    assert(proc_acct_user_migrate(&a, &table, 1000, 2000) ==
           PROC_ACCT_ERR_LIMIT);
    assert(proc_acct_user_usage(&table, 1000, PROC_ACCT_CPU_TICKS) == 5);
    assert(proc_acct_user_usage(&table, 1000, PROC_ACCT_OPEN_FDS) == 1);
    assert(proc_acct_user_usage(&table, 2000, PROC_ACCT_CPU_TICKS) == 0);
    assert(proc_acct_user_usage(&table, 2000, PROC_ACCT_OPEN_FDS) == 0);
    /* raising the ceiling to the exact charge allows the whole migration */
    assert(proc_acct_user_set_limit(&table, 2000, PROC_ACCT_CPU_TICKS, 5) ==
           PROC_ACCT_OK);
    assert(proc_acct_user_migrate(&a, &table, 1000, 2000) == PROC_ACCT_OK);
    assert(proc_acct_user_usage(&table, 1000, PROC_ACCT_CPU_TICKS) == 0);
    assert(proc_acct_user_usage(&table, 2000, PROC_ACCT_CPU_TICKS) == 5);
    assert(proc_acct_user_usage(&table, 2000, PROC_ACCT_OPEN_FDS) == 1);
    /* same-uid migration is a no-op; bad pointers are refused */
    assert(proc_acct_user_migrate(&a, &table, 1000, 1000) == PROC_ACCT_OK);
    assert(proc_acct_user_migrate(NULL, &table, 1000, 2000) ==
           PROC_ACCT_ERR_INVALID);

    /* --- bad inputs --- */
    assert(proc_acct_charge(&a, (enum proc_acct_kind)PROC_ACCT_KIND_COUNT, 1) ==
           PROC_ACCT_ERR_INVALID);
    assert(proc_acct_release(NULL, PROC_ACCT_CPU_TICKS, 1) ==
           PROC_ACCT_ERR_INVALID);
    assert(proc_acct_valid(NULL) == 0);

    /* --- the boot self-test agrees --- */
    assert(proc_acct_self_test() == 0);

    printf("proc_accounting_test: PASS\n");
    return 0;
}
