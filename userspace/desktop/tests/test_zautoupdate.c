/* zautoupdate tests — schedule, offer dedupe, milestone notifications,
 * failure/rollback announcements, negative battery. */

#include "test_harness.h"
#include <zeroos/desktop/zautoupdate.h>

static void au_setup(struct zd_notify *bus, struct zd_autoupdate *a,
                     uint64_t interval) {
    zd_notify_init(bus);
    zd_autoupdate_init(a, bus, NULL, interval);
}

static void au_schedule(void) {
    struct zd_notify bus;
    struct zd_autoupdate a;
    au_setup(&bus, &a, 60000);
    ZD_CHECK_EQ(zd_autoupdate_tick(&a, 0), 1);      /* first due now */
    ZD_CHECK_EQ(zd_autoupdate_tick(&a, 1000), 0);
    ZD_CHECK_EQ(zd_autoupdate_tick(&a, 59999), 0);
    ZD_CHECK_EQ(zd_autoupdate_tick(&a, 60000), 1);
    ZD_CHECK_EQ(zd_autoupdate_tick(&a, 60001), 0);
    ZD_CHECK_EQ(zd_autoupdate_tick(&a, 119999), 0);
    ZD_CHECK_EQ(zd_autoupdate_tick(&a, 120000), 1);
    ZD_CHECK_EQ(a.checks, 3);
    /* manual-only mode never fires */
    au_setup(&bus, &a, 0);
    ZD_CHECK_EQ(zd_autoupdate_tick(&a, 999999), 0);
    /* clock rollback guard */
    au_setup(&bus, &a, 60000);
    ZD_CHECK_EQ(zd_autoupdate_tick(&a, 100000), 1);
    ZD_CHECK_EQ(zd_autoupdate_tick(&a, 500), 0);
}

static void au_offer(void) {
    struct zd_notify bus;
    struct zd_autoupdate a;
    char big[40];
    uint32_t i;
    au_setup(&bus, &a, 0);
    ZD_CHECK_OK(zd_autoupdate_offer(&a, "1.2.3", 1000));
    ZD_CHECK_EQ(bus.count, 1);
    ZD_CHECK_EQ(a.available, 1);
    ZD_CHECK(strcmp(a.available_version, "1.2.3") == 0);
    /* repeat offer dedupes */
    ZD_CHECK_OK(zd_autoupdate_offer(&a, "1.2.3", 2000));
    ZD_CHECK_EQ(bus.count, 1);
    ZD_CHECK_EQ(a.stats.deduped, 1);
    /* newer version announces again */
    ZD_CHECK_OK(zd_autoupdate_offer(&a, "1.2.4", 3000));
    ZD_CHECK_EQ(bus.count, 2);
    ZD_CHECK_ERR(zd_autoupdate_offer(&a, NULL, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zd_autoupdate_offer(&a, "", 0), ZD_EINVAL);
    for (i = 0; i < sizeof(a.available_version); ++i)
        big[i] = 'v';
    big[sizeof(a.available_version)] = 0;
    ZD_CHECK_ERR(zd_autoupdate_offer(&a, big, 0), ZD_EINVAL);
}

static void au_pipeline(void) {
    struct zd_notify bus;
    struct zd_autoupdate a;
    au_setup(&bus, &a, 0);
    ZD_CHECK_ERR(zd_autoupdate_start(&a, 0), ZD_ESTATE); /* no offer */
    ZD_CHECK_OK(zd_autoupdate_offer(&a, "2.0.0", 1000));
    ZD_CHECK_OK(zd_autoupdate_start(&a, 1001));
    ZD_CHECK_EQ(zd_autoupdate_state(&a), ZD_UPD_DOWNLOADING);
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_DOWNLOAD_OK, 1002));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_VERIFY_OK, 1003));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_STAGE_OK, 1004));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_PREFLIGHT_OK, 1005));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_ACTIVATE_OK, 1006));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_HEALTH_OK, 1007));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_COMMIT_OK, 1008));
    ZD_CHECK_EQ(zd_autoupdate_state(&a), ZD_UPD_DONE);
    /* one offer + one done announcement */
    ZD_CHECK_EQ(a.stats.posts, 2);
    /* invalid event at DONE: no new announcement */
    ZD_CHECK(zd_autoupdate_event(&a, ZD_UPD_EV_COMMIT_OK, 1009) != 0);
    ZD_CHECK_EQ(a.stats.posts, 2);
}

static void au_failure(void) {
    struct zd_notify bus;
    struct zd_autoupdate a;
    au_setup(&bus, &a, 0);
    ZD_CHECK_OK(zd_autoupdate_offer(&a, "3.0.0", 1000));
    ZD_CHECK_OK(zd_autoupdate_start(&a, 1001));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_DOWNLOAD_FAIL, 1002));
    ZD_CHECK_EQ(zd_autoupdate_state(&a), ZD_UPD_FAILED);
    ZD_CHECK_EQ(a.stats.posts, 2); /* offer + failure */
    /* health failure: rollback announced, then failed */
    au_setup(&bus, &a, 0);
    ZD_CHECK_OK(zd_autoupdate_offer(&a, "3.1.0", 1000));
    ZD_CHECK_OK(zd_autoupdate_start(&a, 1001));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_DOWNLOAD_OK, 1002));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_VERIFY_OK, 1003));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_STAGE_OK, 1004));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_PREFLIGHT_OK, 1005));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_ACTIVATE_OK, 1006));
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_HEALTH_FAIL, 1007));
    ZD_CHECK_EQ(zd_autoupdate_state(&a), ZD_UPD_ROLLING_BACK);
    ZD_CHECK_OK(zd_autoupdate_event(&a, ZD_UPD_EV_ROLLBACK_DONE, 1008));
    ZD_CHECK_EQ(zd_autoupdate_state(&a), ZD_UPD_FAILED);
    ZD_CHECK_EQ(a.stats.posts, 3); /* offer + rollback + failed */
}

static void au_neg(void) {
    struct zd_notify bus;
    struct zd_autoupdate a;
    au_setup(&bus, &a, 0);
    ZD_CHECK_ERR(zd_autoupdate_offer(NULL, "1", 0), ZD_EINVAL);
    ZD_CHECK_ERR(zd_autoupdate_start(NULL, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zd_autoupdate_event(NULL, 0, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zd_autoupdate_state(NULL), ZD_EINVAL);
    ZD_CHECK_EQ(zd_autoupdate_tick(NULL, 0), 0);
    zd_autoupdate_init(NULL, &bus, NULL, 100); /* must not crash */
    /* offer refused mid-run */
    ZD_CHECK_OK(zd_autoupdate_offer(&a, "9.9.9", 1000));
    ZD_CHECK_OK(zd_autoupdate_start(&a, 1001));
    ZD_CHECK_ERR(zd_autoupdate_offer(&a, "9.9.10", 1002), ZD_EBUSY);
}

void zd_test_zautoupdate_suite(void) {
    ZD_RUN(au_schedule);
    ZD_RUN(au_offer);
    ZD_RUN(au_pipeline);
    ZD_RUN(au_failure);
    ZD_RUN(au_neg);
}
