/* Browser / untrusted-content policy tests (Section T). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

static void test_bp_origin(void) {
    zd_test_current = "bp_origin";
    {
        struct zd_bp_origin a, b, c, child;
        ZD_CHECK_OK(zd_bp_origin_parse("https://Example.COM/path?q=1", &a));
        ZD_CHECK_EQ(zd_bp_origin_valid(&a), 1);
        ZD_CHECK_EQ(zd_bp_origin_opaque(&a), 0);
        ZD_CHECK_EQ(a.scheme, ZD_URL_SCHEME_HTTPS);
        ZD_CHECK(strcmp(a.host, "example.com") == 0);
        ZD_CHECK_EQ(a.port, 443);
        ZD_CHECK(strcmp(a.canonical, "https://example.com:443") == 0);
        /* Same origin: different path/query, same scheme+host+effective port. */
        ZD_CHECK_OK(zd_bp_origin_parse("https://example.com/other", &b));
        ZD_CHECK_EQ(zd_bp_origin_same(&a, &b), 1);
        /* Different scheme, host or port is a different origin. */
        ZD_CHECK_OK(zd_bp_origin_parse("http://example.com/", &b));
        ZD_CHECK_EQ(zd_bp_origin_same(&a, &b), 0);
        ZD_CHECK_EQ(b.port, 80);
        ZD_CHECK_OK(zd_bp_origin_parse("https://example.com:8443/", &b));
        ZD_CHECK_EQ(zd_bp_origin_same(&a, &b), 0);
        ZD_CHECK_EQ(zd_bp_origin_same(&a, &a), 1);
        /* Rejected / non-navigable schemes have no origin. */
        ZD_CHECK_EQ(zd_bp_origin_parse("javascript:alert(1)", &b), -22);
        ZD_CHECK_EQ(zd_bp_origin_valid(&b), 0);
        ZD_CHECK_EQ(zd_bp_origin_parse("data:text/html,<script>", &b), -22);
        ZD_CHECK_EQ(zd_bp_origin_parse("https://user@example.com/", &b), -22);
        ZD_CHECK_EQ(zd_bp_origin_parse(0, &b), -22);
        ZD_CHECK_EQ(zd_bp_origin_parse("https://e.com/", 0), -22);
        /* about:blank is opaque and same-origin with nothing. */
        ZD_CHECK_OK(zd_bp_origin_parse("about:blank", &c));
        ZD_CHECK_EQ(zd_bp_origin_opaque(&c), 1);
        ZD_CHECK_EQ(zd_bp_origin_same(&c, &c), 0);
        ZD_CHECK_EQ(zd_bp_origin_same(&c, &a), 0);
        /* Child origin: about:blank inherits opener; normal URL is its own. */
        ZD_CHECK_OK(zd_bp_origin_child("about:blank", &a, &child));
        ZD_CHECK_EQ(zd_bp_origin_same(&child, &a), 1);
        ZD_CHECK_OK(zd_bp_origin_child("https://other.example/x", &a, &child));
        ZD_CHECK_EQ(zd_bp_origin_same(&child, &a), 0);
        ZD_CHECK_OK(zd_bp_origin_parse("https://other.example/", &b));
        ZD_CHECK_EQ(zd_bp_origin_same(&child, &b), 1);
        /* Opaque opener yields an opaque child (no inheritance). */
        ZD_CHECK_OK(zd_bp_origin_child("about:blank", &c, &child));
        ZD_CHECK_EQ(zd_bp_origin_opaque(&child), 1);
        ZD_CHECK_EQ(zd_bp_origin_child("https://e.com/", 0, &child), -22);
    }
}

static void test_bp_storage(void) {
    zd_test_current = "bp_storage";
    {
        struct zd_bp_storage st;
        struct zd_bp_origin a, b, c;
        zd_bp_storage_init(&st);
        ZD_CHECK_OK(zd_bp_origin_parse("https://a.example/", &a));
        ZD_CHECK_OK(zd_bp_origin_parse("https://b.example/", &b));
        ZD_CHECK_OK(zd_bp_origin_parse("https://a.example:8443/", &c));
        /* Default quota charge within budget. */
        ZD_CHECK_OK(zd_bp_storage_charge(&st, &a, 0, 1000));
        ZD_CHECK_EQ(zd_bp_storage_origin_used(&st, &a, 0), 1000ULL);
        ZD_CHECK_EQ(zd_bp_storage_origin_used(&st, &b, 0), 0ULL);
        ZD_CHECK_EQ(zd_bp_storage_origin_used(&st, &a, 1), 0ULL);
        ZD_CHECK_EQ(zd_bp_storage_origin_used(&st, &c, 0), 0ULL);
        /* Per-origin quota enforced, other origins unaffected. */
        ZD_CHECK_OK(zd_bp_storage_set_quota(&st, &a, 1500));
        ZD_CHECK_EQ(zd_bp_storage_charge(&st, &a, 0, 1000), -28);
        ZD_CHECK_EQ(st.stats.quota_rejections, 1ULL);
        ZD_CHECK_EQ(zd_bp_storage_origin_used(&st, &a, 0), 1000ULL);
        ZD_CHECK_OK(zd_bp_storage_charge(&st, &a, 1, 500));
        ZD_CHECK_EQ(zd_bp_storage_charge(&st, &b, 2, 1000), 0);
        /* Global budget enforced across origins. */
        {
            struct zd_bp_storage tiny;
            zd_bp_storage_init(&tiny);
            tiny.total_budget = 1500;
            ZD_CHECK_OK(zd_bp_storage_charge(&tiny, &a, 0, 1000));
            ZD_CHECK_EQ(zd_bp_storage_charge(&tiny, &b, 0, 1000), -28);
            ZD_CHECK_EQ(tiny.stats.total_rejections, 1ULL);
            ZD_CHECK_EQ(tiny.total_used, 1000ULL);
        }
        /* Cross-origin isolation: storage accessible only same-origin. */
        ZD_CHECK_EQ(zd_bp_storage_accessible(&st, &a, &a), 1);
        ZD_CHECK_EQ(zd_bp_storage_accessible(&st, &a, &b), 0);
        ZD_CHECK_EQ(zd_bp_storage_accessible(&st, &a, &c), 0);
        /* Release and clear reclaim bytes. */
        ZD_CHECK_OK(zd_bp_storage_release(&st, &a, 0, 400));
        ZD_CHECK_EQ(zd_bp_storage_origin_used(&st, &a, 0), 600ULL);
        ZD_CHECK_EQ(zd_bp_storage_clear_origin(&st, &a), 0);
        ZD_CHECK_EQ(zd_bp_storage_origin_used(&st, &a, 0), 0ULL);
        ZD_CHECK_EQ(zd_bp_storage_origin_used(&st, &a, 1), 0ULL);
        ZD_CHECK_EQ(zd_bp_storage_origin_used(&st, &b, 2), 1000ULL);
        ZD_CHECK_EQ(zd_bp_storage_clear_origin(&st, &a), 0); /* idempotent */
        ZD_CHECK_OK(zd_bp_storage_clear_all(&st));
        ZD_CHECK_EQ(st.total_used, 0ULL);
        /* Malformed input and opaque origins refused. */
        ZD_CHECK_EQ(zd_bp_storage_charge(&st, &a, 9, 10), -22);
        ZD_CHECK_EQ(zd_bp_storage_charge(&st, 0, 0, 10), -22);
        {
            struct zd_bp_origin op;
            ZD_CHECK_OK(zd_bp_origin_parse("about:blank", &op));
            ZD_CHECK_EQ(zd_bp_storage_charge(&st, &op, 0, 10), -22);
        }
    }
}

static void test_bp_permissions(void) {
    zd_test_current = "bp_permissions";
    {
        struct zd_bp_permissions perms;
        struct zd_bp_origin a, b;
        zd_bp_permissions_init(&perms);
        ZD_CHECK_OK(zd_bp_origin_parse("https://a.example/", &a));
        ZD_CHECK_OK(zd_bp_origin_parse("https://b.example/", &b));
        /* Default deny. */
        ZD_CHECK_EQ(zd_bp_permission_check(&perms, &a, ZD_BP_PERM_CAMERA), 0);
        /* Session grant is active in this session. */
        ZD_CHECK_OK(zd_bp_permission_set(&perms, &a, ZD_BP_PERM_CAMERA,
                                         ZD_BP_PERM_SESSION));
        ZD_CHECK_EQ(zd_bp_permission_check(&perms, &a, ZD_BP_PERM_CAMERA), 1);
        ZD_CHECK_EQ(zd_bp_permission_check(&perms, &b, ZD_BP_PERM_CAMERA), 0);
        /* Persistent grant stays across sessions. */
        ZD_CHECK_OK(zd_bp_permission_set(&perms, &a, ZD_BP_PERM_GEOLOCATION,
                                         ZD_BP_PERM_PERSISTENT));
        ZD_CHECK_EQ(zd_bp_permission_persisted_count(&perms), 1U);
        ZD_CHECK_OK(zd_bp_permissions_new_session(&perms));
        ZD_CHECK_EQ(perms.stats.revoked_at_session_end, 1U);
        ZD_CHECK_EQ(zd_bp_permission_check(&perms, &a, ZD_BP_PERM_CAMERA), 0);
        ZD_CHECK_EQ(zd_bp_permission_check(&perms, &a, ZD_BP_PERM_GEOLOCATION),
                    1);
        /* Explicit denial removes a grant. */
        ZD_CHECK_OK(zd_bp_permission_set(&perms, &a, ZD_BP_PERM_GEOLOCATION,
                                         ZD_BP_PERM_DENIED));
        ZD_CHECK_EQ(perms.stats.denied, 1U);
        ZD_CHECK_EQ(zd_bp_permission_check(&perms, &a, ZD_BP_PERM_GEOLOCATION),
                    0);
        /* A persistent grant on a different permission also survives. */
        ZD_CHECK_OK(zd_bp_permission_set(&perms, &b, ZD_BP_PERM_NOTIFICATIONS,
                                         ZD_BP_PERM_PERSISTENT));
        ZD_CHECK_OK(zd_bp_permissions_new_session(&perms));
        ZD_CHECK_EQ(zd_bp_permission_check(&perms, &b, ZD_BP_PERM_NOTIFICATIONS),
                    1);
        ZD_CHECK_EQ(perms.stats.granted_session, 1U);
        ZD_CHECK_EQ(perms.stats.granted_persistent, 2U);
        /* Validation. */
        ZD_CHECK_EQ(zd_bp_permission_set(&perms, &a, (enum zd_bp_permission)99,
                                         ZD_BP_PERM_SESSION), -22);
        ZD_CHECK_EQ(zd_bp_permission_set(&perms, 0, ZD_BP_PERM_CAMERA,
                                         ZD_BP_PERM_SESSION), -22);
        ZD_CHECK_EQ(zd_bp_permissions_new_session(0), -22);
    }
}

static void test_bp_downloads(void) {
    zd_test_current = "bp_downloads";
    {
        struct zd_bp_downloads dl;
        struct zd_bp_origin a, b;
        uint32_t id = 0, id2 = 0, id3 = 0;
        zd_bp_downloads_init(&dl);
        ZD_CHECK_OK(zd_bp_origin_parse("https://files.example/", &a));
        ZD_CHECK_OK(zd_bp_origin_parse("https://evil.example/", &b));
        /* Executable filename detection. */
        ZD_CHECK_EQ(zd_bp_filename_is_executable("setup.exe"), 1);
        ZD_CHECK_EQ(zd_bp_filename_is_executable("run.SH"), 1);
        ZD_CHECK_EQ(zd_bp_filename_is_executable("payload.sh"), 1);
        ZD_CHECK_EQ(zd_bp_filename_is_executable("noext"), 1);
        ZD_CHECK_EQ(zd_bp_filename_is_executable("../escape.txt"), 1);
        ZD_CHECK_EQ(zd_bp_filename_is_executable("report.pdf"), 0);
        ZD_CHECK_EQ(zd_bp_filename_is_executable("photo.PNG"), 0);
        ZD_CHECK_EQ(zd_bp_filename_is_executable("archive.zip"), 0);
        ZD_CHECK_EQ(zd_bp_filename_is_executable("something.unknown"), 1);
        /* Every download enters quarantine. */
        ZD_CHECK_OK(zd_bp_download_begin(&dl, &a,
                                         "https://files.example/doc.pdf",
                                         "doc.pdf", 4096, &id));
        ZD_CHECK_EQ(zd_bp_download_find(&dl, id)->state, ZD_BP_DL_QUARANTINED);
        ZD_CHECK_EQ(dl.quarantine_bytes, 4096ULL);
        /* Still quarantined: release is refused. */
        ZD_CHECK_EQ(zd_bp_download_release(&dl, id, 1), -16);
        /* A URL claiming a different origin fails closed. */
        ZD_CHECK_EQ(zd_bp_download_begin(&dl, &a,
                                         "https://evil.example/x.pdf",
                                         "x.pdf", 10, &id2), -22);
        /* Clean scan -> CLEAN; release requires user_confirmed. */
        ZD_CHECK_OK(zd_bp_download_scan(&dl, id, 1));
        ZD_CHECK_EQ(zd_bp_download_find(&dl, id)->state, ZD_BP_DL_CLEAN);
        ZD_CHECK_EQ(zd_bp_download_release(&dl, id, 0), -3);
        ZD_CHECK_OK(zd_bp_download_release(&dl, id, 1));
        ZD_CHECK_EQ(zd_bp_download_find(&dl, id)->state, ZD_BP_DL_RELEASED);
        ZD_CHECK_EQ(zd_bp_download_may_open(&dl, id), 1);
        /* Dangerous scan -> DANGEROUS, release blocks it. */
        ZD_CHECK_OK(zd_bp_download_begin(&dl, &a,
                                         "https://files.example/bad.pdf",
                                         "bad.pdf", 100, &id2));
        ZD_CHECK_OK(zd_bp_download_scan(&dl, id2, 0));
        ZD_CHECK_EQ(zd_bp_download_find(&dl, id2)->state, ZD_BP_DL_DANGEROUS);
        ZD_CHECK_EQ(zd_bp_download_release(&dl, id2, 1), -3);
        ZD_CHECK_EQ(zd_bp_download_find(&dl, id2)->state, ZD_BP_DL_BLOCKED);
        ZD_CHECK_EQ(zd_bp_download_may_open(&dl, id2), 0);
        ZD_CHECK_EQ(dl.stats.blocked, 1U);
        /* Executable download: flagged, never auto-opened; release requires
         * explicit confirmation and may_open stays 0. */
        ZD_CHECK_OK(zd_bp_download_begin(&dl, &a,
                                         "https://files.example/tool.bin",
                                         "tool.bin", 500, &id3));
        ZD_CHECK_EQ(zd_bp_download_find(&dl, id3)->executable, 1U);
        ZD_CHECK_OK(zd_bp_download_scan(&dl, id3, 1));
        ZD_CHECK_EQ(zd_bp_download_release(&dl, id3, 0), -3);
        ZD_CHECK_EQ(zd_bp_download_may_open(&dl, id3), 0);
        ZD_CHECK_OK(zd_bp_download_release(&dl, id3, 1));
        ZD_CHECK_EQ(dl.stats.exec_released_confirmed, 1U);
        ZD_CHECK_EQ(zd_bp_download_may_open(&dl, id3), 0);
        /* Quarantine byte budget enforced. */
        {
            struct zd_bp_downloads small;
            zd_bp_downloads_init(&small);
            small.quarantine_budget = 1000;
            ZD_CHECK_OK(zd_bp_download_begin(&small, &a,
                                             "https://files.example/a.pdf",
                                             "a.pdf", 900, &id));
            ZD_CHECK_EQ(zd_bp_download_begin(&small, &b,
                                             "https://evil.example/b.pdf",
                                             "b.pdf", 200, &id2), -28);
            ZD_CHECK_EQ(small.stats.quota_rejections, 1U);
        }
        /* Validation. */
        ZD_CHECK_EQ(zd_bp_download_begin(&dl, &a, "", "a.pdf", 1, &id), -22);
        ZD_CHECK_EQ(zd_bp_download_begin(&dl, &a,
                                         "https://files.example/",
                                         "a.pdf", 1, &id), 0); /* empty path ok */
        ZD_CHECK_EQ(zd_bp_download_scan(&dl, 99999, 1), -2);
        ZD_CHECK_EQ(zd_bp_download_release(&dl, 99999, 1), -2);
        ZD_CHECK_EQ(zd_bp_download_may_open(0, 1), 0);
    }
}

static void test_bp_popups_background(void) {
    zd_test_current = "bp_popups_background";
    {
        struct zd_bp_popups popups;
        struct zd_bp_background bg;
        struct zd_bp_origin a, b;
        uint32_t i;
        zd_bp_popups_init(&popups);
        zd_bp_background_init(&bg);
        ZD_CHECK_OK(zd_bp_origin_parse("https://news.example/", &a));
        ZD_CHECK_OK(zd_bp_origin_parse("https://ads.example/", &b));
        /* Popups require a gesture. */
        ZD_CHECK_EQ(zd_bp_popup_request(&popups, &a, 10, 0), -3);
        ZD_CHECK_EQ(popups.stats.denied_no_gesture, 1U);
        /* Per-origin budget of 3 per window. */
        ZD_CHECK_OK(zd_bp_popup_request(&popups, &a, 10, 1));
        ZD_CHECK_OK(zd_bp_popup_request(&popups, &a, 11, 1));
        ZD_CHECK_OK(zd_bp_popup_request(&popups, &a, 12, 1));
        ZD_CHECK_EQ(zd_bp_popup_request(&popups, &a, 13, 1), -11);
        ZD_CHECK_EQ(popups.stats.denied_budget, 1U);
        /* Another origin has its own budget. */
        ZD_CHECK_OK(zd_bp_popup_request(&popups, &b, 13, 1));
        /* Next window restores the budget. */
        ZD_CHECK_OK(zd_bp_popup_request(&popups, &a,
                                        13 + ZD_BP_POPUP_WINDOW_TICKS, 1));
        /* Background tab caps. */
        ZD_CHECK_OK(zd_bp_background_register(&bg, &a));
        ZD_CHECK_OK(zd_bp_background_register(&bg, &a));
        ZD_CHECK_EQ(zd_bp_background_register(&bg, &a), -28); /* per-origin */
        ZD_CHECK_OK(zd_bp_background_register(&bg, &b));
        ZD_CHECK_OK(zd_bp_background_unregister(&bg, &a));
        ZD_CHECK_OK(zd_bp_background_register(&bg, &a));
        ZD_CHECK_EQ(zd_bp_background_unregister(&bg, &b), 0);
        ZD_CHECK_EQ(zd_bp_background_unregister(&bg, &b), -2);
        /* Total cap across many origins. */
        {
            struct zd_bp_background tiny;
            struct zd_bp_origin o[8];
            char url[40];
            zd_bp_background_init(&tiny);
            tiny.max_total = 3;
            for (i = 0; i < 8; ++i) {
                snprintf(url, sizeof(url), "https://o%u.example/", i);
                ZD_CHECK_OK(zd_bp_origin_parse(url, &o[i]));
            }
            ZD_CHECK_OK(zd_bp_background_register(&tiny, &o[0]));
            ZD_CHECK_OK(zd_bp_background_register(&tiny, &o[1]));
            ZD_CHECK_OK(zd_bp_background_register(&tiny, &o[2]));
            ZD_CHECK_EQ(zd_bp_background_register(&tiny, &o[3]), -28);
        }
        /* Timer throttling: foreground 1, background 10. */
        ZD_CHECK_EQ(zd_bp_timer_interval(0), ZD_BP_FG_TIMER_INTERVAL);
        ZD_CHECK_EQ(zd_bp_timer_interval(1), ZD_BP_BG_TIMER_INTERVAL);
        ZD_CHECK(zd_bp_timer_interval(1) > zd_bp_timer_interval(0));
        ZD_CHECK(zd_bp_popup_request(&popups, &a, 20, 1) == 0);
    }
}

static void test_bp_renderer_memory(void) {
    zd_test_current = "bp_renderer_memory";
    {
        struct zd_bp_renderers rs;
        struct zd_bp_origin a;
        uint32_t id = 0, id2 = 0, i;
        zd_bp_renderers_init(&rs);
        ZD_CHECK_OK(zd_bp_origin_parse("https://app.example/", &a));
        ZD_CHECK_OK(zd_bp_renderer_create(&rs, 1, &a, &id));
        ZD_CHECK_OK(zd_bp_renderer_create(&rs, 2, &a, &id2));
        ZD_CHECK(id != 0 && id2 != 0 && id != id2);
        /* Per-renderer limit: exceeding it OOM-kills that renderer only. */
        rs.per_renderer_limit = 1000;
        ZD_CHECK_OK(zd_bp_renderer_charge(&rs, id, 600));
        ZD_CHECK_EQ(rs.total_bytes, 600ULL);
        ZD_CHECK_EQ(zd_bp_renderer_charge(&rs, id, 600), -28);
        ZD_CHECK_EQ(rs.stats.oom_events, 1U);
        ZD_CHECK_EQ(zd_bp_renderer_find(&rs, id)->oom_killed, 1U);
        ZD_CHECK_EQ(zd_bp_renderer_find(&rs, id)->bytes, 0ULL);
        ZD_CHECK_EQ(rs.total_bytes, 0ULL);
        /* The OOM-killed renderer refuses further charges; the sibling is
         * unaffected. */
        ZD_CHECK_EQ(zd_bp_renderer_charge(&rs, id, 10), -16);
        ZD_CHECK_OK(zd_bp_renderer_charge(&rs, id2, 500));
        /* Engine-wide total limit: refuses without charging. */
        rs.total_limit = 800;
        rs.per_renderer_limit = 1000;
        ZD_CHECK_EQ(zd_bp_renderer_charge(&rs, id2, 400), -28);
        ZD_CHECK_EQ(rs.stats.total_limit_rejections, 1U);
        ZD_CHECK_EQ(rs.total_bytes, 500ULL);
        ZD_CHECK_OK(zd_bp_renderer_release(&rs, id2));
        ZD_CHECK_EQ(rs.total_bytes, 0ULL);
        /* Renderer table bounded. */
        for (i = 0; i < ZD_BP_RENDERER_MAX; ++i) {
            uint32_t tmp = 0;
            int rc = zd_bp_renderer_create(&rs, 100 + i, &a, &tmp);
            if (rc != 0)
                break;
        }
        ZD_CHECK_EQ(zd_bp_renderer_create(&rs, 999, &a, &id), -28);
        ZD_CHECK_EQ(zd_bp_renderer_create(&rs, 999, 0, &id), -22);
    }
}

static void test_bp_crash_loop(void) {
    zd_test_current = "bp_crash_loop";
    {
        struct zd_bp_crashes crashes;
        struct zd_bp_origin a;
        zd_bp_crashes_init(&crashes);
        ZD_CHECK_OK(zd_bp_origin_parse("https://crash.example/", &a));
        /* First two crashes inside the window allow auto-reload. */
        ZD_CHECK_EQ(zd_bp_crash_report(&crashes, &a, 10), 1);
        ZD_CHECK_EQ(zd_bp_crash_report(&crashes, &a, 20), 1);
        ZD_CHECK_EQ(zd_bp_crash_in_loop(&crashes, &a), 0);
        /* Third crash in the window enters the crash loop: suppressed. */
        ZD_CHECK_EQ(zd_bp_crash_report(&crashes, &a, 30), 0);
        ZD_CHECK_EQ(crashes.stats.loop_entered, 1U);
        ZD_CHECK_EQ(zd_bp_crash_in_loop(&crashes, &a), 1);
        ZD_CHECK_EQ(zd_bp_crash_may_reload(&crashes, &a, 35), 0);
        ZD_CHECK_EQ(zd_bp_crash_may_reload(&crashes, &a,
                                           30 + ZD_BP_CRASH_BASE_BACKOFF_TICKS),
                    1);
        /* Backoff doubles on the next crash-loop report. */
        ZD_CHECK_EQ(zd_bp_crash_report(&crashes, &a, 100), 0);
        ZD_CHECK_EQ(zd_bp_crash_may_reload(&crashes, &a,
                                           100 + ZD_BP_CRASH_BASE_BACKOFF_TICKS),
                    0);
        ZD_CHECK_EQ(zd_bp_crash_may_reload(&crashes, &a,
                                           100 + 2 * ZD_BP_CRASH_BASE_BACKOFF_TICKS),
                    1);
        /* User reload is blocked while backoff is pending, allowed after, and
         * clears the loop. */
        ZD_CHECK_EQ(zd_bp_crash_user_reload(&crashes, &a, 105), -16);
        ZD_CHECK_OK(zd_bp_crash_user_reload(
            &crashes, &a, 100 + 2 * ZD_BP_CRASH_BASE_BACKOFF_TICKS));
        ZD_CHECK_EQ(zd_bp_crash_in_loop(&crashes, &a), 0);
        ZD_CHECK_EQ(crashes.stats.user_reloads, 1U);
        /* A quiet window resets the count. */
        ZD_CHECK_EQ(zd_bp_crash_report(&crashes, &a, 500), 1);
        ZD_CHECK_EQ(zd_bp_crash_report(&crashes, &a, 2000), 1);
        ZD_CHECK_EQ(zd_bp_crash_in_loop(&crashes, &a), 0);
        ZD_CHECK_EQ(zd_bp_crash_report(&crashes, 0, 1), -22);
    }
}

static void test_bp_update_rollback(void) {
    zd_test_current = "bp_update_rollback";
    {
        struct zd_bp_update upd;
        zd_bp_update_init(&upd, "1.0.0");
        ZD_CHECK(strcmp(zd_bp_update_version(&upd), "1.0.0") == 0);
        /* Activate a new build; healthy passes. */
        ZD_CHECK_OK(zd_bp_update_activate(&upd, "1.1.0"));
        ZD_CHECK_OK(zd_bp_update_health(&upd, 1));
        ZD_CHECK(strcmp(zd_bp_update_version(&upd), "1.1.0") == 0);
        ZD_CHECK_EQ(upd.stats.health_passed, 1U);
        /* Activate 1.2.0, health fails: rollback to 1.1.0. */
        ZD_CHECK_OK(zd_bp_update_activate(&upd, "1.2.0"));
        ZD_CHECK_EQ(zd_bp_update_health(&upd, 0), 1);
        ZD_CHECK(strcmp(zd_bp_update_version(&upd), "1.1.0") == 0);
        ZD_CHECK(strcmp(upd.failed, "1.2.0") == 0);
        ZD_CHECK_EQ(upd.rollbacks, 1U);
        ZD_CHECK_EQ(upd.stats.rollback_events, 1U);
        /* The failed build is never re-activated. */
        ZD_CHECK_EQ(zd_bp_update_activate(&upd, "1.2.0"), -3);
        ZD_CHECK_EQ(upd.stats.rejected_versions, 1U);
        ZD_CHECK(strcmp(zd_bp_update_version(&upd), "1.1.0") == 0);
        /* A newer good build still activates; same-version rejected. */
        ZD_CHECK_OK(zd_bp_update_activate(&upd, "1.3.0"));
        ZD_CHECK_OK(zd_bp_update_health(&upd, 1));
        ZD_CHECK_EQ(zd_bp_update_activate(&upd, "1.3.0"), -22);
        /* First build failing health has nothing to roll back to. */
        {
            struct zd_bp_update fresh;
            zd_bp_update_init(&fresh, "2.0.0");
            ZD_CHECK_EQ(zd_bp_update_health(&fresh, 0), -16);
            ZD_CHECK_EQ(fresh.stats.rollback_failures, 1U);
        }
        ZD_CHECK_EQ(zd_bp_update_activate(&upd, ""), -22);
        ZD_CHECK_EQ(zd_bp_update_activate(0, "9.9.9"), -22);
    }
}

static void test_bp_malformed_html(void) {
    zd_test_current = "bp_malformed_html";
    {
        struct zd_bp_scan_result r;
        char out[512];
        const char *evil =
            "<html><body onclick=\"steal()\">"
            "<script>alert(1)</script>"
            "<a href=\"javascript:alert(2)\">x</a>"
            "<img src=b.png onerror=boom()></body></html>";
        int n;
        ZD_CHECK_OK(zd_bp_scan_html(evil, (uint32_t)strlen(evil), &r));
        ZD_CHECK_EQ(r.scripts, 1U);
        ZD_CHECK(r.event_handlers >= 2U);
        ZD_CHECK(r.dangerous_urls >= 1U);
        ZD_CHECK(r.tokens >= 4U);
        /* Sanitizer removes scripts, on* handlers and javascript: URLs. */
        n = zd_bp_sanitize_html(evil, (uint32_t)strlen(evil), out,
                                (uint32_t)sizeof(out));
        ZD_CHECK(n > 0);
        ZD_CHECK(strstr(out, "<script") == 0);
        ZD_CHECK(strstr(out, "alert(1)") == 0);
        ZD_CHECK(strstr(out, "onclick") == 0);
        ZD_CHECK(strstr(out, "onerror") == 0);
        ZD_CHECK(strstr(out, "javascript:") == 0);
        ZD_CHECK(strstr(out, "b.png") != 0); /* safe content preserved */
        ZD_CHECK(strstr(out, "x</a>") != 0);
        /* Clean HTML passes unchanged-ish and reports no hazards. */
        {
            const char *clean = "<p class=\"a\">hello <b>world</b></p>";
            struct zd_bp_scan_result rc;
            ZD_CHECK_OK(zd_bp_scan_html(clean, (uint32_t)strlen(clean), &rc));
            ZD_CHECK_EQ(rc.scripts, 0U);
            ZD_CHECK_EQ(rc.event_handlers, 0U);
            ZD_CHECK_EQ(rc.dangerous_urls, 0U);
            n = zd_bp_sanitize_html(clean, (uint32_t)strlen(clean), out,
                                    (uint32_t)sizeof(out));
            ZD_CHECK(strstr(out, "<p class=\"a\">") != 0);
            ZD_CHECK(strstr(out, "hello <b>world</b>") != 0);
        }
        /* Unterminated script is dropped to the end. */
        {
            const char *unterminated = "a<script>steal()";
            n = zd_bp_sanitize_html(unterminated,
                                    (uint32_t)strlen(unterminated), out,
                                    (uint32_t)sizeof(out));
            ZD_CHECK(n == 1 && out[0] == 'a' && out[1] == 0);
        }
        /* Over-nesting is rejected; malformed args rejected. */
        {
            char deep[600];
            uint32_t i;
            for (i = 0; i + 3 < sizeof(deep); i += 3) {
                deep[i] = '<';
                deep[i + 1] = 'a';
                deep[i + 2] = '>';
            }
            deep[i] = 0;
            ZD_CHECK_EQ(zd_bp_scan_html(deep, (uint32_t)strlen(deep), &r), -22);
            ZD_CHECK(r.rejected >= 1U);
        }
        ZD_CHECK_EQ(zd_bp_scan_html(0, 4, &r), -22);
        ZD_CHECK_EQ(zd_bp_scan_html("x", 1, 0), -22);
        ZD_CHECK_EQ(zd_bp_sanitize_html(0, 1, out, sizeof(out)), -22);
        ZD_CHECK_EQ(zd_bp_sanitize_html("x", 1, out, 0), -22);
        /* Output cap is respected: never overruns. */
        {
            char tiny[8];
            n = zd_bp_sanitize_html(evil, (uint32_t)strlen(evil), tiny,
                                    (uint32_t)sizeof(tiny));
            ZD_CHECK(n >= 0 && n < (int)sizeof(tiny));
            ZD_CHECK(tiny[n] == 0);
        }
    }
}

static void test_bp_malformed_css_js_media_font(void) {
    zd_test_current = "bp_malformed_css_js_media_font";
    {
        struct zd_bp_scan_result r;
        const char *css_ok = "body { color: red; } a { margin: 0 }";
        const char *css_unbalanced = "body { color: red;";
        const char *css_expression = "a { width: expression(alert(1)); }";
        const char *css_js = "a { background: url(javascript:alert(1)); }";
        const char *css_comment = "a { /* unterminated";
        ZD_CHECK_OK(zd_bp_scan_css(css_ok, (uint32_t)strlen(css_ok), &r));
        ZD_CHECK_EQ(r.max_depth, 1U);
        ZD_CHECK_EQ(zd_bp_scan_css(css_unbalanced,
                                   (uint32_t)strlen(css_unbalanced), &r), -22);
        ZD_CHECK_EQ(zd_bp_scan_css(css_expression,
                                   (uint32_t)strlen(css_expression), &r), -22);
        ZD_CHECK(r.dangerous_urls >= 1U);
        ZD_CHECK_EQ(zd_bp_scan_css(css_js, (uint32_t)strlen(css_js), &r), -22);
        ZD_CHECK_EQ(zd_bp_scan_css(css_comment,
                                   (uint32_t)strlen(css_comment), &r), -22);
        ZD_CHECK_EQ(zd_bp_scan_css(0, 1, &r), -22);
        /* JS: valid, unterminated string, unbalanced brace, long token. */
        {
            const char *js_ok = "function f() { return \"a}b\"; } // c";
            const char *js_string = "var x = \"unterminated;";
            const char *js_brace = "function f() { return 1;";
            char longtok[200];
            ZD_CHECK_OK(zd_bp_scan_js(js_ok, (uint32_t)strlen(js_ok), &r));
            ZD_CHECK_EQ(zd_bp_scan_js(js_string, (uint32_t)strlen(js_string),
                                      &r), -22);
            ZD_CHECK_EQ(zd_bp_scan_js(js_brace, (uint32_t)strlen(js_brace),
                                      &r), -22);
            memset(longtok, 'a', sizeof(longtok));
            longtok[sizeof(longtok) - 1] = 0;
            ZD_CHECK_EQ(zd_bp_scan_js(longtok, (uint32_t)strlen(longtok),
                                      &r), -22);
            ZD_CHECK_EQ(zd_bp_scan_js(0, 1, &r), -22);
        }
        /* Media containers: RIFF/WAVE and ISO-BMFF box lengths. */
        {
            unsigned char riff[16];
            unsigned char mp4[24];
            unsigned char bad_mp4[16];
            unsigned char bad_riff[12];
            memset(riff, 0, sizeof(riff));
            riff[0] = 'R'; riff[1] = 'I'; riff[2] = 'F'; riff[3] = 'F';
            riff[8] = 'W'; riff[9] = 'A'; riff[10] = 'V'; riff[11] = 'E';
            riff[4] = 8; /* payload = 8 bytes, 8+8 = 16 = len */
            ZD_CHECK_OK(zd_bp_scan_media(riff, sizeof(riff), &r));
            /* RIFF payload declared larger than the buffer is rejected. */
            ZD_CHECK_EQ(zd_bp_scan_media(riff, 12, &r), -22);
            memset(bad_riff, 0, sizeof(bad_riff));
            bad_riff[0] = 'R'; bad_riff[1] = 'I'; bad_riff[2] = 'F';
            bad_riff[3] = 'F'; bad_riff[8] = 'W'; bad_riff[9] = 'A';
            bad_riff[10] = 'V'; bad_riff[11] = 'E';
            bad_riff[4] = 0xFF; /* 255 payload > buffer */
            ZD_CHECK_EQ(zd_bp_scan_media(bad_riff, sizeof(bad_riff), &r), -22);
            ZD_CHECK_EQ(zd_bp_scan_media(riff, 4, &r), -22);
            ZD_CHECK_EQ(zd_bp_scan_media(0, 8, &r), -22);
            /* MP4: box size 16 fits in 24; trailing 8-byte box of size 8. */
            memset(mp4, 0, sizeof(mp4));
            mp4[0] = 16;
            mp4[16] = 8;
            ZD_CHECK_OK(zd_bp_scan_media(mp4, sizeof(mp4), &r));
            ZD_CHECK_EQ(r.tokens, 2U);
            /* Declared box length beyond the buffer is rejected. */
            memset(bad_mp4, 0, sizeof(bad_mp4));
            bad_mp4[0] = 100;
            ZD_CHECK_EQ(zd_bp_scan_media(bad_mp4, sizeof(bad_mp4), &r), -22);
            memset(bad_mp4, 0, sizeof(bad_mp4));
            bad_mp4[0] = 4; /* size < header */
            ZD_CHECK_EQ(zd_bp_scan_media(bad_mp4, sizeof(bad_mp4), &r), -22);
        }
        /* Font glyph bounds: printable ASCII only. */
        ZD_CHECK_EQ(zd_bp_scan_font_glyph(' '), 1);
        ZD_CHECK_EQ(zd_bp_scan_font_glyph('A'), 1);
        ZD_CHECK_EQ(zd_bp_scan_font_glyph('~'), 1);
        ZD_CHECK_EQ(zd_bp_scan_font_glyph(0x1F), 0);
        ZD_CHECK_EQ(zd_bp_scan_font_glyph(0x7F), 0);
        ZD_CHECK_EQ(zd_bp_scan_font_glyph(0x4E00), 0);
        ZD_CHECK_EQ(zd_bp_scan_font_glyph(0xFFFFFFFFU), 0);
    }
}

static void test_bp_pdf_and_fuzz(void) {
    zd_test_current = "bp_pdf_and_fuzz";
    {
        /* PDF malformed cases through the existing parser: every result must
         * be a documented failure and never a crash. */
        static const char *const bad_pdf[] = {
            "",
            "not a pdf",
            "%PDF-1.7",
            "%PDF-1.7\n1 0 obj << /Type /Catalog",
            "%PDF-1.7\ngarbage\0\0\0binary",
            "%PDF-1.7\ntrailer << /Root 999 0 R >>\n%%EOF\n"
        };
        uint32_t i;
        for (i = 0; i < sizeof(bad_pdf) / sizeof(bad_pdf[0]); ++i) {
            struct zd_pdf doc;
            uint32_t len = (uint32_t)strlen(bad_pdf[i]);
            int rc = zd_pdf_open((const uint8_t *)bad_pdf[i], len, &doc);
            ZD_CHECK(rc != 0); /* fail closed */
        }
        /* Deterministic mutation fuzz over the HTML sanitizer and CSS/JS
         * scanners: never crash, output always NUL-terminated within cap. */
        {
            uint32_t seed = 0x5EED1234U;
            char buf[128];
            char out[64];
            uint32_t iter;
            for (iter = 0; iter < 256U; ++iter) {
                uint32_t len = 0, j;
                seed ^= seed << 13;
                seed ^= seed >> 17;
                seed ^= seed << 5;
                len = seed % 100U;
                for (j = 0; j < len; ++j) {
                    seed ^= seed << 13;
                    seed ^= seed >> 17;
                    seed ^= seed << 5;
                    /* Bias toward HTML/CSS/JS metacharacters. */
                    switch (seed % 10U) {
                    case 0: buf[j] = '<'; break;
                    case 1: buf[j] = '>'; break;
                    case 2: buf[j] = '{'; break;
                    case 3: buf[j] = '}'; break;
                    case 4: buf[j] = '"'; break;
                    case 5: buf[j] = '/'; break;
                    case 6: buf[j] = 'a'; break;
                    case 7: buf[j] = 'o'; break;
                    case 8: buf[j] = (char)(seed >> 16); break;
                    default: buf[j] = ' '; break;
                    }
                }
                buf[len] = 0;
                {
                    /* Inputs with embedded NULs are still bounded by len. */
                    struct zd_bp_scan_result r;
                    int rc = zd_bp_scan_html(buf, len, &r);
                    ZD_CHECK(rc == 0 || rc == -22);
                    rc = zd_bp_scan_css(buf, len, &r);
                    ZD_CHECK(rc == 0 || rc == -22);
                    rc = zd_bp_scan_js(buf, len, &r);
                    ZD_CHECK(rc == 0 || rc == -22);
                    rc = zd_bp_sanitize_html(buf, len, out,
                                             (uint32_t)sizeof(out));
                    ZD_CHECK(rc >= 0 && rc < (int)sizeof(out));
                    ZD_CHECK(out[rc] == 0);
                }
                {
                    uint32_t j2;
                    for (j2 = 0; j2 < len; ++j2) {
                        seed ^= seed << 13;
                        seed ^= seed >> 17;
                        seed ^= seed << 5;
                        buf[j2] = (char)(seed >> 24);
                    }
                    {
                        struct zd_bp_scan_result r;
                        int rc = zd_bp_scan_media((const unsigned char *)buf,
                                                  len, &r);
                        ZD_CHECK(rc == 0 || rc == -22);
                    }
                }
            }
        }
    }
}

static void test_bp_renderer_sandbox(void) {
    zd_test_current = "bp_renderer_sandbox";
    {
        struct zd_sandbox sb;
        struct zd_sb_audit audit[16];
        int n;
        zd_sandbox_init(&sb);
        /* Renderer profile grants display output only. */
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_mask(), 1u << ZD_SB_DISPLAY);
        ZD_CHECK_OK(zd_bp_renderer_sandbox_provision(&sb));
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, ZD_SB_DISPLAY), 0);
        /* Every other class is denied — filesystem, network, spawn, audio,
         * devices; escape attempts fail closed and are audited. */
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, ZD_SB_FS_READ), -1);
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, ZD_SB_FS_WRITE), -1);
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, ZD_SB_NET_CLIENT), -1);
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, ZD_SB_NET_SERVER), -1);
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, ZD_SB_PROC_SPAWN), -1);
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, ZD_SB_AUDIO), -1);
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, ZD_SB_DEVICE), -1);
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, 99), -1);
        ZD_CHECK_EQ(sb.stats.denied, 7U);
        ZD_CHECK_EQ(sb.stats.rejected, 1U);
        /* Unexpected kernel classes beyond the known set also deny. */
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, -1), -1);
        n = zd_sandbox_audit_recent(&sb, audit, 16);
        ZD_CHECK(n > 0);
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(0, ZD_SB_DISPLAY), -1);
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_provision(0), -22);
        /* Provisioning is idempotent and restores the least-privilege mask
         * even if someone widened it. */
        ZD_CHECK_OK(zd_sandbox_define(&sb, "renderer", ZD_SB_ALL));
        ZD_CHECK_OK(zd_bp_renderer_sandbox_provision(&sb));
        ZD_CHECK_EQ(zd_bp_renderer_sandbox_check(&sb, ZD_SB_FS_WRITE), -1);
    }
}

static void test_bp_background_work(void) {
    zd_test_current = "bp_background_work";
    {
        struct zd_bp_background bg;
        struct zd_bp_origin a, b;
        uint32_t token = 0, state = 0, done_steps = 0, i;

        zd_bp_background_init(&bg);
        ZD_CHECK_OK(zd_bp_origin_parse("https://news.example/", &a));
        ZD_CHECK_OK(zd_bp_origin_parse("https://ads.example/", &b));

        /* Work requires a live registration and sane bounds. */
        ZD_CHECK_EQ(zd_bp_background_begin_work(&bg, &a, 3, 0, 100, &token), -2);
        ZD_CHECK_OK(zd_bp_background_register(&bg, &a));
        ZD_CHECK_EQ(zd_bp_background_begin_work(&bg, &a, 0, 0, 100, &token), -22);
        ZD_CHECK_EQ(zd_bp_background_begin_work(&bg, &a, 65, 0, 100, &token), -22);
        ZD_CHECK_EQ(zd_bp_background_begin_work(&bg, &a, 3, 0, 100, 0), -22);
        ZD_CHECK_EQ(zd_bp_background_begin_work(&bg, &b, 3, 0, 100, &token), -2);

        /* Step, suspend (no progress), resume, cancel mid-flight. */
        ZD_CHECK_OK(zd_bp_background_begin_work(&bg, &a, 3, 0, 100, &token));
        ZD_CHECK(token != 0);
        ZD_CHECK_EQ(bg.stats.begun, 1U);
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, token, 100), 1);
        ZD_CHECK_OK(zd_bp_background_work_query(&bg, token, &state, &done_steps));
        ZD_CHECK_EQ(state, ZD_BP_BG_WORK_RUNNING);
        ZD_CHECK_EQ(done_steps, 1U);
        ZD_CHECK_OK(zd_bp_background_suspend(&bg, token));
        ZD_CHECK_EQ(bg.stats.suspended, 1U);
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, token, 101), -11);
        ZD_CHECK_OK(zd_bp_background_work_query(&bg, token, &state, &done_steps));
        ZD_CHECK_EQ(state, ZD_BP_BG_WORK_SUSPENDED);
        ZD_CHECK_EQ(done_steps, 1U);
        ZD_CHECK_EQ(zd_bp_background_suspend(&bg, token), -11);
        ZD_CHECK_OK(zd_bp_background_resume(&bg, token));
        ZD_CHECK_EQ(bg.stats.resumed, 1U);
        ZD_CHECK_EQ(zd_bp_background_resume(&bg, token), -11);
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, token, 102), 1);
        ZD_CHECK_OK(zd_bp_background_cancel(&bg, token));
        ZD_CHECK_OK(zd_bp_background_cancel(&bg, token));
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, token, 103), -125);
        ZD_CHECK_EQ(bg.stats.cancelled, 1U);
        ZD_CHECK_EQ(bg.stats.completed, 0U);
        ZD_CHECK_EQ(zd_bp_background_work_query(&bg, token, &state, &done_steps), -2);
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, token, 104), -2);
        ZD_CHECK_EQ(zd_bp_background_cancel(&bg, token), -2);
        ZD_CHECK_EQ(zd_bp_background_suspend(&bg, token), -2);
        ZD_CHECK_EQ(zd_bp_background_resume(&bg, token), -2);

        /* Budget deadline: a step past it times out and frees the slot. */
        ZD_CHECK_OK(zd_bp_background_begin_work(&bg, &a, 2, 5, 200, &token));
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, token, 200), 1);
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, token, 206), -110);
        ZD_CHECK_EQ(bg.stats.timed_out, 1U);
        ZD_CHECK_EQ(zd_bp_background_work_query(&bg, token, 0, 0), -2);

        /* Completion path frees the slot and counts once. */
        ZD_CHECK_OK(zd_bp_background_begin_work(&bg, &a, 2, 0, 300, &token));
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, token, 300), 1);
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, token, 301), 0);
        ZD_CHECK_EQ(bg.stats.completed, 1U);

        /* In-flight slots are bounded. */
        uint32_t tokens[ZD_BP_BG_MAX_INFLIGHT];
        for (i = 0; i < ZD_BP_BG_MAX_INFLIGHT; ++i)
            ZD_CHECK_OK(zd_bp_background_begin_work(&bg, &a, 1, 0, 400, &tokens[i]));
        ZD_CHECK_EQ(zd_bp_background_begin_work(&bg, &a, 1, 0, 400, &token), -16);
        /* Unregistering to zero cancels in-flight items immediately. */
        uint32_t cancelled_before = bg.stats.cancelled;
        ZD_CHECK_OK(zd_bp_background_unregister(&bg, &a));
        ZD_CHECK_EQ(bg.stats.cancelled, cancelled_before + ZD_BP_BG_MAX_INFLIGHT);
        ZD_CHECK_EQ(zd_bp_background_work_query(&bg, tokens[0], 0, 0), -2);
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, tokens[0], 401), -2);
        /* Slots are free again after re-registration. */
        ZD_CHECK_OK(zd_bp_background_register(&bg, &a));
        ZD_CHECK_OK(zd_bp_background_begin_work(&bg, &a, 1, 0, 500, &token));
        ZD_CHECK_EQ(zd_bp_background_work_step(&bg, token, 500), 0);
    }
}

void zd_test_browser_policy_suite(void) {
    printf(" suite: browser-untrusted-content-policy\n");
    ZD_RUN(test_bp_origin);
    ZD_RUN(test_bp_storage);
    ZD_RUN(test_bp_permissions);
    ZD_RUN(test_bp_downloads);
    ZD_RUN(test_bp_popups_background);
    ZD_RUN(test_bp_background_work);
    ZD_RUN(test_bp_renderer_memory);
    ZD_RUN(test_bp_crash_loop);
    ZD_RUN(test_bp_update_rollback);
    ZD_RUN(test_bp_malformed_html);
    ZD_RUN(test_bp_malformed_css_js_media_font);
    ZD_RUN(test_bp_pdf_and_fuzz);
    ZD_RUN(test_bp_renderer_sandbox);
}
