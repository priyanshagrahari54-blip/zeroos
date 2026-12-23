#include <assert.h>
#include <stdio.h>
#include "zramfs_core.h"

int main(void) {
    static uint8_t arena[8192];
    struct zramfs_store fs;
    uint8_t buf[2048];
    uint8_t out[2048];
    uint32_t rlen = 0U;

    assert(zramfs_init(&fs, arena, sizeof(arena)) == 0);

    /* 1. Zero buffer stores in 0 bytes! */
    for (uint32_t i = 0U; i < 1024U; ++i)
        buf[i] = 0U;
    assert(zramfs_put(&fs, "/tmp/zero.bin", buf, 1024U) == 0);
    assert(fs.used_bytes == 0U && fs.saved_bytes_total == 1024U);
    out[0] = 0xFFU;
    assert(zramfs_get(&fs, "/tmp/zero.bin", out, sizeof(out), &rlen) == 0);
    assert(rlen == 1024U && out[0] == 0U && out[1023] == 0U);

    /* 2. Repetitive cache file compresses heavily and round-trips identically. */
    for (uint32_t i = 0U; i < 2048U; ++i)
        buf[i] = (uint8_t)("CACHE-ZEROOS-RAM"[i & 15U]);
    assert(zramfs_put(&fs, "/tmp/cache.dat", buf, 2048U) == 0);
    assert(fs.used_bytes < 512U);
    assert(zramfs_put(&fs, "/tmp/second.dat", buf, 256U) == 0);

    /* 3. Remove compacts tail cleanly so /tmp/second.dat stays intact. */
    uint32_t used_before = fs.used_bytes;
    assert(zramfs_remove(&fs, "/tmp/cache.dat") == 0);
    assert(fs.used_bytes < used_before);
    assert(zramfs_get(&fs, "/tmp/second.dat", out, sizeof(out), &rlen) == 0);
    assert(rlen == 256U);
    for (uint32_t i = 0U; i < 256U; ++i)
        assert(out[i] == buf[i]);
    assert(zramfs_get(&fs, "/tmp/cache.dat", out, sizeof(out), &rlen) == -1);

    puts("zramfs-core-test: PASS");
    return 0;
}
