/* Windows / Android runtime operational policy tests (Section U). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

#define RP_EINVAL (-22)
#define RP_ENOENT (-2)
#define RP_EPERM (-3)
#define RP_EBUSY (-16)
#define RP_ENOSPC (-28)
#define RP_ENOSYS (-38)

static void test_rp_startup_cost(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_startup_cost";
    {
        zd_rp_init(&rp);
        /* A first start over the cold budget is refused and leaves the
         * runtime dormant (fail closed). */
        ZD_CHECK_EQ(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_ANDROID,
                                        ZD_RP_STARTUP_COLD_BUDGET_TICKS + 1),
                    RP_ENOSPC);
        ZD_CHECK_EQ(zd_rp_runtime_get_state(&rp, ZD_RP_RUNTIME_ANDROID),
                    ZD_RP_STATE_DORMANT);
        ZD_CHECK_EQ(rp.runtimes[ZD_RP_RUNTIME_ANDROID].over_budget, 1U);
        /* In-budget cold start is recorded. */
        ZD_CHECK_OK(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_ANDROID, 12));
        ZD_CHECK_EQ(rp.runtimes[ZD_RP_RUNTIME_ANDROID].cold_start_ticks, 12ULL);
        ZD_CHECK_EQ(zd_rp_runtime_get_state(&rp, ZD_RP_RUNTIME_ANDROID),
                    ZD_RP_STATE_ACTIVE);
        /* Starting an active runtime is a busy error, not a restart. */
        ZD_CHECK_EQ(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_ANDROID, 1),
                    RP_EBUSY);
        ZD_CHECK_OK(zd_rp_runtime_stop(&rp, ZD_RP_RUNTIME_ANDROID));
        /* Second (warm) start uses the tighter warm budget. */
        ZD_CHECK_EQ(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_ANDROID,
                                        ZD_RP_STARTUP_WARM_BUDGET_TICKS + 1),
                    RP_ENOSPC);
        ZD_CHECK_OK(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_ANDROID, 4));
        ZD_CHECK_EQ(rp.runtimes[ZD_RP_RUNTIME_ANDROID].warm_start_ticks, 4ULL);
        ZD_CHECK_EQ(rp.runtimes[ZD_RP_RUNTIME_ANDROID].starts, 2U);
        ZD_CHECK_EQ(zd_rp_runtime_start(&rp, (enum zd_rp_runtime)9, 1),
                    RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_runtime_start(0, ZD_RP_RUNTIME_ANDROID, 1), RP_EINVAL);
    }
}

static void test_rp_dormancy(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_dormancy";
    {
        uint32_t pid = 0;
        zd_rp_init(&rp);
        /* Dormant at init with zero resident bytes. */
        ZD_CHECK_EQ(zd_rp_runtime_dormant(&rp, ZD_RP_RUNTIME_WINDOWS), 1);
        ZD_CHECK_EQ(zd_rp_runtime_dormant(&rp, ZD_RP_RUNTIME_ANDROID), 1);
        ZD_CHECK_EQ(zd_rp_runtime_resident(&rp, ZD_RP_RUNTIME_ANDROID), 0ULL);
        /* A process cannot start against a dormant runtime. */
        ZD_CHECK_EQ(zd_rp_process_create(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                         &pid), RP_EBUSY);
        ZD_CHECK_OK(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_ANDROID, 3));
        ZD_CHECK_EQ(zd_rp_runtime_dormant(&rp, ZD_RP_RUNTIME_ANDROID), 0);
        ZD_CHECK(zd_rp_runtime_resident(&rp, ZD_RP_RUNTIME_ANDROID) > 0ULL);
        ZD_CHECK_OK(zd_rp_process_create(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                         &pid));
        ZD_CHECK_OK(zd_rp_runtime_stop(&rp, ZD_RP_RUNTIME_ANDROID));
        ZD_CHECK_EQ(zd_rp_runtime_resident(&rp, ZD_RP_RUNTIME_ANDROID), 0ULL);
        ZD_CHECK_EQ(zd_rp_runtime_dormant(&rp, ZD_RP_RUNTIME_ANDROID), 1);
        ZD_CHECK(rp.stats.dormant_checks >= 4U);
        /* The other runtime is untouched by this runtime's stop. */
        ZD_CHECK_OK(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_WINDOWS, 2));
        ZD_CHECK_EQ(zd_rp_runtime_dormant(&rp, ZD_RP_RUNTIME_WINDOWS), 0);
        /* Stopping a dormant runtime is idempotent. */
        ZD_CHECK_OK(zd_rp_runtime_stop(&rp, ZD_RP_RUNTIME_ANDROID));
    }
}

static void test_rp_process_isolation(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_process_isolation";
    {
        uint32_t a = 0, b = 0, c = 0;
        const struct zd_rp_process *pa;
        zd_rp_init(&rp);
        ZD_CHECK_OK(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_ANDROID, 1));
        ZD_CHECK_OK(zd_rp_process_create(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                         &a));
        ZD_CHECK_OK(zd_rp_process_create(&rp, ZD_RP_RUNTIME_ANDROID, "notes",
                                         &b));
        ZD_CHECK_EQ(zd_rp_process_isolated(&rp, a, b), 1);
        ZD_CHECK_EQ(zd_rp_process_isolated(&rp, a, a), 0);
        ZD_CHECK_EQ(zd_rp_process_isolated(&rp, a, 999), 0);
        pa = zd_rp_process_find(&rp, a);
        ZD_CHECK(pa != 0);
        ZD_CHECK_EQ(pa->runtime, ZD_RP_RUNTIME_ANDROID);
        ZD_CHECK(strcmp(pa->app, "calc") == 0);
        /* Distinct uid and address-space tag per process. */
        ZD_CHECK(pa->uid != zd_rp_process_find(&rp, b)->uid);
        ZD_CHECK(pa->address_space != zd_rp_process_find(&rp, b)->address_space);
        /* A process may touch itself, never another process. */
        ZD_CHECK_OK(zd_rp_process_access(&rp, a, a));
        ZD_CHECK_EQ(zd_rp_process_access(&rp, a, b), RP_EPERM);
        ZD_CHECK_EQ(rp.stats.process_denied, 1U);
        ZD_CHECK_EQ(zd_rp_process_access(&rp, a, 999), RP_ENOENT);
        /* Destroy tears down the process and its mappings. */
        ZD_CHECK_OK(zd_rp_mem_map(&rp, c == 0 ? a : c, 0x400000, 0x1000,
                                  ZD_RP_MEM_R | ZD_RP_MEM_W));
        ZD_CHECK_OK(zd_rp_process_destroy(&rp, a));
        ZD_CHECK(zd_rp_process_find(&rp, a) == 0);
        ZD_CHECK_EQ(zd_rp_process_destroy(&rp, a), RP_ENOENT);
        ZD_CHECK_EQ(zd_rp_process_create(&rp, ZD_RP_RUNTIME_ANDROID, "a/b",
                                         &c), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_process_create(&rp, ZD_RP_RUNTIME_ANDROID, "",
                                         &c), RP_EINVAL);
    }
}

static void test_rp_foreign_memory_permissions(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_foreign_memory_permissions";
    {
        uint32_t pid = 0;
        zd_rp_init(&rp);
        ZD_CHECK_OK(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_WINDOWS, 1));
        ZD_CHECK_OK(zd_rp_process_create(&rp, ZD_RP_RUNTIME_WINDOWS, "app",
                                         &pid));
        /* W^X: writable+executable is refused and counted. */
        ZD_CHECK_EQ(zd_rp_mem_map(&rp, pid, 0x1000, 0x1000,
                                  ZD_RP_MEM_R | ZD_RP_MEM_W | ZD_RP_MEM_X),
                    RP_EPERM);
        ZD_CHECK_EQ(rp.stats.wx_denied, 1U);
        /* Executable read-only foreign code maps; executable check sees it. */
        ZD_CHECK_OK(zd_rp_mem_map(&rp, pid, 0x1000, 0x1000,
                                  ZD_RP_MEM_R | ZD_RP_MEM_X));
        ZD_CHECK_EQ(zd_rp_mem_executable(&rp, pid, 0x1200), 1);
        /* Data page: never executable. */
        ZD_CHECK_OK(zd_rp_mem_map(&rp, pid, 0x2000, 0x1000,
                                  ZD_RP_MEM_R | ZD_RP_MEM_W));
        ZD_CHECK_EQ(zd_rp_mem_executable(&rp, pid, 0x2000), 0);
        /* Turning a data page executable in place is refused; dropping the
         * write bit first is the legal W^X transition. */
        ZD_CHECK_EQ(zd_rp_mem_protect(&rp, pid, 0x2000,
                                      ZD_RP_MEM_R | ZD_RP_MEM_W | ZD_RP_MEM_X),
                    RP_EPERM);
        ZD_CHECK_OK(zd_rp_mem_protect(&rp, pid, 0x2000,
                                      ZD_RP_MEM_R | ZD_RP_MEM_X));
        ZD_CHECK_EQ(zd_rp_mem_executable(&rp, pid, 0x2000), 1);
        /* Zero permissions, duplicate address, missing region, bad length. */
        ZD_CHECK_EQ(zd_rp_mem_map(&rp, pid, 0x3000, 0x1000, 0), RP_EPERM);
        ZD_CHECK_EQ(zd_rp_mem_map(&rp, pid, 0x1000, 0x1000, ZD_RP_MEM_R),
                    RP_EBUSY);
        ZD_CHECK_EQ(zd_rp_mem_map(&rp, pid, 0x4000, 0, ZD_RP_MEM_R),
                    RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_mem_map(&rp, pid, 0, 0x1000, ZD_RP_MEM_R),
                    RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_mem_unmap(&rp, pid, 0x9000), RP_ENOENT);
        ZD_CHECK_OK(zd_rp_mem_unmap(&rp, pid, 0x1000));
        ZD_CHECK_EQ(zd_rp_mem_executable(&rp, pid, 0x1000), 0);
        /* Another process cannot see or protect this process's memory. */
        ZD_CHECK_EQ(zd_rp_mem_protect(&rp, pid + 100, 0x2000, ZD_RP_MEM_R),
                    RP_ENOENT);
    }
}

static void test_rp_syscall_translation_boundary(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_syscall_translation_boundary";
    {
        uint32_t pid = 0, host = 0;
        struct zd_rp_diag diag;
        zd_rp_init(&rp);
        ZD_CHECK_OK(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_ANDROID, 1));
        ZD_CHECK_OK(zd_rp_process_create(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                         &pid));
        /* Register guest call 12 -> host 44 with 2 arguments. */
        ZD_CHECK_OK(zd_rp_syscall_register(&rp, ZD_RP_RUNTIME_ANDROID, 12, 44,
                                           2));
        /* A duplicate guest number is refused: one guest call, one mapping. */
        ZD_CHECK_EQ(zd_rp_syscall_register(&rp, ZD_RP_RUNTIME_ANDROID, 12, 45,
                                           2), RP_EBUSY);
        /* The same guest number in the other runtime is independent. */
        ZD_CHECK_OK(zd_rp_syscall_register(&rp, ZD_RP_RUNTIME_WINDOWS, 12, 50,
                                           1));
        ZD_CHECK_OK(zd_rp_syscall_translate(&rp, ZD_RP_RUNTIME_ANDROID, 12,
                                            &host));
        ZD_CHECK_EQ(host, 44U);
        /* Unmapped guest calls never pass through. */
        ZD_CHECK_EQ(zd_rp_syscall_translate(&rp, ZD_RP_RUNTIME_ANDROID, 99,
                                            &host), RP_ENOSYS);
        ZD_CHECK_EQ(rp.stats.syscall_unmapped, 1U);
        /* Invocation validates the mapping and the argument count. */
        ZD_CHECK_OK(zd_rp_syscall_invoke(&rp, pid, 12, 2, 100, &host));
        ZD_CHECK_EQ(host, 44U);
        ZD_CHECK_EQ(zd_rp_syscall_invoke(&rp, pid, 12, 3, 101, &host),
                    RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_syscall_invoke(&rp, pid, 77, 1, 102, &host),
                    RP_ENOSYS);
        ZD_CHECK_EQ(zd_rp_syscall_invoke(&rp, 999, 12, 2, 103, &host),
                    RP_ENOENT);
        ZD_CHECK_EQ(zd_rp_syscall_register(&rp, ZD_RP_RUNTIME_ANDROID, 1, 0,
                                           1), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_syscall_register(&rp, ZD_RP_RUNTIME_ANDROID, 1, 2,
                                           7), RP_EINVAL);
        /* Unsupported-call diagnostics are bounded, ordered newest-last and
         * carry the guest call, pid, refusal code and tick. */
        ZD_CHECK(zd_rp_diagnostic_count(&rp) >= 3U);
        ZD_CHECK_OK(zd_rp_diagnostic_get(&rp, zd_rp_diagnostic_count(&rp) - 1,
                                         &diag));
        ZD_CHECK_EQ(diag.code, (uint32_t)RP_ENOSYS);
        ZD_CHECK_EQ(diag.pid, pid);
        ZD_CHECK_EQ(diag.tick, 102ULL);
        ZD_CHECK_EQ(diag.runtime, ZD_RP_RUNTIME_ANDROID);
        ZD_CHECK_EQ(zd_rp_diagnostic_get(&rp, 999, &diag), RP_EINVAL);
        /* Ring stays bounded after many refusals. */
        {
            uint32_t i;
            for (i = 0; i < 200; ++i)
                (void)zd_rp_syscall_translate(&rp, ZD_RP_RUNTIME_ANDROID,
                                              200 + i, &host);
            ZD_CHECK(zd_rp_diagnostic_count(&rp) <= 32U);
            ZD_CHECK_OK(zd_rp_diagnostic_get(&rp, 31, &diag));
            ZD_CHECK_EQ(diag.guest_nr, 200U + 199U);
        }
    }
}

static void test_rp_shutdown_cleanup(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_shutdown_cleanup";
    {
        uint32_t pid = 0;
        uint64_t blob = 0;
        zd_rp_init(&rp);
        ZD_CHECK_OK(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_ANDROID, 1));
        ZD_CHECK_OK(zd_rp_process_create(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                         &pid));
        ZD_CHECK_OK(zd_rp_mem_map(&rp, pid, 0x5000, 0x2000, ZD_RP_MEM_R));
        ZD_CHECK_OK(zd_rp_gfx_put(&rp, "shader:v1", 4096, &blob));
        ZD_CHECK_EQ(zd_rp_shutdown_clean(&rp, ZD_RP_RUNTIME_ANDROID), 0);
        /* Shutdown releases processes, mappings, cache and residency. */
        ZD_CHECK_OK(zd_rp_shutdown(&rp, ZD_RP_RUNTIME_ANDROID));
        ZD_CHECK_EQ(zd_rp_shutdown_clean(&rp, ZD_RP_RUNTIME_ANDROID), 1);
        ZD_CHECK(zd_rp_process_find(&rp, pid) == 0);
        ZD_CHECK_EQ(zd_rp_mem_executable(&rp, pid, 0x5000), 0);
        ZD_CHECK_EQ(zd_rp_gfx_used(&rp), 0ULL);
        ZD_CHECK_EQ(rp.stats.shutdowns, 1U);
        ZD_CHECK_EQ(zd_rp_runtime_resident(&rp, ZD_RP_RUNTIME_ANDROID), 0ULL);
        /* The runtime can be started again after a clean shutdown. */
        ZD_CHECK_OK(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_ANDROID, 2));
        ZD_CHECK_EQ(zd_rp_runtime_get_state(&rp, ZD_RP_RUNTIME_ANDROID),
                    ZD_RP_STATE_ACTIVE);
        /* The graphics cache is not flushed while the other runtime is live,
         * and is flushed once the last runtime goes down. */
        ZD_CHECK_OK(zd_rp_runtime_start(&rp, ZD_RP_RUNTIME_WINDOWS, 2));
        ZD_CHECK_OK(zd_rp_gfx_put(&rp, "shader:v2", 4096, &blob));
        ZD_CHECK_OK(zd_rp_shutdown(&rp, ZD_RP_RUNTIME_ANDROID));
        ZD_CHECK_EQ(zd_rp_gfx_used(&rp), 4096ULL);
        ZD_CHECK_OK(zd_rp_shutdown(&rp, ZD_RP_RUNTIME_WINDOWS));
        ZD_CHECK_EQ(zd_rp_gfx_used(&rp), 0ULL);
        ZD_CHECK_EQ(zd_rp_shutdown(&rp, (enum zd_rp_runtime)7), RP_EINVAL);
    }
}

static void test_rp_per_app_limits(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_per_app_limits";
    {
        struct zd_rp_limits lim;
        const struct zd_rp_limits *found;
        zd_rp_init(&rp);
        memset(&lim, 0, sizeof(lim));
        lim.cpu_ticks = 100;
        lim.memory_bytes = 1024;
        lim.handles = 4;
        lim.sockets = 2;
        ZD_CHECK_OK(zd_rp_limits_set(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                     &lim));
        found = zd_rp_limits_find(&rp, ZD_RP_RUNTIME_ANDROID, "calc");
        ZD_CHECK(found != 0);
        ZD_CHECK_EQ(found->memory_bytes, 1024ULL);
        ZD_CHECK_EQ(zd_rp_limits_find(&rp, ZD_RP_RUNTIME_WINDOWS, "calc"), 0);
        /* Charges stay under the ceilings. */
        ZD_CHECK_OK(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                        ZD_RP_RES_MEMORY, 512));
        ZD_CHECK_OK(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                        ZD_RP_RES_MEMORY, 512));
        /* Over the ceiling: -28, counted, nothing charged. */
        ZD_CHECK_EQ(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                        ZD_RP_RES_MEMORY, 1), RP_ENOSPC);
        ZD_CHECK_EQ(rp.stats.limits_exceeded, 1U);
        ZD_CHECK_EQ(zd_rp_limits_find(&rp, ZD_RP_RUNTIME_ANDROID, "calc")
                        ->memory_used, 1024ULL);
        /* Handles and sockets are bounded 32-bit classes. */
        ZD_CHECK_OK(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                        ZD_RP_RES_HANDLES, 4));
        ZD_CHECK_EQ(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                        ZD_RP_RES_HANDLES, 1), RP_ENOSPC);
        ZD_CHECK_OK(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                        ZD_RP_RES_SOCKETS, 2));
        ZD_CHECK_EQ(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                        ZD_RP_RES_SOCKETS, 1), RP_ENOSPC);
        /* CPU ticks ceiling. */
        ZD_CHECK_OK(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                        ZD_RP_RES_CPU_TICKS, 100));
        ZD_CHECK_EQ(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                        ZD_RP_RES_CPU_TICKS, 1), RP_ENOSPC);
        /* Release frees capacity; release past zero clamps to zero. */
        ZD_CHECK_OK(zd_rp_limits_release(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                         ZD_RP_RES_MEMORY, 1024));
        ZD_CHECK_EQ(zd_rp_limits_find(&rp, ZD_RP_RUNTIME_ANDROID, "calc")
                        ->memory_used, 0ULL);
        ZD_CHECK_OK(zd_rp_limits_release(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                         ZD_RP_RES_MEMORY, 999));
        /* A zero ceiling means unlimited. */
        memset(&lim, 0, sizeof(lim));
        lim.memory_bytes = 0;
        ZD_CHECK_OK(zd_rp_limits_set(&rp, ZD_RP_RUNTIME_ANDROID, "big", &lim));
        ZD_CHECK_OK(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "big",
                                        ZD_RP_RES_MEMORY, 1ULL << 40));
        /* Unknown app and bad kind. */
        ZD_CHECK_EQ(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "ghost",
                                        ZD_RP_RES_MEMORY, 1), RP_ENOENT);
        ZD_CHECK_EQ(zd_rp_limits_charge(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                        (enum zd_rp_res_kind)77, 1), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_limits_set(&rp, ZD_RP_RUNTIME_ANDROID, "bad/name",
                                     &lim), RP_EINVAL);
    }
}

static void test_rp_graphics_cache(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_graphics_cache";
    {
        uint64_t blob = 0, blob2 = 0;
        uint32_t i;
        char key[24];
        zd_rp_init(&rp);
        ZD_CHECK_OK(zd_rp_gfx_put(&rp, "shader:a", 1024, &blob));
        ZD_CHECK(blob != 0);
        ZD_CHECK_EQ(zd_rp_gfx_get(&rp, "shader:a", &blob2), 1);
        ZD_CHECK_EQ(blob2, blob);
        ZD_CHECK_EQ(zd_rp_gfx_get(&rp, "shader:missing", &blob2), 0);
        ZD_CHECK_EQ(rp.stats.gfx_hits, 1U);
        ZD_CHECK_EQ(rp.stats.gfx_misses, 1U);
        /* Updating an existing key replaces its bytes, not adds them. */
        ZD_CHECK_OK(zd_rp_gfx_put(&rp, "shader:a", 2048, &blob));
        ZD_CHECK_EQ(zd_rp_gfx_used(&rp), 2048ULL);
        /* Oversize blobs and bad keys are refused. */
        ZD_CHECK_EQ(zd_rp_gfx_put(&rp, "shader:huge",
                                  ZD_RP_GFX_CACHE_MAX_BYTES + 1,
                                  &blob), RP_ENOSPC);
        ZD_CHECK_EQ(zd_rp_gfx_put(&rp, "", 1, &blob), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_gfx_put(&rp, "0123456789abcdefx", 1, &blob),
                    RP_EINVAL);
        /* Fill past the slot capacity: the least recently used entry is
         * evicted, and the cache never exceeds its byte ceiling. */
        ZD_CHECK_OK(zd_rp_gfx_clear(&rp));
        for (i = 0; i < ZD_RP_GFX_SLOTS; ++i) {
            memset(key, 0, sizeof(key));
            key[0] = 'k'; key[1] = (char)('a' + i);
            ZD_CHECK_OK(zd_rp_gfx_put(&rp, key, 1024, &blob));
        }
        /* Touch the first key so the second is the LRU victim. */
        ZD_CHECK_EQ(zd_rp_gfx_get(&rp, "ka", &blob), 1);
        ZD_CHECK_OK(zd_rp_gfx_put(&rp, "kz", 1024, &blob));
        ZD_CHECK_EQ(zd_rp_gfx_get(&rp, "ka", &blob), 1);
        ZD_CHECK_EQ(zd_rp_gfx_get(&rp, "kb", &blob), 0);
        ZD_CHECK_EQ(zd_rp_gfx_get(&rp, "kz", &blob), 1);
        ZD_CHECK(rp.stats.gfx_evictions >= 1U);
        ZD_CHECK(zd_rp_gfx_used(&rp) <= ZD_RP_GFX_SLOTS * 1024ULL);
    }
}

static void test_rp_filesystem_mapping(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_filesystem_mapping";
    {
        char out[ZD_RP_PATH_CAP];
        zd_rp_init(&rp);
        ZD_CHECK_OK(zd_rp_fs_map(&rp, ZD_RP_RUNTIME_ANDROID, "org.zeroos.calc",
                                 "/sdcard/notes.txt", out, sizeof(out)));
        ZD_CHECK(strcmp(out,
                        "/data/android/data/org.zeroos.calc/notes.txt") == 0);
        ZD_CHECK_EQ(zd_rp_fs_within_app(out, "org.zeroos.calc"), 1);
        /* A sibling app sharing a name prefix is not the same app. */
        ZD_CHECK_EQ(zd_rp_fs_within_app(out, "org.zeroos"), 0);
        ZD_CHECK_EQ(zd_rp_fs_within_app("/etc/passwd", "org.zeroos.calc"), 0);
        ZD_CHECK_OK(zd_rp_fs_map(&rp, ZD_RP_RUNTIME_ANDROID, "org.zeroos.calc",
                                 "/data/data/db.bin", out, sizeof(out)));
        ZD_CHECK(strcmp(out,
                        "/data/android/data/org.zeroos.calc/db.bin") == 0);
        /* Windows drive mapping folds into the app's compat root. */
        ZD_CHECK_OK(zd_rp_fs_map(&rp, ZD_RP_RUNTIME_WINDOWS, "NoteApp",
                                 "/C/Users/note.txt", out, sizeof(out)));
        ZD_CHECK(strcmp(out, "/data/compat/win/NoteApp/Users/note.txt") == 0);
        ZD_CHECK_EQ(zd_rp_fs_within_app(out, "NoteApp"), 1);
        ZD_CHECK_EQ(zd_rp_fs_within_app(out, "Note"), 0);
        /* Traversal, alternate data streams, backslashes, relative paths and
         * raw device access all fail closed and are counted. */
        ZD_CHECK_EQ(zd_rp_fs_map(&rp, ZD_RP_RUNTIME_ANDROID, "org.zeroos.calc",
                                 "/sdcard/../etc/passwd", out, sizeof(out)),
                    RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_fs_map(&rp, ZD_RP_RUNTIME_WINDOWS, "NoteApp",
                                 "/C/a.txt:stream", out, sizeof(out)),
                    RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_fs_map(&rp, ZD_RP_RUNTIME_WINDOWS, "NoteApp",
                                 "/C/a\\b", out, sizeof(out)), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_fs_map(&rp, ZD_RP_RUNTIME_ANDROID, "org.zeroos.calc",
                                 "relative/path", out, sizeof(out)), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_fs_map(&rp, ZD_RP_RUNTIME_ANDROID, "org.zeroos.calc",
                                 "/dev/block/sda", out, sizeof(out)), RP_EPERM);
        ZD_CHECK(rp.stats.fs_rejected >= 5U);
        ZD_CHECK(rp.stats.fs_mapped >= 3U);
        /* Output buffer too small -> -28, counted. */
        ZD_CHECK_EQ(zd_rp_fs_map(&rp, ZD_RP_RUNTIME_ANDROID, "org.zeroos.calc",
                                 "/sdcard/notes.txt", out, 32), RP_ENOSPC);
    }
}

static void test_rp_network_mapping(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_network_mapping";
    {
        uint32_t i;
        zd_rp_init(&rp);
        /* Only loopback mappings are accepted; LAN/host exposure is refused. */
        ZD_CHECK_EQ(zd_rp_net_map_register(&rp, ZD_RP_RUNTIME_ANDROID,
                                           "192.168.1.10", 8080, 8080),
                    RP_EPERM);
        ZD_CHECK_EQ(zd_rp_net_map_register(&rp, ZD_RP_RUNTIME_ANDROID,
                                           "0.0.0.0", 80, 80), RP_EPERM);
        ZD_CHECK_EQ(rp.stats.net_denied, 2U);
        ZD_CHECK_OK(zd_rp_net_map_register(&rp, ZD_RP_RUNTIME_ANDROID,
                                           "127.0.0.1", 8080, 18080));
        ZD_CHECK_EQ(rp.stats.net_mapped, 1U);
        /* A mapped loopback destination connects; anything else is denied. */
        ZD_CHECK_OK(zd_rp_net_connect(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                      "127.0.0.1", 8080));
        ZD_CHECK_EQ(zd_rp_net_connect(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                      "127.0.0.1", 8081), RP_EPERM);
        ZD_CHECK_EQ(zd_rp_net_connect(&rp, ZD_RP_RUNTIME_ANDROID, "calc",
                                      "10.0.0.5", 8080), RP_EPERM);
        ZD_CHECK_EQ(zd_rp_net_connect(&rp, ZD_RP_RUNTIME_WINDOWS, "app",
                                      "127.0.0.1", 8080), RP_EPERM);
        ZD_CHECK_EQ(rp.stats.net_denied, 5U);
        /* Re-mapping the same guest port updates the host port. */
        ZD_CHECK_OK(zd_rp_net_map_register(&rp, ZD_RP_RUNTIME_ANDROID,
                                           "127.0.0.1", 8080, 19090));
        /* Socket classes: loopback stream/datagram only, raw refused. */
        ZD_CHECK_OK(zd_rp_net_socket_class(ZD_RP_RUNTIME_ANDROID, 0));
        ZD_CHECK_OK(zd_rp_net_socket_class(ZD_RP_RUNTIME_ANDROID, 1));
        ZD_CHECK_EQ(zd_rp_net_socket_class(ZD_RP_RUNTIME_ANDROID, 2), RP_ENOSYS);
        ZD_CHECK_EQ(zd_rp_net_socket_class(ZD_RP_RUNTIME_WINDOWS, 5), RP_ENOSYS);
        ZD_CHECK_EQ(zd_rp_net_socket_class((enum zd_rp_runtime)9, 0), RP_EINVAL);
        /* Table is bounded. */
        for (i = 0; i < ZD_RP_NET_SLOTS + 2; ++i) {
            int rc = zd_rp_net_map_register(&rp, ZD_RP_RUNTIME_WINDOWS,
                                            "127.0.0.1", 2000 + i, 3000 + i);
            ZD_CHECK(rc == 0 || rc == RP_ENOSPC);
        }
        ZD_CHECK_EQ(zd_rp_net_map_register(&rp, ZD_RP_RUNTIME_WINDOWS,
                                           "127.0.0.1", 0, 1), RP_EINVAL);
    }
}

static void test_rp_update_compatibility(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_update_compatibility";
    {
        zd_rp_init(&rp);
        /* Declarations are validated against the host API range. */
        ZD_CHECK_OK(zd_rp_runtime_declare(&rp, ZD_RP_RUNTIME_ANDROID, "14.0",
                                          34, 30, 36));
        ZD_CHECK_EQ(zd_rp_runtime_declare(&rp, ZD_RP_RUNTIME_WINDOWS, "10.0",
                                          34, 20, 36), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_runtime_declare(&rp, ZD_RP_RUNTIME_WINDOWS, "10.0",
                                          34, 30, 40), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_runtime_declare(&rp, ZD_RP_RUNTIME_WINDOWS, "10.0",
                                          29, 30, 36), RP_EINVAL);
        /* Unified runtime: an app targeting <= api_level runs; above does not. */
        ZD_CHECK_EQ(zd_rp_app_compatible(&rp, ZD_RP_RUNTIME_ANDROID, 34), 1);
        ZD_CHECK_EQ(zd_rp_app_compatible(&rp, ZD_RP_RUNTIME_ANDROID, 30), 1);
        ZD_CHECK_EQ(zd_rp_app_compatible(&rp, ZD_RP_RUNTIME_ANDROID, 35), 0);
        ZD_CHECK_EQ(zd_rp_app_compatible(&rp, ZD_RP_RUNTIME_WINDOWS, 31), 0);
        /* Update inside the host range succeeds and is counted. */
        ZD_CHECK_OK(zd_rp_runtime_update(&rp, ZD_RP_RUNTIME_ANDROID, "14.1",
                                         35));
        ZD_CHECK_EQ(rp.stats.updates, 1U);
        ZD_CHECK_EQ(zd_rp_app_compatible(&rp, ZD_RP_RUNTIME_ANDROID, 35), 1);
        /* Out-of-range update is refused. */
        ZD_CHECK_EQ(zd_rp_runtime_update(&rp, ZD_RP_RUNTIME_ANDROID, "15.0",
                                         37), RP_ENOSYS);
        ZD_CHECK_EQ(zd_rp_runtime_update(&rp, ZD_RP_RUNTIME_ANDROID, "15.0",
                                         29), RP_ENOSYS);
        ZD_CHECK_EQ(rp.stats.update_rejected, 2U);
        /* An undelcared runtime cannot be updated. */
        ZD_CHECK_EQ(zd_rp_runtime_update(&rp, ZD_RP_RUNTIME_WINDOWS, "11",
                                         34), RP_EBUSY);
        /* An update that would drop a feature an app uses is refused. */
        ZD_CHECK_OK(zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_ANDROID, 34, 35,
                                     "camera", ZD_RP_COMPAT_SUPPORTED));
        ZD_CHECK_EQ(zd_rp_runtime_update(&rp, ZD_RP_RUNTIME_ANDROID, "13.0",
                                         33), RP_ENOSYS);
        ZD_CHECK(rp.stats.update_rejected >= 4U);
        ZD_CHECK_OK(zd_rp_runtime_update(&rp, ZD_RP_RUNTIME_ANDROID, "14.2",
                                         34));
        ZD_CHECK_EQ(rp.stats.updates, 2U);
    }
}

static void test_rp_compatibility_matrices(void) {
    static struct zd_rp rp;
    zd_test_current = "rp_compatibility_matrices";
    {
        const struct zd_rp_matrix_row *row;
        enum zd_rp_compat_status st = ZD_RP_COMPAT_UNSUPPORTED;
        zd_rp_init(&rp);
        ZD_CHECK_OK(zd_rp_runtime_declare(&rp, ZD_RP_RUNTIME_WINDOWS, "10.0",
                                          31, 30, 36));
        /* Rows are explicit: guest API x host API x feature. Generic rows
         * (no guest API, no feature, no host API, out-of-range host API)
         * are refused. */
        ZD_CHECK_EQ(zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_WINDOWS, 0, 31,
                                     "dinput", ZD_RP_COMPAT_SUPPORTED),
                    RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_WINDOWS, 31, 0,
                                     "dinput", ZD_RP_COMPAT_SUPPORTED),
                    RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_WINDOWS, 31, 31,
                                     "", ZD_RP_COMPAT_SUPPORTED), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_WINDOWS, 31, 45,
                                     "dinput", ZD_RP_COMPAT_SUPPORTED),
                    RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_WINDOWS, 31, 31,
                                     "dinput",
                                     (enum zd_rp_compat_status)9), RP_EINVAL);
        ZD_CHECK_OK(zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_WINDOWS, 31, 31,
                                     "dinput", ZD_RP_COMPAT_SUPPORTED));
        ZD_CHECK_OK(zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_WINDOWS, 30, 31,
                                     "winrt", ZD_RP_COMPAT_PARTIAL));
        ZD_CHECK_OK(zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_WINDOWS, 32, 31,
                                     "dcomp", ZD_RP_COMPAT_UNSUPPORTED));
        ZD_CHECK_EQ(zd_rp_matrix_row_count(&rp), 3U);
        /* Each row is stamped with the declared host version. */
        row = zd_rp_matrix_find(&rp, ZD_RP_RUNTIME_WINDOWS, 31, 31, "dinput");
        ZD_CHECK(row != 0);
        ZD_CHECK(strcmp(row->host_version, "10.0") == 0);
        ZD_CHECK_EQ(row->status, ZD_RP_COMPAT_SUPPORTED);
        /* Queries are exact; generic queries are refused. */
        ZD_CHECK_EQ(zd_rp_matrix_query(&rp, ZD_RP_RUNTIME_WINDOWS, 30, 31,
                                       "winrt", &st), 1);
        ZD_CHECK_EQ(st, ZD_RP_COMPAT_PARTIAL);
        ZD_CHECK_EQ(zd_rp_matrix_query(&rp, ZD_RP_RUNTIME_WINDOWS, 31, 31,
                                       "winrt", &st), 0);
        ZD_CHECK_EQ(zd_rp_matrix_query(&rp, ZD_RP_RUNTIME_WINDOWS, 0, 31,
                                       "winrt", &st), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_matrix_query(&rp, ZD_RP_RUNTIME_WINDOWS, 30, 31,
                                       "", &st), RP_EINVAL);
        ZD_CHECK_EQ(zd_rp_matrix_query(&rp, ZD_RP_RUNTIME_WINDOWS, 30, 31,
                                       "winrt", 0), RP_EINVAL);
        /* Re-adding an existing row updates its status instead of duplicating. */
        ZD_CHECK_OK(zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_WINDOWS, 30, 31,
                                     "winrt", ZD_RP_COMPAT_SUPPORTED));
        ZD_CHECK_EQ(zd_rp_matrix_row_count(&rp), 3U);
        ZD_CHECK_EQ(zd_rp_matrix_query(&rp, ZD_RP_RUNTIME_WINDOWS, 30, 31,
                                       "winrt", &st), 1);
        ZD_CHECK_EQ(st, ZD_RP_COMPAT_SUPPORTED);
        /* Table is bounded. */
        {
            uint32_t i;
            int rc = 0;
            for (i = 0; i < ZD_RP_MATRIX_SLOTS + 2 && rc == 0; ++i) {
                char feat[16];
                memset(feat, 0, sizeof(feat));
                feat[0] = 'f';
                feat[1] = (char)('a' + (i % 26));
                feat[2] = (char)('a' + ((i / 26) % 26));
                rc = zd_rp_matrix_add(&rp, ZD_RP_RUNTIME_ANDROID,
                                      20 + i, 34, feat,
                                      ZD_RP_COMPAT_SUPPORTED);
            }
            ZD_CHECK(rc == RP_ENOSPC || rc == 0);
            ZD_CHECK(zd_rp_matrix_row_count(&rp) <= ZD_RP_MATRIX_SLOTS);
        }
    }
}

void zd_test_runtime_policy_suite(void) {
    printf(" suite: runtime-operational-policy\n");
    ZD_RUN(test_rp_startup_cost);
    ZD_RUN(test_rp_dormancy);
    ZD_RUN(test_rp_process_isolation);
    ZD_RUN(test_rp_foreign_memory_permissions);
    ZD_RUN(test_rp_syscall_translation_boundary);
    ZD_RUN(test_rp_shutdown_cleanup);
    ZD_RUN(test_rp_per_app_limits);
    ZD_RUN(test_rp_graphics_cache);
    ZD_RUN(test_rp_filesystem_mapping);
    ZD_RUN(test_rp_network_mapping);
    ZD_RUN(test_rp_update_compatibility);
    ZD_RUN(test_rp_compatibility_matrices);
}
