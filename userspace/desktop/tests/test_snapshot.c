/* Snapshot manager host tests (part B). */
#include <string.h>
#include "test_harness.h"
#include "update_test_crypto.h"
#include <zeroos/desktop/snapshot.h>

struct sn_log {
    int capture, restore, discard;
    int fail_capture, fail_restore, fail_discard;
    int clock, capture_order, discard_order;
    char restored_name[ZD_SNAP_NAME];
    char discarded_name[ZD_SNAP_NAME];
};
static int sn_cap(void *c, const char *n) {
    struct sn_log *l = c;
    (void)n;
    l->capture++;
    l->capture_order = ++l->clock;
    return l->fail_capture ? -5 : 0;
}
static int sn_res(void *c, const char *n) {
    struct sn_log *l = c;
    l->restore++;
    strncpy(l->restored_name, n, sizeof(l->restored_name) - 1U);
    return l->fail_restore ? -5 : 0;
}
static int sn_dis(void *c, const char *n) {
    struct sn_log *l = c;
    l->discard++;
    l->discard_order = ++l->clock;
    strncpy(l->discarded_name, n, sizeof(l->discarded_name) - 1U);
    return l->fail_discard ? -5 : 0;
}
static struct zd_snapshot_ops sn_ops(struct sn_log *l) {
    struct zd_snapshot_ops o = {0};
    o.capture = sn_cap;
    o.restore = sn_res;
    o.discard = sn_dis;
    o.ctx = l;
    return o;
}

struct sn_slot_backend {
    char active[ZD_UPDATE_SLOT_NAME_MAX];
    char inactive[ZD_UPDATE_SLOT_NAME_MAX];
    char previous[ZD_UPDATE_SLOT_NAME_MAX];
    char candidate[ZD_UPDATE_SLOT_NAME_MAX];
    uint8_t payload[ZD_UPDATE_VERIFY_MAX];
    uint32_t payload_len;
    uint8_t journal[ZD_UPDATE_JOURNAL_SIZE];
    uint32_t journal_len;
    uint32_t resolve_calls, stage_calls, activate_calls, rollback_calls;
    uint32_t abort_calls, commit_calls, finalize_calls, journal_writes;
    uint8_t pending, committed;
    int fail_resolve, fail_stage, fail_activate, fail_rollback;
    int fail_abort, fail_commit, fail_finalize, fail_journal;
};

static int slot_resolve(void *ctx, char *active, uint32_t active_cap,
                        char *inactive, uint32_t inactive_cap) {
    struct sn_slot_backend *b = ctx;
    if (!b || !active || !inactive || !active_cap || !inactive_cap)
        return -22;
    b->resolve_calls++;
    if (b->fail_resolve)
        return -5;
    if (strlen(b->active) + 1U > active_cap ||
        strlen(b->inactive) + 1U > inactive_cap)
        return -28;
    strcpy(active, b->active);
    strcpy(inactive, b->inactive);
    return 0;
}

static int slot_stage(void *ctx, const char *previous, const char *candidate,
                     const uint8_t *payload, uint32_t payload_len) {
    struct sn_slot_backend *b = ctx;
    if (!b || !previous || !candidate || !payload || !payload_len ||
        payload_len > sizeof(b->payload))
        return -22;
    b->stage_calls++;
    if (b->fail_stage)
        return -5;
    if (b->pending || strcmp(previous, b->active) != 0 ||
        strcmp(candidate, b->inactive) != 0)
        return -16;
    strcpy(b->previous, previous);
    strcpy(b->candidate, candidate);
    memcpy(b->payload, payload, payload_len);
    b->payload_len = payload_len;
    b->pending = 1;
    b->committed = 0;
    return 0;
}

static int slot_activate(void *ctx, const char *candidate) {
    struct sn_slot_backend *b = ctx;
    char swap[ZD_UPDATE_SLOT_NAME_MAX];
    if (!b || !candidate)
        return -22;
    b->activate_calls++;
    if (b->fail_activate)
        return -5;
    if (!b->pending || strcmp(candidate, b->candidate) != 0)
        return -2;
    strcpy(swap, b->active);
    strcpy(b->active, b->inactive);
    strcpy(b->inactive, swap);
    return 0;
}

static int slot_abort(void *ctx) {
    struct sn_slot_backend *b = ctx;
    if (!b)
        return -22;
    b->abort_calls++;
    if (b->fail_abort)
        return -5;
    if (b->pending && strcmp(b->active, b->previous) != 0)
        return -16; /* activated candidate requires rollback, not abort */
    b->pending = 0;
    b->previous[0] = 0;
    b->candidate[0] = 0;
    b->payload_len = 0;
    return 0;
}

static int slot_rollback(void *ctx) {
    struct sn_slot_backend *b = ctx;
    if (!b)
        return -22;
    b->rollback_calls++;
    if (b->fail_rollback)
        return -5;
    if (b->pending) {
        if (strcmp(b->active, b->candidate) == 0) {
            strcpy(b->active, b->previous);
            strcpy(b->inactive, b->candidate);
        }
        b->pending = 0;
        b->committed = 0;
        b->previous[0] = 0;
        b->candidate[0] = 0;
        b->payload_len = 0;
    }
    return 0; /* no pending transaction is an idempotent no-op */
}

static int slot_commit(void *ctx, const char *candidate) {
    struct sn_slot_backend *b = ctx;
    if (!b || !candidate)
        return -22;
    b->commit_calls++;
    if (b->fail_commit)
        return -5;
    if (!b->pending || strcmp(candidate, b->candidate) != 0 ||
        strcmp(candidate, b->active) != 0)
        return -2;
    b->committed = 1;
    /* Keep previous-slot metadata until the DONE journal record is durable. */
    return 0;
}

static uint32_t slot_get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int slot_journal_store(void *ctx, const uint8_t *record, uint32_t len) {
    struct sn_slot_backend *b = ctx;
    if (!b || !record || len != ZD_UPDATE_JOURNAL_SIZE)
        return -22;
    b->journal_writes++;
    if (b->fail_journal)
        return -5;
    memcpy(b->journal, record, len);
    b->journal_len = len;
    return 0;
}

static int slot_finalize(void *ctx) {
    struct sn_slot_backend *b = ctx;
    if (!b)
        return -22;
    b->finalize_calls++;
    if (b->fail_finalize)
        return -5;
    if (b->pending && !b->committed)
        return -16;
    b->pending = 0;
    b->committed = 0;
    b->previous[0] = 0;
    b->candidate[0] = 0;
    b->payload_len = 0;
    return 0; /* idempotent, including after a prior finalization */
}

static struct zd_update_slot_ops slot_ops(struct sn_slot_backend *b) {
    struct zd_update_slot_ops ops = {0};
    ops.resolve_slots = slot_resolve;
    ops.stage = slot_stage;
    ops.activate = slot_activate;
    ops.rollback = slot_rollback;
    ops.abort_staged = slot_abort;
    ops.commit = slot_commit;
    ops.finalize = slot_finalize;
    ops.journal_store = slot_journal_store;
    ops.ctx = b;
    return ops;
}

static void slot_backend_init(struct sn_slot_backend *b) {
    memset(b, 0, sizeof(*b));
    strcpy(b->active, "slot-a");
    strcpy(b->inactive, "slot-b");
}

static void update_to_preflight(struct zd_update *u) {
    ZD_CHECK_OK(zd_update_begin(u, "7.7.7"));
    ZD_CHECK_OK(zd_update_event(u, ZD_UPD_EV_DOWNLOAD_OK));
    ZD_CHECK_OK(zd_test_update_verify_ok(u));
    ZD_CHECK_OK(zd_update_event(u, ZD_UPD_EV_STAGE_OK));
    ZD_CHECK_EQ(zd_update_state(u), ZD_UPD_PREFLIGHT);
}

void zd_test_snapshot_suite(void) {
    struct zd_snapshots s;
    struct sn_log log;
    struct zd_snapshot_ops ops;

    zd_test_current = "snapshot";
    log = (struct sn_log){0};
    ops = sn_ops(&log);
    zd_snapshots_init(&s, &ops);
    ZD_CHECK(zd_snapshots_ready_count(&s) == 0);

    /* create lifecycle: CREATING -> READY */
    ZD_CHECK(zd_snapshots_create(&s, "pre-upgrade") == 0);
    ZD_CHECK(zd_snapshots_create(&s, "second") == -16); /* one at a time */
    ZD_CHECK(zd_snapshots_create_finish(&s, 0) == 0);
    ZD_CHECK(zd_snapshots_find(&s, "pre-upgrade")->state == ZD_SNAP_READY);
    ZD_CHECK_EQ(zd_snapshots_ready_count(&s), 1);
    ZD_CHECK_EQ(s.stats.created, 1);

    /* duplicate name rejected while READY */
    ZD_CHECK(zd_snapshots_create(&s, "pre-upgrade") == -17);
    /* bad args */
    ZD_CHECK(zd_snapshots_create(&s, 0) == -22);
    ZD_CHECK(zd_snapshots_create(&s, "") == -22);
    /* finish with nothing in flight */
    ZD_CHECK(zd_snapshots_create_finish(&s, 0) == -22);

    /* failed creation keeps FAILED state, counted */
    ZD_CHECK(zd_snapshots_create(&s, "broken") == 0);
    ZD_CHECK(zd_snapshots_create_finish(&s, -5) == 0);
    ZD_CHECK(zd_snapshots_find(&s, "broken")->state == ZD_SNAP_FAILED);
    ZD_CHECK(zd_snapshots_find(&s, "broken")->last_error == 5);
    ZD_CHECK_EQ(s.stats.create_failed, 1);
    ZD_CHECK_EQ(zd_snapshots_ready_count(&s), 1);

    /* restore newest READY; hook error -> retryable, counted */
    ZD_CHECK(zd_snapshots_restore(&s, 0) == 0);
    ZD_CHECK_EQ(s.stats.restored, 1);
    log.fail_restore = 1;
    ZD_CHECK(zd_snapshots_restore(&s, "pre-upgrade") == -5);
    ZD_CHECK_EQ(s.stats.restore_failed, 1);
    ZD_CHECK(zd_snapshots_find(&s, "pre-upgrade")->state == ZD_SNAP_READY);
    log.fail_restore = 0;
    /* restore missing */
    ZD_CHECK(zd_snapshots_restore(&s, "nope") == -2);

    /* failed entries do not block; drop it so capacity math is exact */
    ZD_CHECK(zd_snapshots_discard(&s, "broken") == 0);

    /* fill capacity: prune path engages at slot exhaustion */
    {
        int i;
        char name[16];
        for (i = 0; i < 10; ++i) {
            int j = 0;
            name[j++] = 's';
            name[j++] = (char)('0' + i);
            name[j] = 0;
            if (zd_snapshots_create(&s, name) == 0)
                zd_snapshots_create_finish(&s, 0); /* all READY */
        }
        ZD_CHECK_EQ(zd_snapshots_ready_count(&s), ZD_SNAP_MAX);
        /* discard-hook failure blocks the prune */
        log.fail_discard = 1;
        ZD_CHECK(zd_snapshots_create(&s, "overflow") != 0);
        ZD_CHECK_EQ(s.stats.prune_rejected, 1);
        log.fail_discard = 0;
        ZD_CHECK(zd_snapshots_create(&s, "overflow") == 0); /* prunes */
        zd_snapshots_create_finish(&s, 0);
        ZD_CHECK_EQ(zd_snapshots_ready_count(&s), ZD_SNAP_MAX);
        /* oldest was s0 -> pruned; newest exists */
        ZD_CHECK(zd_snapshots_find(&s, "s0") == 0);
        ZD_CHECK(zd_snapshots_find(&s, "overflow") != 0);
    }

    /* explicit discard */
    ZD_CHECK(zd_snapshots_discard(&s, "overflow") == 0);
    ZD_CHECK(zd_snapshots_discard(&s, "overflow") == -2);
    ZD_CHECK(zd_snapshots_discard(&s, 0) == -22);
    ZD_CHECK(s.stats.discarded >= 2);

    /* latest ready is monotonic by seq */
    {
        struct zd_snapshot *a = zd_snapshots_latest_ready(&s);
        ZD_CHECK(a != 0 && a->state == ZD_SNAP_READY);
    }

    /* ---- production glue: signed update -> persistent A/B writer ---- */
    {
        struct zd_snapshots sn2;
        struct sn_log log2 = {0};
        struct sn_slot_backend backend;
        struct zd_snapshot_ops ops2;
        struct zd_update u;
        struct zd_update_ops uops;

        slot_backend_init(&backend);
        ops2 = sn_ops(&log2);
        ops2.update = slot_ops(&backend);
        zd_snapshots_init(&sn2, &ops2);

        /* Binding is explicit, and absence of a durable platform backend
         * fails at the first checkpoint rather than simulating success. */
        ZD_CHECK_EQ(zd_snapshots_bind_update(NULL, &uops), -22);
        ZD_CHECK_EQ(zd_snapshots_bind_update(&sn2, NULL), -22);
        ZD_CHECK_OK(zd_snapshots_bind_update(&sn2, &uops));
        ZD_CHECK(uops.stage_apply != 0 && uops.activate != 0 &&
                 uops.rollback != 0 && uops.commit != 0 &&
                 uops.abort_staged != 0 && uops.journal_store != 0);
        {
            struct zd_snapshot_ops no_backend_ops = sn_ops(&log2);
            struct zd_snapshots no_backend_sn;
            struct zd_update no_backend_update;
            struct zd_update_ops no_backend_uops;
            zd_snapshots_init(&no_backend_sn, &no_backend_ops);
            ZD_CHECK_OK(zd_snapshots_bind_update(&no_backend_sn,
                                                  &no_backend_uops));
            zd_update_init(&no_backend_update, &no_backend_uops);
            ZD_CHECK_EQ(zd_update_begin(&no_backend_update, "7.0.0"), -95);
            ZD_CHECK_EQ(no_backend_update.state, ZD_UPD_FAILED);
        }

        zd_update_init(&u, &uops);
        ZD_CHECK_OK(zd_test_update_set_key(&u));
        update_to_preflight(&u);
        ZD_CHECK_EQ(backend.stage_calls, 1u);
        ZD_CHECK_EQ(backend.payload_len, sizeof(zd_test_update_payload));
        ZD_CHECK(memcmp(backend.payload, zd_test_update_payload,
                        sizeof(zd_test_update_payload)) == 0);
        ZD_CHECK_EQ(backend.pending, 1u);
        ZD_CHECK(strcmp(backend.previous, "slot-a") == 0);
        ZD_CHECK(strcmp(backend.candidate, "slot-b") == 0);
        ZD_CHECK_EQ(slot_get32(backend.journal + 12u), ZD_UPD_PREFLIGHT);
        ZD_CHECK_EQ(zd_update_event(&u, ZD_UPD_EV_PREFLIGHT_OK), 0);
        ZD_CHECK_EQ(slot_get32(backend.journal + 12u), ZD_UPD_ACTIVATING);
        ZD_CHECK_EQ(zd_update_event(&u, ZD_UPD_EV_ACTIVATE_FAIL), 0);
        ZD_CHECK_EQ(zd_update_state(&u), ZD_UPD_ROLLING_BACK);
        ZD_CHECK_EQ(zd_update_event(&u, ZD_UPD_EV_ROLLBACK_DONE), 0);
        ZD_CHECK_EQ(zd_update_state(&u), ZD_UPD_FAILED);
        ZD_CHECK(strcmp(backend.active, "slot-a") == 0);
        ZD_CHECK_EQ(backend.pending, 0u);
        ZD_CHECK_EQ(backend.rollback_calls, 1u);

        /* Preflight cancellation/failure discards the staged inactive slot;
         * it does not flip active state or report a successful rollback. */
        slot_backend_init(&backend);
        ops2.update = slot_ops(&backend);
        zd_snapshots_init(&sn2, &ops2);
        ZD_CHECK_OK(zd_snapshots_bind_update(&sn2, &uops));
        zd_update_init(&u, &uops);
        ZD_CHECK_OK(zd_test_update_set_key(&u));
        update_to_preflight(&u);
        ZD_CHECK_EQ(zd_update_event(&u, ZD_UPD_EV_PREFLIGHT_FAIL), 0);
        ZD_CHECK_EQ(u.state, ZD_UPD_FAILED);
        ZD_CHECK_EQ(backend.abort_calls, 1u);
        ZD_CHECK_EQ(backend.pending, 0u);
        ZD_CHECK(strcmp(backend.active, "slot-a") == 0);

        /* Power loss after the inactive image was written but before the
         * PREFLIGHT checkpoint leaves STAGING durable. Recovery must abort the
         * candidate rather than resume an unverified offset or select it. */
        slot_backend_init(&backend);
        ops2.update = slot_ops(&backend);
        zd_snapshots_init(&sn2, &ops2);
        ZD_CHECK_OK(zd_snapshots_bind_update(&sn2, &uops));
        zd_update_init(&u, &uops);
        ZD_CHECK_OK(zd_test_update_set_key(&u));
        ZD_CHECK_OK(zd_update_begin(&u, "7.7.8"));
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_DOWNLOAD_OK));
        ZD_CHECK_OK(zd_test_update_verify_ok(&u));
        {
            uint8_t staging_record[ZD_UPDATE_JOURNAL_SIZE];
            struct zd_snapshots reboot_sn;
            struct zd_snapshot_ops reboot_ops = sn_ops(&log2);
            struct zd_update rebooted;
            struct zd_update_ops reboot_uops;
            memcpy(staging_record, backend.journal, sizeof(staging_record));
            ZD_CHECK_EQ(slot_get32(staging_record + 12u), ZD_UPD_STAGING);
            ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_STAGE_OK));
            ZD_CHECK_EQ(backend.pending, 1u);
            reboot_ops.update = slot_ops(&backend);
            zd_snapshots_init(&reboot_sn, &reboot_ops);
            ZD_CHECK_OK(zd_snapshots_bind_update(&reboot_sn, &reboot_uops));
            zd_update_init(&rebooted, &reboot_uops);
            ZD_CHECK_OK(zd_update_journal_recover(&rebooted, staging_record,
                                                  sizeof(staging_record)));
            ZD_CHECK_EQ(rebooted.state, ZD_UPD_FAILED);
            ZD_CHECK_EQ(backend.abort_calls, 1u);
            ZD_CHECK_EQ(backend.pending, 0u);
            ZD_CHECK(strcmp(backend.active, "slot-a") == 0);
        }

        /* Failed cleanup becomes a durable ROLLING_BACK intent; the normal
         * rollback path then clears the partial inactive candidate. */
        slot_backend_init(&backend);
        ops2.update = slot_ops(&backend);
        zd_snapshots_init(&sn2, &ops2);
        ZD_CHECK_OK(zd_snapshots_bind_update(&sn2, &uops));
        zd_update_init(&u, &uops);
        ZD_CHECK_OK(zd_test_update_set_key(&u));
        update_to_preflight(&u);
        backend.fail_abort = 1;
        ZD_CHECK_EQ(zd_update_event(&u, ZD_UPD_EV_PREFLIGHT_FAIL), -5);
        ZD_CHECK_EQ(u.state, ZD_UPD_ROLLING_BACK);
        ZD_CHECK_EQ(slot_get32(backend.journal + 12u), ZD_UPD_ROLLING_BACK);
        backend.fail_abort = 0;
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_ROLLBACK_DONE));
        ZD_CHECK_EQ(backend.pending, 0u);
        ZD_CHECK(strcmp(backend.active, "slot-a") == 0);

        /* Successful activation and commit retain the previous slot until
         * the DONE checkpoint reaches durable storage. */
        slot_backend_init(&backend);
        ops2.update = slot_ops(&backend);
        zd_snapshots_init(&sn2, &ops2);
        ZD_CHECK_OK(zd_snapshots_bind_update(&sn2, &uops));
        zd_update_init(&u, &uops);
        ZD_CHECK_OK(zd_test_update_set_key(&u));
        update_to_preflight(&u);
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_PREFLIGHT_OK));
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_ACTIVATE_OK));
        ZD_CHECK(strcmp(backend.active, "slot-b") == 0);
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_HEALTH_OK));
        ZD_CHECK_EQ(slot_get32(backend.journal + 12u), ZD_UPD_COMMITTING);
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_COMMIT_OK));
        ZD_CHECK_EQ(u.state, ZD_UPD_DONE);
        ZD_CHECK_EQ(backend.committed, 0u); /* finalize retires recovery state */
        ZD_CHECK_EQ(slot_get32(backend.journal + 12u), ZD_UPD_DONE);
        ZD_CHECK_EQ(backend.pending, 0u);
        ZD_CHECK_EQ(backend.commit_calls, 1u);
        ZD_CHECK_EQ(backend.finalize_calls, 1u);
        ZD_CHECK_OK(zd_update_begin(&u, "7.7.9"));
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_DOWNLOAD_OK));
        ZD_CHECK_OK(zd_test_update_verify_ok(&u));
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_STAGE_OK));
        ZD_CHECK(strcmp(backend.previous, "slot-b") == 0);
        ZD_CHECK(strcmp(backend.candidate, "slot-a") == 0);
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_PREFLIGHT_FAIL));

        /* Power loss after the platform marks a slot healthy but before the
         * DONE journal write: the old COMMITTING record must still roll back
         * after a fresh manager object (no volatile slot names available). */
        slot_backend_init(&backend);
        ops2.update = slot_ops(&backend);
        zd_snapshots_init(&sn2, &ops2);
        ZD_CHECK_OK(zd_snapshots_bind_update(&sn2, &uops));
        zd_update_init(&u, &uops);
        ZD_CHECK_OK(zd_test_update_set_key(&u));
        update_to_preflight(&u);
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_PREFLIGHT_OK));
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_ACTIVATE_OK));
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_HEALTH_OK));
        backend.fail_journal = 1;
        ZD_CHECK_EQ(zd_update_event(&u, ZD_UPD_EV_COMMIT_OK), -5);
        ZD_CHECK_EQ(u.state, ZD_UPD_ROLLING_BACK);
        ZD_CHECK_EQ(slot_get32(backend.journal + 12u), ZD_UPD_COMMITTING);
        ZD_CHECK_EQ(backend.pending, 1u);
        backend.fail_journal = 0;
        {
            struct zd_snapshots reboot_sn;
            struct zd_snapshot_ops reboot_ops = sn_ops(&log2);
            struct zd_update rebooted;
            struct zd_update_ops reboot_uops;
            reboot_ops.update = slot_ops(&backend);
            zd_snapshots_init(&reboot_sn, &reboot_ops);
            ZD_CHECK_OK(zd_snapshots_bind_update(&reboot_sn, &reboot_uops));
            zd_update_init(&rebooted, &reboot_uops);
            ZD_CHECK_OK(zd_update_journal_recover(&rebooted, backend.journal,
                                                  backend.journal_len));
            ZD_CHECK_EQ(rebooted.state, ZD_UPD_FAILED);
            ZD_CHECK(strcmp(backend.active, "slot-a") == 0);
            ZD_CHECK_EQ(backend.pending, 0u);
            ZD_CHECK_EQ(backend.rollback_calls, 1u);
        }

        /* Power loss after DONE is durable but before rollback metadata is
         * retired must retry finalize on boot, not roll back the good slot. */
        slot_backend_init(&backend);
        ops2.update = slot_ops(&backend);
        zd_snapshots_init(&sn2, &ops2);
        ZD_CHECK_OK(zd_snapshots_bind_update(&sn2, &uops));
        zd_update_init(&u, &uops);
        ZD_CHECK_OK(zd_test_update_set_key(&u));
        update_to_preflight(&u);
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_PREFLIGHT_OK));
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_ACTIVATE_OK));
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_HEALTH_OK));
        backend.fail_finalize = 1;
        ZD_CHECK_EQ(zd_update_event(&u, ZD_UPD_EV_COMMIT_OK), -5);
        ZD_CHECK_EQ(u.state, ZD_UPD_DONE);
        ZD_CHECK_EQ(slot_get32(backend.journal + 12u), ZD_UPD_DONE);
        ZD_CHECK_EQ(backend.pending, 1u);
        backend.fail_finalize = 0;
        {
            struct zd_snapshots reboot_sn;
            struct zd_snapshot_ops reboot_ops = sn_ops(&log2);
            struct zd_update rebooted;
            struct zd_update_ops reboot_uops;
            reboot_ops.update = slot_ops(&backend);
            zd_snapshots_init(&reboot_sn, &reboot_ops);
            ZD_CHECK_OK(zd_snapshots_bind_update(&reboot_sn, &reboot_uops));
            zd_update_init(&rebooted, &reboot_uops);
            ZD_CHECK_OK(zd_update_journal_recover(&rebooted, backend.journal,
                                                  backend.journal_len));
            ZD_CHECK_EQ(rebooted.state, ZD_UPD_DONE);
            ZD_CHECK(strcmp(backend.active, "slot-b") == 0);
            ZD_CHECK_EQ(backend.pending, 0u);
            ZD_CHECK_EQ(backend.rollback_calls, 0u);
            ZD_CHECK_EQ(backend.finalize_calls, 2u);
        }

        /* If rollback itself fails, the persisted ROLLING_BACK marker survives
         * reboot and a new manager retries the durable, idempotent backend. */
        slot_backend_init(&backend);
        ops2.update = slot_ops(&backend);
        zd_snapshots_init(&sn2, &ops2);
        ZD_CHECK_OK(zd_snapshots_bind_update(&sn2, &uops));
        zd_update_init(&u, &uops);
        ZD_CHECK_OK(zd_test_update_set_key(&u));
        update_to_preflight(&u);
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_PREFLIGHT_OK));
        ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_ACTIVATE_OK));
        ZD_CHECK_EQ(zd_update_event(&u, ZD_UPD_EV_HEALTH_FAIL), 0);
        backend.fail_rollback = 1;
        ZD_CHECK_EQ(zd_update_event(&u, ZD_UPD_EV_ROLLBACK_DONE), -5);
        ZD_CHECK_EQ(slot_get32(backend.journal + 12u), ZD_UPD_ROLLING_BACK);
        ZD_CHECK(strcmp(backend.active, "slot-b") == 0);
        backend.fail_rollback = 0;
        {
            struct zd_snapshots reboot_sn;
            struct zd_snapshot_ops reboot_ops = sn_ops(&log2);
            struct zd_update rebooted;
            struct zd_update_ops reboot_uops;
            reboot_ops.update = slot_ops(&backend);
            zd_snapshots_init(&reboot_sn, &reboot_ops);
            ZD_CHECK_OK(zd_snapshots_bind_update(&reboot_sn, &reboot_uops));
            zd_update_init(&rebooted, &reboot_uops);
            ZD_CHECK_OK(zd_update_journal_recover(&rebooted, backend.journal,
                                                  backend.journal_len));
            ZD_CHECK_EQ(rebooted.state, ZD_UPD_FAILED);
            ZD_CHECK(strcmp(backend.active, "slot-a") == 0);
            ZD_CHECK_EQ(backend.pending, 0u);
            ZD_CHECK_EQ(backend.rollback_calls, 2u);
        }
    }

}
