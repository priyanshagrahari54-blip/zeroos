/* zspeedial tests — ranking, eviction, manager, negative battery. */

#include "test_harness.h"
#include <zeroos/desktop/zspeedial.h>

static void sd_basic(void) {
    struct zd_speedial s;
    struct zd_speedial_entry e;
    uint32_t idx[8], n;
    zd_speedial_init(&s);
    ZD_CHECK_OK(zd_speedial_visit(&s, "http://a", "A", 1000));
    ZD_CHECK_OK(zd_speedial_visit(&s, "http://b", "B", 1500));
    ZD_CHECK_OK(zd_speedial_visit(&s, "http://a", "A2", 2000));
    ZD_CHECK(s.used == 2);
    ZD_CHECK_OK(zd_speedial_get(&s, "http://a", &e));
    ZD_CHECK(e.visits == 2 && e.last_ms == 2000);
    ZD_CHECK(zd_str_equal(e.title, "A2"));
    n = zd_speedial_rank(&s, idx, 8);
    ZD_CHECK(n == 2);
    ZD_CHECK(zd_str_equal(s.entries[idx[0]].url, "http://a"));
    ZD_CHECK(zd_str_equal(s.entries[idx[1]].url, "http://b"));
}

static void sd_ties(void) {
    struct zd_speedial s;
    uint32_t idx[8], n;
    zd_speedial_init(&s);
    ZD_CHECK_OK(zd_speedial_visit(&s, "http://c", "", 1100));
    ZD_CHECK_OK(zd_speedial_visit(&s, "http://d", "", 1200));
    n = zd_speedial_rank(&s, idx, 8);
    ZD_CHECK(n == 2);
    ZD_CHECK(zd_str_equal(s.entries[idx[0]].url, "http://d")); /* newer */
    ZD_CHECK(zd_str_equal(s.entries[idx[1]].url, "http://c"));
}

static void sd_evict(void) {
    struct zd_speedial s;
    struct zd_speedial_entry e;
    char url[ZD_SPEEDIAL_URL];
    uint32_t i;
    zd_speedial_init(&s);
    for (i = 0; i < 5; ++i)
        ZD_CHECK_OK(zd_speedial_visit(&s, "http://x", "X", 100 + i));
    for (i = 0; i < ZD_SPEEDIAL_TILES - 1; ++i) {
        url[0] = 'h'; url[1] = 't'; url[2] = 't'; url[3] = 'p';
        url[4] = ':'; url[5] = '/'; url[6] = '/'; url[7] = 's';
        url[8] = (char)('0' + i / 10);
        url[9] = (char)('0' + i % 10);
        url[10] = 0;
        ZD_CHECK_OK(zd_speedial_visit(&s, url, "", 200 + i));
    }
    ZD_CHECK(s.used == ZD_SPEEDIAL_TILES);
    /* fresh single evicts the coldest single (http://s00 @ 200) */
    ZD_CHECK_OK(zd_speedial_visit(&s, "http://new", "N", 300));
    ZD_CHECK(s.used == ZD_SPEEDIAL_TILES);
    ZD_CHECK_ERR(zd_speedial_get(&s, "http://s00", &e), ZD_ENOENT);
    ZD_CHECK_OK(zd_speedial_get(&s, "http://new", &e));
    ZD_CHECK(e.visits == 1);
    ZD_CHECK_OK(zd_speedial_get(&s, "http://x", &e));
    ZD_CHECK(e.visits == 5); /* established entry survives */

    /* full table of 2-visit entries rejects a fresh single */
    zd_speedial_init(&s);
    for (i = 0; i < ZD_SPEEDIAL_TILES; ++i) {
        url[0] = 'h'; url[1] = 't'; url[2] = 't'; url[3] = 'p';
        url[4] = ':'; url[5] = '/'; url[6] = '/'; url[7] = 'w';
        url[8] = (char)('0' + i / 10);
        url[9] = (char)('0' + i % 10);
        url[10] = 0;
        ZD_CHECK_OK(zd_speedial_visit(&s, url, "", 10 * i));
        ZD_CHECK_OK(zd_speedial_visit(&s, url, "", 10 * i + 1));
    }
    ZD_CHECK(zd_speedial_visit(&s, "http://late", "", 999) == 1);
    ZD_CHECK(s.used == ZD_SPEEDIAL_TILES);
}

static void sd_manage(void) {
    struct zd_speedial s;
    struct zd_speedial_entry e;
    zd_speedial_init(&s);
    ZD_CHECK_OK(zd_speedial_visit(&s, "http://m", "M", 1));
    ZD_CHECK_ERR(zd_speedial_get(&s, "http://zzz", &e), ZD_ENOENT);
    ZD_CHECK_OK(zd_speedial_remove(&s, "http://m"));
    ZD_CHECK_ERR(zd_speedial_remove(&s, "http://m"), ZD_ENOENT);
    ZD_CHECK(s.used == 0);
    ZD_CHECK_OK(zd_speedial_visit(&s, "http://m2", "", 2));
    zd_speedial_clear(&s);
    ZD_CHECK(s.used == 0);
}

static void sd_neg(void) {
    struct zd_speedial s;
    struct zd_speedial_entry e;
    uint32_t idx[4];
    char big[ZD_SPEEDIAL_URL + 1];
    uint32_t i;
    zd_speedial_init(&s);
    ZD_CHECK_ERR(zd_speedial_visit(NULL, "http://a", "", 0), ZD_EINVAL);
    ZD_CHECK_ERR(zd_speedial_visit(&s, NULL, "", 0), ZD_EINVAL);
    ZD_CHECK(zd_speedial_visit(&s, "", "", 0) == 1);
    for (i = 0; i < ZD_SPEEDIAL_URL; ++i)
        big[i] = 'u';
    big[ZD_SPEEDIAL_URL] = 0;
    ZD_CHECK(zd_speedial_visit(&s, big, "", 0) == 1); /* 96 >= cap */
    big[ZD_SPEEDIAL_URL - 1] = 0;
    ZD_CHECK_OK(zd_speedial_visit(&s, big, "", 0)); /* 95 fits */
    {
        char t[ZD_SPEEDIAL_TITLE + 1];
        for (i = 0; i < ZD_SPEEDIAL_TITLE; ++i)
            t[i] = 't';
        t[ZD_SPEEDIAL_TITLE] = 0; /* exactly 48 = cap -> rejected */
        ZD_CHECK(zd_speedial_visit(&s, "http://big", t, 0) == 1);
    }
    ZD_CHECK(zd_speedial_rank(NULL, idx, 4) == 0);
    ZD_CHECK(zd_speedial_rank(&s, NULL, 4) == 0);
    ZD_CHECK(zd_speedial_rank(&s, idx, 0) == 0);
    ZD_CHECK_ERR(zd_speedial_get(NULL, "http://a", &e), ZD_EINVAL);
    ZD_CHECK_ERR(zd_speedial_get(&s, NULL, &e), ZD_EINVAL);
    ZD_CHECK_ERR(zd_speedial_get(&s, "http://a", NULL), ZD_EINVAL);
    ZD_CHECK_ERR(zd_speedial_remove(NULL, "http://a"), ZD_EINVAL);
    ZD_CHECK_ERR(zd_speedial_remove(&s, NULL), ZD_EINVAL);
    zd_speedial_init(NULL); /* must not crash */
    zd_speedial_clear(NULL);
}

void zd_test_zspeedial_suite(void) {
    ZD_RUN(sd_basic);
    ZD_RUN(sd_ties);
    ZD_RUN(sd_evict);
    ZD_RUN(sd_manage);
    ZD_RUN(sd_neg);
}
