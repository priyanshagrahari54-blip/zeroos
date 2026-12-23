/* WebGPU core (zwebgpu): adapter limits, buffer usage and mapping rules,
 * queue writes, copies, and the live-buffer cap. */

#include <zeroos/desktop/zwebgpu.h>
#include "test_harness.h"

static struct zwgpu_device g_dev;
static uint8_t g_store[4][64];
static struct zwgpu_buffer g_b[4];

static void setup(void) {
    struct zwgpu_adapter a;
    zwgpu_request_adapter(&a);
    zwgpu_device_init(&g_dev, &a);
}

static void test_adapter_limits(void) {
    struct zwgpu_adapter a;
    ZD_CHECK_ERR(zwgpu_request_adapter(NULL), ZD_EINVAL);
    ZD_CHECK_OK(zwgpu_request_adapter(&a));
    /* the CPU device is a fallback adapter with the WebGPU default limits */
    ZD_CHECK(a.fallback == 1);
    ZD_CHECK(a.limits.max_buffer_size == 256u * 1024u * 1024u);
    ZD_CHECK(a.limits.max_compute_workgroup_size_x == 256u && a.limits.max_compute_workgroup_size_z == 64u);
    ZD_CHECK(a.limits.max_storage_buffers_per_shader_stage == 8u && a.limits.max_bind_groups == 4u);
    ZD_CHECK_ERR(zwgpu_device_init(NULL, &a), ZD_EINVAL);
}

static void test_create_validation(void) {
    setup();
    /* size must be a positive multiple of 4, and fit the storage */
    ZD_CHECK_ERR(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 6, ZWGPU_USAGE_COPY_DST, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 0, ZWGPU_USAGE_COPY_DST, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 8, 0, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 8, 0x1000u, 0), ZD_EINVAL);
    /* MAP_READ and MAP_WRITE are exclusive, and MAP_READ takes only COPY_DST */
    ZD_CHECK_ERR(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 8,
                                     ZWGPU_USAGE_MAP_READ | ZWGPU_USAGE_MAP_WRITE, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 8,
                                     ZWGPU_USAGE_MAP_READ | ZWGPU_USAGE_STORAGE, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 8, ZWGPU_USAGE_MAP_READ, 1), ZD_EINVAL);
    ZD_CHECK_ERR(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 8, ZWGPU_USAGE_COPY_DST, 1), ZD_EINVAL);
    ZD_CHECK(g_dev.live_buffers == 0);
    /* a valid storage buffer is zero-filled */
    g_store[0][0] = 9;
    ZD_CHECK_OK(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 16, ZWGPU_USAGE_STORAGE | ZWGPU_USAGE_COPY_DST, 0));
    ZD_CHECK(g_store[0][0] == 0 && g_b[0].size == 16 && g_dev.live_buffers == 1);
}

static void test_write_and_copy(void) {
    static const uint8_t src[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t *m;
    setup();
    ZD_CHECK_OK(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 16, ZWGPU_USAGE_COPY_SRC | ZWGPU_USAGE_COPY_DST, 0));
    ZD_CHECK_OK(zwgpu_buffer_create(&g_dev, &g_b[1], g_store[1], 16, ZWGPU_USAGE_MAP_READ | ZWGPU_USAGE_COPY_DST, 0));
    /* writeBuffer: alignment and range */
    ZD_CHECK_ERR(zwgpu_queue_write(&g_dev, &g_b[0], 2, src, 4), ZD_EINVAL);
    ZD_CHECK_ERR(zwgpu_queue_write(&g_dev, &g_b[0], 8, src, 12), ZD_EOVERFLOW);
    ZD_CHECK_OK(zwgpu_queue_write(&g_dev, &g_b[0], 8, src, 8));
    ZD_CHECK(g_store[0][8] == 1 && g_store[0][15] == 8 && g_store[0][0] == 0);
    /* copy: COPY_SRC on the source, COPY_DST on the destination, not the same buffer */
    ZD_CHECK_OK(zwgpu_buffer_copy(&g_dev, &g_b[0], 8, &g_b[1], 0, 8));
    ZD_CHECK(g_store[1][0] == 1 && g_store[1][7] == 8);
    ZD_CHECK_ERR(zwgpu_buffer_copy(&g_dev, &g_b[1], 0, &g_b[0], 0, 4), ZD_EPERM);
    ZD_CHECK_ERR(zwgpu_buffer_copy(&g_dev, &g_b[0], 0, &g_b[0], 8, 4), ZD_EINVAL);
    ZD_CHECK_ERR(zwgpu_buffer_copy(&g_dev, &g_b[0], 12, &g_b[1], 0, 8), ZD_EOVERFLOW);
    /* MAP_READ: map it, then the queue refuses it until unmapped */
    ZD_CHECK_ERR(zwgpu_buffer_map(&g_b[1], ZWGPU_USAGE_MAP_WRITE, &m), ZD_EPERM);
    ZD_CHECK_OK(zwgpu_buffer_map(&g_b[1], ZWGPU_USAGE_MAP_READ, &m));
    ZD_CHECK(m == g_store[1] && m[0] == 1);
    ZD_CHECK_ERR(zwgpu_buffer_map(&g_b[1], ZWGPU_USAGE_MAP_READ, &m), ZD_ESTATE);
    ZD_CHECK_ERR(zwgpu_queue_write(&g_dev, &g_b[1], 0, src, 8), ZD_ESTATE);
    ZD_CHECK_OK(zwgpu_buffer_unmap(&g_b[1]));
    ZD_CHECK_ERR(zwgpu_buffer_unmap(&g_b[1]), ZD_ESTATE);
    /* a write to a buffer without COPY_DST is refused */
    ZD_CHECK_OK(zwgpu_buffer_create(&g_dev, &g_b[2], g_store[2], 8, ZWGPU_USAGE_COPY_SRC, 0));
    ZD_CHECK_ERR(zwgpu_queue_write(&g_dev, &g_b[2], 0, src, 4), ZD_EPERM);
}

static void test_map_and_destroy(void) {
    uint8_t *m;
    setup();
    /* mapped at creation: writable, then unmapped; a MAP_WRITE buffer can be mapped again */
    ZD_CHECK_OK(zwgpu_buffer_create(&g_dev, &g_b[0], g_store[0], 8, ZWGPU_USAGE_MAP_WRITE | ZWGPU_USAGE_COPY_SRC | ZWGPU_USAGE_COPY_DST, 1));
    ZD_CHECK(g_b[0].map_state == ZWGPU_MAPPED);
    ZD_CHECK_ERR(zwgpu_queue_write(&g_dev, &g_b[0], 0, g_store[1], 4), ZD_ESTATE);
    ZD_CHECK_OK(zwgpu_buffer_unmap(&g_b[0]));
    ZD_CHECK_OK(zwgpu_buffer_map(&g_b[0], ZWGPU_USAGE_MAP_WRITE, &m));
    ZD_CHECK_OK(zwgpu_buffer_unmap(&g_b[0]));
    /* destroy frees the slot and refuses further use */
    ZD_CHECK_OK(zwgpu_buffer_destroy(&g_dev, &g_b[0]));
    ZD_CHECK(g_dev.live_buffers == 0);
    ZD_CHECK_ERR(zwgpu_buffer_destroy(&g_dev, &g_b[0]), ZD_ESTATE);
    ZD_CHECK_ERR(zwgpu_buffer_map(&g_b[0], ZWGPU_USAGE_MAP_WRITE, &m), ZD_ESTATE);
}

static void test_live_buffer_cap(void) {
    static uint8_t tiny[ZWGPU_MAX_BUFFERS + 1][4];
    static struct zwgpu_buffer bufs[ZWGPU_MAX_BUFFERS + 1];
    uint32_t i;
    setup();
    for (i = 0; i < ZWGPU_MAX_BUFFERS; ++i)
        ZD_CHECK_OK(zwgpu_buffer_create(&g_dev, &bufs[i], tiny[i], 4, ZWGPU_USAGE_COPY_DST, 0));
    ZD_CHECK(g_dev.live_buffers == ZWGPU_MAX_BUFFERS);
    ZD_CHECK_ERR(zwgpu_buffer_create(&g_dev, &bufs[ZWGPU_MAX_BUFFERS], tiny[ZWGPU_MAX_BUFFERS], 4,
                                     ZWGPU_USAGE_COPY_DST, 0), ZD_ENOSPC);
    ZD_CHECK_OK(zwgpu_buffer_destroy(&g_dev, &bufs[3]));
    ZD_CHECK_OK(zwgpu_buffer_create(&g_dev, &bufs[ZWGPU_MAX_BUFFERS], tiny[ZWGPU_MAX_BUFFERS], 4,
                                    ZWGPU_USAGE_COPY_DST, 0));
}

void zd_test_zwebgpu_suite(void) {
    ZD_RUN(test_adapter_limits);
    ZD_RUN(test_create_validation);
    ZD_RUN(test_write_and_copy);
    ZD_RUN(test_map_and_destroy);
    ZD_RUN(test_live_buffer_cap);
}
