/* GPU command record and replay (zgpu_proc): record format, deferred replay,
 * fences, dispatch through a recorded WGSL program, batch failure, capacity. */

#include <zeroos/desktop/zgpu_proc.h>
#include "test_harness.h"

static struct zgpu_proc g_p;
static uint8_t g_a[64], g_b[64];

static void put_u32(uint8_t *d, uint32_t k, uint32_t v) {
    d[k * 4] = (uint8_t)v;
    d[k * 4 + 1] = (uint8_t)(v >> 8);
    d[k * 4 + 2] = (uint8_t)(v >> 16);
    d[k * 4 + 3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *d, uint32_t k) {
    return (uint32_t)d[k * 4] | ((uint32_t)d[k * 4 + 1] << 8) | ((uint32_t)d[k * 4 + 2] << 16) |
           ((uint32_t)d[k * 4 + 3] << 24);
}

static void test_codec(void) {
    struct zgpu_op o, back;
    uint8_t rec[ZGPU_REC_SIZE];
    uint32_t i, h;
    zd_memset(&o, 0, sizeof(o));
    o.op = ZGPU_OP_COPY;
    o.w[0] = 0x101;
    o.w[1] = 4;
    o.w[2] = 0x202;
    o.w[3] = 8;
    o.w[4] = 16;
    ZD_CHECK_OK(zgpu_rec_encode(rec, 7, &o));
    ZD_CHECK(rec[0] == 'Z' && rec[1] == 'G' && rec[2] == 'P' && rec[3] == '1');
    ZD_CHECK_OK(zgpu_rec_decode(rec, 7, &back));
    ZD_CHECK(back.op == ZGPU_OP_COPY && back.seq == 7 && back.w[0] == 0x101 && back.w[4] == 16);
    /* the wrong expected seq is refused */
    ZD_CHECK_ERR(zgpu_rec_decode(rec, 8, &back), ZD_EINVAL);
    /* a flipped byte breaks the checksum */
    rec[20] ^= 0x01;
    ZD_CHECK_ERR(zgpu_rec_decode(rec, 7, &back), ZD_EINVAL);
    rec[20] ^= 0x01;
    /* a bad magic or version is refused */
    rec[0] = 'X';
    ZD_CHECK_ERR(zgpu_rec_decode(rec, 7, &back), ZD_EINVAL);
    rec[0] = 'Z';
    /* an unknown op cannot be encoded, and a nonzero unused word cannot either */
    o.op = 99;
    ZD_CHECK_ERR(zgpu_rec_encode(rec, 1, &o), ZD_EINVAL);
    zd_memset(&o, 0, sizeof(o));
    o.op = ZGPU_OP_DESTROY;
    o.w[0] = 3;
    o.w[1] = 1;
    ZD_CHECK_ERR(zgpu_rec_encode(rec, 1, &o), ZD_EINVAL);
    o.w[1] = 0;
    ZD_CHECK_OK(zgpu_rec_encode(rec, 1, &o));
    /* a DESTROY record with a nonzero unused word is refused even when its
     * checksum is recomputed to match */
    ZD_CHECK_OK(zgpu_rec_encode(rec, 1, &o));
    rec[16] = 1;
    h = 2166136261u;
    for (i = 0; i < 60; ++i) {
        h ^= rec[i];
        h *= 16777619u;
    }
    put_u32(rec, 15, h);
    ZD_CHECK_ERR(zgpu_rec_decode(rec, 1, &back), ZD_EINVAL);
}

static void test_defer_and_fence(void) {
    uint32_t a, b, fv, i;
    uint8_t *pa, *pb;
    static uint8_t pat[16];
    ZD_CHECK_OK(zgpu_proc_init(&g_p));
    ZD_CHECK_OK(zgpu_proc_buffer_create(&g_p, g_a, 16, ZWGPU_USAGE_COPY_DST | ZWGPU_USAGE_COPY_SRC, &a));
    ZD_CHECK_OK(zgpu_proc_buffer_create(&g_p, g_b, 16, ZWGPU_USAGE_COPY_DST | ZWGPU_USAGE_MAP_READ, &b));
    for (i = 0; i < 4; ++i)
        put_u32(pat, i, 0x11110000u + i);
    ZD_CHECK_OK(zgpu_proc_write(&g_p, a, 0, pat, 16));
    ZD_CHECK_OK(zgpu_proc_copy(&g_p, a, 0, b, 0, 16));
    ZD_CHECK_OK(zgpu_proc_fence(&g_p, &fv));
    /* nothing has run yet: the buffer is still zero and reads refuse */
    ZD_CHECK(zgpu_proc_fence_status(&g_p, fv) == ZGPU_FENCE_PENDING);
    ZD_CHECK_ERR(zgpu_proc_buffer_data(&g_p, b, &pb), ZD_ESTATE);
    ZD_CHECK_OK(zgpu_proc_submit(&g_p));
    ZD_CHECK(zgpu_proc_fence_status(&g_p, fv) == ZGPU_FENCE_DONE);
    ZD_CHECK_OK(zgpu_proc_buffer_data(&g_p, b, &pb));
    ZD_CHECK(get_u32(pb, 2) == 0x11110002u);
    ZD_CHECK_OK(zgpu_proc_fence_wait(&g_p, fv));
    /* a fence that was never inserted is an error */
    ZD_CHECK_ERR(zgpu_proc_fence_status(&g_p, fv + 5), ZD_EINVAL);
    ZD_CHECK_OK(zgpu_proc_buffer_data(&g_p, a, &pa));
    ZD_CHECK(get_u32(pa, 3) == 0x11110003u);
}

static void test_fence_waits_submit(void) {
    uint32_t a, fv;
    uint8_t *pa, src[8];
    ZD_CHECK_OK(zgpu_proc_init(&g_p));
    ZD_CHECK_OK(zgpu_proc_buffer_create(&g_p, g_a, 8, ZWGPU_USAGE_COPY_DST, &a));
    put_u32(src, 0, 9);
    put_u32(src, 1, 8);
    ZD_CHECK_OK(zgpu_proc_write(&g_p, a, 0, src, 8));
    ZD_CHECK_OK(zgpu_proc_fence(&g_p, &fv));
    /* waiting on a pending fence replays the batch */
    ZD_CHECK_OK(zgpu_proc_fence_wait(&g_p, fv));
    ZD_CHECK_OK(zgpu_proc_buffer_data(&g_p, a, &pa));
    ZD_CHECK(get_u32(pa, 0) == 9 && get_u32(pa, 1) == 8);
}

static const char g_double[] =
    "@group(0) @binding(0) var<storage, read_write> a: array<u32>;\n"
    "@compute @workgroup_size(4)\n"
    "fn main(@builtin(global_invocation_id) id: vec3<u32>) {\n"
    "    a[id.x] = a[id.x] * 2u + 1u;\n"
    "}\n";

static const char g_pair[] =
    "@group(0) @binding(0) var<storage, read> x: array<u32>;\n"
    "@group(0) @binding(1) var<storage, read_write> y: array<u32>;\n"
    "@compute @workgroup_size(1)\n"
    "fn main(@builtin(global_invocation_id) id: vec3<u32>) {\n"
    "    y[id.x] = x[id.x] + 1u;\n"
    "}\n";

static void test_dispatch(void) {
    struct zwgpu_wgsl_error e;
    uint32_t a, prog, fv, i, bufs[2];
    uint8_t *pa, init[32];
    ZD_CHECK_OK(zgpu_proc_init(&g_p));
    ZD_CHECK_OK(zgpu_proc_buffer_create(&g_p, g_a, 32, ZWGPU_USAGE_STORAGE | ZWGPU_USAGE_COPY_DST, &a));
    ZD_CHECK_OK(zgpu_proc_program_create(&g_p, g_double, zd_str_length(g_double), &prog, &e));
    for (i = 0; i < 8; ++i)
        put_u32(init, i, i + 10);
    ZD_CHECK_OK(zgpu_proc_write(&g_p, a, 0, init, 32));
    bufs[0] = a;
    ZD_CHECK_OK(zgpu_proc_dispatch(&g_p, prog, 2, 1, 1, bufs, 1));
    ZD_CHECK_OK(zgpu_proc_fence(&g_p, &fv));
    ZD_CHECK_OK(zgpu_proc_submit(&g_p));
    ZD_CHECK(zgpu_proc_fence_status(&g_p, fv) == ZGPU_FENCE_DONE);
    ZD_CHECK_OK(zgpu_proc_buffer_data(&g_p, a, &pa));
    for (i = 0; i < 8; ++i)
        ZD_CHECK(get_u32(pa, i) == 2 * (i + 10) + 1);
    /* a dispatch needs one handle per binding, and a valid one */
    ZD_CHECK_ERR(zgpu_proc_dispatch(&g_p, prog, 1, 1, 1, bufs, 0), ZD_EINVAL);
    bufs[0] = 0;
    ZD_CHECK_ERR(zgpu_proc_dispatch(&g_p, prog, 1, 1, 1, bufs, 1), ZD_EINVAL);
}

static void test_alias_and_abort(void) {
    struct zwgpu_wgsl_error e;
    uint32_t a, b, pair, f1, f2, bufs[2], fv;
    uint8_t *pa, init[8];
    ZD_CHECK_OK(zgpu_proc_init(&g_p));
    ZD_CHECK_OK(zgpu_proc_buffer_create(&g_p, g_a, 8, ZWGPU_USAGE_STORAGE | ZWGPU_USAGE_COPY_DST, &a));
    ZD_CHECK_OK(zgpu_proc_buffer_create(&g_p, g_b, 8, ZWGPU_USAGE_STORAGE | ZWGPU_USAGE_COPY_DST, &b));
    ZD_CHECK_OK(zgpu_proc_program_create(&g_p, g_pair, zd_str_length(g_pair), &pair, &e));
    put_u32(init, 0, 5);
    put_u32(init, 1, 6);
    ZD_CHECK_OK(zgpu_proc_write(&g_p, a, 0, init, 8));
    /* read-only x and read-write y on the same buffer: the write aliases a read, so it is refused at replay */
    bufs[0] = a;
    bufs[1] = a;
    ZD_CHECK_OK(zgpu_proc_dispatch(&g_p, pair, 1, 1, 1, bufs, 2));
    ZD_CHECK_OK(zgpu_proc_fence(&g_p, &f1));
    /* a later write to b, and a fence after it, are discarded with the batch */
    ZD_CHECK_OK(zgpu_proc_write(&g_p, b, 0, init, 8));
    ZD_CHECK_OK(zgpu_proc_fence(&g_p, &f2));
    ZD_CHECK_ERR(zgpu_proc_submit(&g_p), ZD_EINVAL);
    /* record 1 is the WRITE to a, record 2 the dispatch that fails */
    ZD_CHECK(g_p.last_error == -ZD_EINVAL && g_p.last_seq == 2);
    ZD_CHECK(zgpu_proc_fence_status(&g_p, f1) == ZGPU_FENCE_FAILED);
    ZD_CHECK(zgpu_proc_fence_status(&g_p, f2) == ZGPU_FENCE_FAILED);
    ZD_CHECK_ERR(zgpu_proc_fence_wait(&g_p, f2), ZD_ESTATE);
    /* the discarded write did not run: b is still zero */
    ZD_CHECK_OK(zgpu_proc_buffer_data(&g_p, b, &pa));
    ZD_CHECK(get_u32(pa, 0) == 0);
    /* a new batch after the failure works */
    ZD_CHECK_OK(zgpu_proc_write(&g_p, b, 0, init, 8));
    ZD_CHECK_OK(zgpu_proc_fence(&g_p, &fv));
    ZD_CHECK_OK(zgpu_proc_fence_wait(&g_p, fv));
    ZD_CHECK_OK(zgpu_proc_buffer_data(&g_p, b, &pa));
    ZD_CHECK(get_u32(pa, 0) == 5);
}

static void test_destroy_and_handles(void) {
    uint32_t a, a2, fv;
    uint8_t *pa, init[4];
    ZD_CHECK_OK(zgpu_proc_init(&g_p));
    ZD_CHECK_OK(zgpu_proc_buffer_create(&g_p, g_a, 4, ZWGPU_USAGE_COPY_DST, &a));
    put_u32(init, 0, 42);
    ZD_CHECK_OK(zgpu_proc_write(&g_p, a, 0, init, 4));
    /* a destroy is recorded: later records cannot use the handle */
    ZD_CHECK_OK(zgpu_proc_destroy(&g_p, a));
    ZD_CHECK_ERR(zgpu_proc_write(&g_p, a, 0, init, 4), ZD_EINVAL);
    ZD_CHECK_ERR(zgpu_proc_destroy(&g_p, a), ZD_EINVAL);
    ZD_CHECK_OK(zgpu_proc_fence(&g_p, &fv));
    ZD_CHECK_OK(zgpu_proc_fence_wait(&g_p, fv));
    /* the slot is free again, the new handle differs, and the old one is dead */
    ZD_CHECK_OK(zgpu_proc_buffer_create(&g_p, g_b, 4, ZWGPU_USAGE_COPY_DST, &a2));
    ZD_CHECK(a2 != a);
    ZD_CHECK_ERR(zgpu_proc_buffer_data(&g_p, a, &pa), ZD_EINVAL);
    ZD_CHECK_OK(zgpu_proc_buffer_data(&g_p, a2, &pa));
    ZD_CHECK(get_u32(pa, 0) == 0);
    /* handle 0 never names a buffer */
    ZD_CHECK_ERR(zgpu_proc_write(&g_p, 0, 0, init, 4), ZD_EINVAL);
}

static void test_capacity(void) {
    uint32_t a, fv, i, first_fence;
    uint8_t one[4];
    static uint8_t store[4];
    ZD_CHECK_OK(zgpu_proc_init(&g_p));
    ZD_CHECK_OK(zgpu_proc_buffer_create(&g_p, store, 4, ZWGPU_USAGE_COPY_DST, &a));
    put_u32(one, 0, 1);
    /* the log holds ZGPU_MAX_RECS records */
    for (i = 0; i < ZGPU_MAX_RECS; ++i)
        ZD_CHECK_OK(zgpu_proc_write(&g_p, a, 0, one, 4));
    ZD_CHECK_ERR(zgpu_proc_write(&g_p, a, 0, one, 4), ZD_ENOSPC);
    ZD_CHECK_OK(zgpu_proc_submit(&g_p));
    ZD_CHECK_OK(zgpu_proc_write(&g_p, a, 0, one, 4));
    ZD_CHECK_OK(zgpu_proc_submit(&g_p));
    /* a bad offset or length is refused */
    ZD_CHECK_ERR(zgpu_proc_write(&g_p, a, 2, one, 4), ZD_EINVAL);
    ZD_CHECK_ERR(zgpu_proc_write(&g_p, a, 0, one, 3), ZD_EINVAL);
    /* at most ZGPU_FENCE_RING fences may be outstanding at once */
    first_fence = 0;
    for (i = 0; i < ZGPU_FENCE_RING; ++i) {
        ZD_CHECK_OK(zgpu_proc_fence(&g_p, &fv));
        if (i == 0)
            first_fence = fv;
    }
    ZD_CHECK_ERR(zgpu_proc_fence(&g_p, &fv), ZD_ENOSPC);
    ZD_CHECK_OK(zgpu_proc_submit(&g_p));
    ZD_CHECK(zgpu_proc_fence_status(&g_p, first_fence) == ZGPU_FENCE_DONE);
    /* after the ring turns over, the first fence is retired */
    for (i = 0; i < ZGPU_FENCE_RING; ++i)
        ZD_CHECK_OK(zgpu_proc_fence(&g_p, &fv));
    ZD_CHECK_OK(zgpu_proc_submit(&g_p));
    ZD_CHECK_ERR(zgpu_proc_fence_status(&g_p, first_fence), ZD_EOVERFLOW);
}

void zd_test_zgpu_proc_suite(void) {
    ZD_RUN(test_codec);
    ZD_RUN(test_defer_and_fence);
    ZD_RUN(test_fence_waits_submit);
    ZD_RUN(test_dispatch);
    ZD_RUN(test_alias_and_abort);
    ZD_RUN(test_destroy_and_handles);
    ZD_RUN(test_capacity);
}
