/* Stage 6 update journal format, corruption and reboot recovery tests. */
#include "test_harness.h"
#include <zeroos/desktop/update.h>
#include "update_test_crypto.h"

struct journal_test_ctx {
    uint8_t bytes[ZD_UPDATE_JOURNAL_SIZE];
    uint32_t len;
    uint32_t writes;
    uint32_t rollback_calls;
    int fail_store;
    int fail_rollback;
};

static int journal_store(void *ctx, const uint8_t *record, uint32_t len) {
    struct journal_test_ctx *j = ctx;
    if (!j || !record || len != ZD_UPDATE_JOURNAL_SIZE)
        return -22;
    j->writes++;
    if (j->fail_store)
        return -5;
    memcpy(j->bytes, record, len);
    j->len = len;
    return 0;
}

static int journal_positive_store(void *ctx, const uint8_t *record, uint32_t len) {
    (void)ctx; (void)record; (void)len;
    return 1; /* invalid success-like callback result must fail closed */
}

static int journal_rollback(void *ctx) {
    struct journal_test_ctx *j = ctx;
    if (!j)
        return -22;
    j->rollback_calls++;
    return j->fail_rollback ? -5 : 0;
}

static struct zd_update_ops journal_ops(struct journal_test_ctx *j) {
    struct zd_update_ops ops = {0};
    ops.rollback = journal_rollback;
    ops.ctx = j;
    return ops;
}

static void drive_to_activating(struct zd_update *u) {
    ZD_CHECK_OK(zd_update_begin(u, "9.1.0"));
    ZD_CHECK_OK(zd_update_event(u, ZD_UPD_EV_DOWNLOAD_OK));
    ZD_CHECK_OK(zd_test_update_verify_ok(u));
    ZD_CHECK_OK(zd_update_event(u, ZD_UPD_EV_STAGE_OK));
    ZD_CHECK_OK(zd_update_event(u, ZD_UPD_EV_PREFLIGHT_OK));
    ZD_CHECK_EQ(u->state, ZD_UPD_ACTIVATING);
}

void zd_test_update_journal_suite(void) {
    struct journal_test_ctx ctx = {0};
    struct zd_update_ops ops = journal_ops(&ctx);
    struct zd_update u, rebooted;
    uint8_t record[ZD_UPDATE_JOURNAL_SIZE];
    uint8_t corrupt[ZD_UPDATE_JOURNAL_SIZE];
    uint32_t len = 0;

    zd_test_current = "update_journal";
    printf("  suite: update journal recovery\n");
    zd_update_init(&u, &ops);
    ZD_CHECK_OK(zd_test_update_set_key(&u));
    drive_to_activating(&u);

    /* A single fixed-size record round-trips and can be persisted through the
     * injected store hook. The CRC detects corruption, not malicious edits. */
    ZD_CHECK_OK(zd_update_journal_encode(&u, record, sizeof(record), &len));
    ZD_CHECK_EQ(len, ZD_UPDATE_JOURNAL_SIZE);
    ZD_CHECK(memcmp(record, "ZUPDJNL1", 8) == 0);
    ZD_CHECK_EQ(zd_update_journal_encode(&u, record, sizeof(record) - 1u,
                                         &len), -28);
    ZD_CHECK_EQ(len, 0u);
    ZD_CHECK_OK(zd_update_journal_save(&u, journal_store, &ctx));
    ZD_CHECK_EQ(ctx.writes, 1u);
    ZD_CHECK_EQ(ctx.len, ZD_UPDATE_JOURNAL_SIZE);

    /* A failed journal write is surfaced to the service; it must not be
     * mistaken for a persisted checkpoint. */
    ctx.fail_store = 1;
    ZD_CHECK_EQ(zd_update_journal_save(&u, journal_store, &ctx), -5);
    ZD_CHECK_EQ(ctx.writes, 2u);
    ctx.fail_store = 0;

    /* Reboot while activation may have happened: recovery invokes rollback
     * before returning, and records FAILED only after that hook succeeds. */
    zd_update_init(&rebooted, &ops);
    ZD_CHECK_OK(zd_test_update_set_key(&rebooted));
    ZD_CHECK_OK(zd_update_journal_recover(&rebooted, ctx.bytes, ctx.len));
    ZD_CHECK_EQ(rebooted.state, ZD_UPD_FAILED);
    ZD_CHECK(strcmp(rebooted.version, "9.1.0") == 0);
    ZD_CHECK_EQ(ctx.rollback_calls, 1u);
    ZD_CHECK_EQ(rebooted.stats.rollbacks, 1u);
    ZD_CHECK_EQ(rebooted.payload_verified, 0u);

    /* Interrupted rollback stays in ROLLING_BACK if the backend fails. A
     * later reboot can retry the idempotent restore rather than claiming
     * success or silently moving to a new update. */
    ctx.fail_rollback = 1;
    zd_update_init(&u, &ops);
    ZD_CHECK_OK(zd_test_update_set_key(&u));
    ZD_CHECK_EQ(zd_update_journal_recover(&u, ctx.bytes, ctx.len), -5);
    ZD_CHECK_EQ(u.state, ZD_UPD_ROLLING_BACK);
    ZD_CHECK_OK(zd_update_journal_encode(&u, record, sizeof(record), &len));
    ctx.fail_rollback = 0;
    zd_update_init(&rebooted, &ops);
    ZD_CHECK_OK(zd_test_update_set_key(&rebooted));
    ZD_CHECK_OK(zd_update_journal_recover(&rebooted, record, len));
    ZD_CHECK_EQ(rebooted.state, ZD_UPD_FAILED);
    ZD_CHECK_EQ(ctx.rollback_calls, 3u);

    /* Before activation, discard partial work without rollback. */
    zd_update_init(&u, &ops);
    ZD_CHECK_OK(zd_update_begin(&u, "9.2.0"));
    ZD_CHECK_OK(zd_update_journal_encode(&u, record, sizeof(record), &len));
    zd_update_init(&rebooted, &ops);
    ZD_CHECK_OK(zd_update_journal_recover(&rebooted, record, len));
    ZD_CHECK_EQ(rebooted.state, ZD_UPD_FAILED);
    ZD_CHECK(strcmp(rebooted.version, "9.2.0") == 0);
    ZD_CHECK_EQ(ctx.rollback_calls, 3u);

    /* Corrupt and truncated records fail before changing the live state. */
    memcpy(corrupt, record, sizeof(corrupt));
    corrupt[24] ^= 0x80;
    zd_update_init(&rebooted, &ops);
    ZD_CHECK_EQ(zd_update_journal_recover(&rebooted, corrupt,
                                           sizeof(corrupt)), -3);
    ZD_CHECK_EQ(rebooted.state, ZD_UPD_IDLE);
    ZD_CHECK_EQ(zd_update_journal_recover(&rebooted, record, len - 1u), -22);
    ZD_CHECK_EQ(rebooted.state, ZD_UPD_IDLE);

    /* Failed checkpoint writes have indeterminate durable outcome. They must
     * latch the object so a new transaction cannot overwrite unresolved state. */
    {
        struct journal_test_ctx failure_ctx={0};
        struct zd_update_ops failure_ops=journal_ops(&failure_ctx);
        failure_ops.journal_store=journal_store;
        zd_update_init(&u,&failure_ops);
        failure_ctx.fail_store=1;
        ZD_CHECK_EQ(zd_update_begin(&u,"failed-write"),-5);
        ZD_CHECK_EQ(u.recovery_required,1);
        failure_ctx.fail_store=0;
        ZD_CHECK_EQ(zd_update_begin(&u,"must-not-start"),-16);
        ZD_CHECK_EQ(zd_update_event(&u,ZD_UPD_EV_START),-16);
        failure_ops.journal_store=journal_positive_store;
        zd_update_init(&u,&failure_ops);
        ZD_CHECK_EQ(zd_update_begin(&u,"positive-error"),-5);
        ZD_CHECK_EQ(u.recovery_required,1);
        failure_ops.journal_store=journal_store;
        /* Reinitialization alone does not do recovery; a caller must read the
         * durable journal and recover it before starting a new transaction. */

        memset(&failure_ctx,0,sizeof(failure_ctx));
        zd_update_init(&u,&failure_ops);
        ZD_CHECK_OK(zd_test_update_set_key(&u));
        drive_to_activating(&u);
        failure_ctx.fail_store=1;
        ZD_CHECK_EQ(zd_update_event(&u,ZD_UPD_EV_ACTIVATE_OK),-5);
        ZD_CHECK_EQ(u.state,ZD_UPD_ROLLING_BACK);
        ZD_CHECK_EQ(u.recovery_required,1);
        ZD_CHECK_EQ(zd_update_begin(&u,"must-not-start"),-16);
        failure_ctx.fail_store=0;
        ZD_CHECK_OK(zd_update_event(&u,ZD_UPD_EV_ROLLBACK_DONE));
        ZD_CHECK_EQ(u.recovery_required,0);
        ZD_CHECK_OK(zd_update_begin(&u,"after-rollback"));
    }

    /* A committed record is terminal and does not trigger rollback. */
    zd_update_init(&u, &ops);
    ZD_CHECK_OK(zd_test_update_set_key(&u));
    drive_to_activating(&u);
    ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_ACTIVATE_OK));
    ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_HEALTH_OK));
    ZD_CHECK_OK(zd_update_event(&u, ZD_UPD_EV_COMMIT_OK));
    ZD_CHECK_OK(zd_update_journal_encode(&u, record, sizeof(record), &len));
    {
        uint32_t before = ctx.rollback_calls;
        zd_update_init(&rebooted, &ops);
        ZD_CHECK_OK(zd_update_journal_recover(&rebooted, record, len));
        ZD_CHECK_EQ(rebooted.state, ZD_UPD_DONE);
        ZD_CHECK_EQ(ctx.rollback_calls, before);
    }
}
