/* zwebgpu/zgpu_proc/zgpu_ipc tests — rings, TLV dispatch, kernels, and the
 * bogus-offset negative battery (handles + offsets only, never raw ptrs). */

#include "test_harness.h"
#include <zeroos/desktop/zwebgpu.h>

static struct zwebgpu G;

static void gpu_ring_basic(void) {
    static struct zgpu_ipc ipc;
    struct zgpu_chan *c;
    uint32_t type = 0, len = 0;
    const void *val = NULL;
    uint8_t buf[64];
    uint32_t i;
    zgpu_ipc_reset(&ipc);
    ZD_CHECK(zgpu_chan_open(&ipc) == 0);
    c = zgpu_chan_get(&ipc, 0);
    ZD_CHECK(c != NULL);
    ZD_CHECK_ERR(zgpu_ring_peek(&c->cmd, &type, &val, &len), ZD_ENOENT);
    for (i = 0; i < 64; ++i)
        buf[i] = (uint8_t)i;
    ZD_CHECK_OK(zgpu_ring_push(&c->cmd, 7, buf, 16));
    ZD_CHECK_OK(zgpu_ring_push(&c->cmd, 8, NULL, 0));
    ZD_CHECK_OK(zgpu_ring_push(&c->cmd, 9, buf, 64));
    ZD_CHECK(zgpu_ring_pending(&c->cmd) == 8 + 16 + 8 + 8 + 64);
    ZD_CHECK_OK(zgpu_ring_peek(&c->cmd, &type, &val, &len));
    ZD_CHECK(type == 7 && len == 16 &&
             ((const uint8_t *)val)[15] == 15);
    ZD_CHECK_OK(zgpu_ring_commit(&c->cmd));
    ZD_CHECK_OK(zgpu_ring_peek(&c->cmd, &type, &val, &len));
    ZD_CHECK(type == 8 && len == 0 && val == NULL);
    ZD_CHECK_OK(zgpu_ring_commit(&c->cmd));
    ZD_CHECK_OK(zgpu_ring_peek(&c->cmd, &type, &val, &len));
    ZD_CHECK(type == 9 && len == 64 &&
             ((const uint8_t *)val)[63] == 63);
    ZD_CHECK_OK(zgpu_ring_commit(&c->cmd));
    ZD_CHECK_ERR(zgpu_ring_peek(&c->cmd, &type, &val, &len), ZD_ENOENT);
    /* wrap-around: keep pushing until the cursor passes the ring end */
    for (i = 0; i < 5000; ++i) {
        buf[0] = (uint8_t)i;
        if (zgpu_ring_push(&c->cmd, 1, buf, 4) != 0)
            break;
        if (zgpu_ring_peek(&c->cmd, &type, &val, &len) != 0) {
            ZD_CHECK(0);
            break;
        }
        ZD_CHECK(type == 1 && ((const uint8_t *)val)[0] == (uint8_t)i);
        ZD_CHECK_OK(zgpu_ring_commit(&c->cmd));
    }
    ZD_CHECK(i > 1000); /* wrapped many times */
}

static void gpu_ring_neg(void) {
    static struct zgpu_ipc ipc;
    struct zgpu_chan *c;
    uint32_t type = 0, len = 0;
    const void *val = NULL;
    uint8_t buf[16];
    zgpu_ipc_reset(&ipc);
    zgpu_chan_open(&ipc);
    c = zgpu_chan_get(&ipc, 0);
    /* oversize payload */
    ZD_CHECK_ERR(zgpu_ring_push(&c->cmd, 1, buf, ZGPU_TLV_MAX + 1),
                 ZD_EINVAL);
    /* fill the ring: ENOSPC */
    {
        uint32_t n = 0;
        while (zgpu_ring_push(&c->cmd, 1, buf, 16) == 0)
            ++n;
        ZD_CHECK(n > 100);
    }
    ZD_CHECK_ERR(zgpu_ring_push(&c->cmd, 1, buf, 16), ZD_ENOSPC);
    /* drain everything */
    while (zgpu_ring_peek(&c->cmd, &type, &val, &len) == 0)
        zgpu_ring_commit(&c->cmd);
    /* truncated header: 3 stray bytes then a valid TLV */
    {
        struct zgpu_ring *r = &c->cmd;
        r->data[0] = 0xaa;
        r->data[1] = 0xbb;
        r->data[2] = 0xcc;
        r->head = 3;
        r->tail = 0;
        ZD_CHECK_ERR(zgpu_ring_peek(r, &type, &val, &len), ZD_EINVAL);
    }
    /* declared length overruns the stream */
    {
        struct zgpu_ring *r = &c->cmd;
        r->data[0] = 1;
        r->data[4] = 100; /* len 100, only 8+2 bytes present */
        r->data[8] = 1;
        r->data[9] = 2;
        r->head = 10;
        r->tail = 0;
        ZD_CHECK_ERR(zgpu_ring_peek(r, &type, &val, &len), ZD_EINVAL);
        ZD_CHECK_ERR(zgpu_ring_commit(r), ZD_EINVAL);
    }
}

static void gpu_queue_flow(void) {
    uint8_t data[64], out[64];
    int b1, b2, i, n;
    ZD_CHECK_OK(zwebgpu_init(&G));
    b1 = zwebgpu_create_buffer(&G, 64);
    b2 = zwebgpu_create_buffer(&G, 64);
    ZD_CHECK(b1 == 1 && b2 == 2);
    for (i = 0; i < 64; ++i)
        data[i] = (uint8_t)(i + 1);
    ZD_CHECK_OK(zwebgpu_queue_write_buffer(&G, (uint32_t)b1, 0, data, 64));
    ZD_CHECK_OK(zwebgpu_queue_copy(&G, (uint32_t)b1, 8, (uint32_t)b2, 16, 32));
    ZD_CHECK_OK(zwebgpu_queue_clear(&G, (uint32_t)b2, 0, 8, 0x7f));
    ZD_CHECK_OK(zwebgpu_queue_fence(&G, 0x1122334455667788ull));
    n = zwebgpu_submit(&G);
    ZD_CHECK(n == 4);
    ZD_CHECK_OK(zwebgpu_buffer_read(&G, b2, 0, out, 64));
    ZD_CHECK(out[0] == 0x7f && out[7] == 0x7f);
    ZD_CHECK(out[8] == 0);
    ZD_CHECK(out[16] == data[8] && out[47] == data[39]);
    ZD_CHECK(out[48] == 0);
    ZD_CHECK(G.dev.fence == 0x1122334455667788ull);
    ZD_CHECK(G.dev.err_code == 0);
}

static void gpu_kernels(void) {
    uint8_t out[64];
    uint32_t words[8];
    int b, i;
    ZD_CHECK_OK(zwebgpu_init(&G));
    b = zwebgpu_create_buffer(&G, 64);
    /* FILL: 8 words -> word[i] = i */
    ZD_CHECK_OK(zwebgpu_queue_dispatch(&G, ZGPU_K_FILL, 8,
                                       (uint32_t)b, 0));
    ZD_CHECK(zwebgpu_submit(&G) == 1);
    ZD_CHECK_OK(zwebgpu_buffer_read(&G, b, 0, words, 32));
    for (i = 0; i < 8; ++i)
        ZD_CHECK(words[i] == (uint32_t)i);
    /* XOR-fold: 1^2^3^4 = 4 */
    for (i = 0; i < 4; ++i)
        words[i] = (uint32_t)(i + 1);
    ZD_CHECK_OK(zwebgpu_buffer_write(&G, b, 0, words, 16));
    ZD_CHECK_OK(zwebgpu_queue_dispatch(&G, ZGPU_K_XOR, 4,
                                       (uint32_t)b, 0));
    ZD_CHECK(zwebgpu_submit(&G) == 1);
    ZD_CHECK_OK(zwebgpu_buffer_read(&G, b, 0, out, 4));
    ZD_CHECK(out[0] == 4 && out[1] == 0 && out[2] == 0 && out[3] == 0);
    /* DOT: (1,2,3).(4,5,6) = 4+10+18 = 32 */
    words[0] = 1;
    words[1] = 2;
    words[2] = 3;
    words[3] = 4;
    words[4] = 5;
    words[5] = 6;
    ZD_CHECK_OK(zwebgpu_buffer_write(&G, b, 0, words, 24));
    ZD_CHECK_OK(zwebgpu_queue_dispatch(&G, ZGPU_K_DOT, 6,
                                       (uint32_t)b, 0));
    ZD_CHECK(zwebgpu_submit(&G) == 1);
    ZD_CHECK_OK(zwebgpu_buffer_read(&G, b, 0, out, 4));
    ZD_CHECK(out[0] == 32 && out[1] == 0);
}

/* the bogus-offset battery: handles+offsets only; nothing out of bounds
 * may ever be touched, and the device keeps serving after the error */
static void gpu_bogus_offsets(void) {
    uint8_t pat[256], out[256];
    int b, i, r;
    for (i = 0; i < 256; ++i)
        pat[i] = 0xa5;
    ZD_CHECK_OK(zwebgpu_init(&G));
    b = zwebgpu_create_buffer(&G, 256);
    ZD_CHECK_OK(zwebgpu_buffer_write(&G, b, 0, pat, 256));

    /* WRITE with offset past the end */
    ZD_CHECK_OK(zwebgpu_queue_write_buffer(&G, (uint32_t)b, ZGPU_BUF_BYTES,
                                           pat, 4));
    r = zwebgpu_submit(&G);
    ZD_CHECK(r < 0);
    ZD_CHECK(G.dev.err_code != 0 && G.dev.err_cmd == ZGPU_CMD_WRITE);

    /* offset + size overflow */
    ZD_CHECK_OK(zwebgpu_queue_write_buffer(&G, (uint32_t)b,
                                           ZGPU_BUF_BYTES - 2, pat, 4));
    ZD_CHECK(zwebgpu_submit(&G) < 0);

    /* bogus handles: 0, 65, uncreated */
    ZD_CHECK_OK(zwebgpu_queue_write_buffer(&G, 0, 0, pat, 4));
    ZD_CHECK(zwebgpu_submit(&G) < 0);
    ZD_CHECK_OK(zwebgpu_queue_write_buffer(&G, ZGPU_BUF_COUNT + 1, 0, pat, 4));
    ZD_CHECK(zwebgpu_submit(&G) < 0);
    ZD_CHECK_OK(zwebgpu_queue_copy(&G, 5, 0, (uint32_t)b, 0, 4));
    ZD_CHECK(zwebgpu_submit(&G) < 0);

    /* CLEAR bogus offset */
    ZD_CHECK_OK(zwebgpu_queue_clear(&G, (uint32_t)b, ZGPU_BUF_BYTES, 4, 1));
    ZD_CHECK(zwebgpu_submit(&G) < 0);

    /* DISPATCH: u32 overflow in count, kernel range, offset bounds */
    ZD_CHECK_OK(zwebgpu_queue_dispatch(&G, ZGPU_K_FILL, 0x40000000u,
                                       (uint32_t)b, 0));
    ZD_CHECK(zwebgpu_submit(&G) < 0);
    ZD_CHECK_OK(zwebgpu_queue_dispatch(&G, 99, 4, (uint32_t)b, 0));
    ZD_CHECK(zwebgpu_submit(&G) < 0);
    ZD_CHECK_OK(zwebgpu_queue_dispatch(&G, ZGPU_K_FILL, 65,
                                       (uint32_t)b, 4));
    ZD_CHECK(zwebgpu_submit(&G) < 0);

    /* the buffer was never touched by any of the bogus commands */
    ZD_CHECK_OK(zwebgpu_buffer_read(&G, b, 0, out, 256));
    {
        int same = 1;
        for (i = 0; i < 256; ++i)
            if (out[i] != 0xa5)
                same = 0;
        ZD_CHECK(same);
    }
    /* and the device still executes a good command afterwards */
    ZD_CHECK_OK(zwebgpu_queue_clear(&G, (uint32_t)b, 0, 4, 0x11));
    ZD_CHECK(zwebgpu_submit(&G) == 1);
    ZD_CHECK_OK(zwebgpu_buffer_read(&G, b, 0, out, 4));
    ZD_CHECK(out[0] == 0x11);
}

static void gpu_malformed(void) {
    struct zgpu_chan *c;
    uint8_t payload[8];
    int b, i;
    ZD_CHECK_OK(zwebgpu_init(&G));
    b = zwebgpu_create_buffer(&G, 16);
    c = zgpu_chan_get(&G.ipc, G.chan);
    /* unknown command type */
    ZD_CHECK_OK(zgpu_ring_push(&c->cmd, 0x7f, payload, 8));
    ZD_CHECK(zgpu_chan_run(&G.dev, c) < 0);
    ZD_CHECK(G.dev.err_cmd == 0x7f);
    /* declared WRITE shorter than its header fields */
    ZD_CHECK_OK(zgpu_ring_push(&c->cmd, ZGPU_CMD_WRITE, payload, 4));
    ZD_CHECK(zgpu_chan_run(&G.dev, c) < 0);
    /* FENCE with wrong size */
    ZD_CHECK_OK(zgpu_ring_push(&c->cmd, ZGPU_CMD_FENCE, payload, 4));
    ZD_CHECK(zgpu_chan_run(&G.dev, c) < 0);
    /* COPY with wrong size */
    ZD_CHECK_OK(zgpu_ring_push(&c->cmd, ZGPU_CMD_COPY, payload, 8));
    ZD_CHECK(zgpu_chan_run(&G.dev, c) < 0);
    /* truncated header in the stream */
    c->cmd.data[c->cmd.head % ZGPU_RING_BYTES] = 0x01;
    c->cmd.head += 3;
    ZD_CHECK(zgpu_chan_run(&G.dev, c) < 0);
    (void)i;
    (void)b;
}

static void gpu_pools(void) {
    static struct zwebgpu g2;
    int i;
    ZD_CHECK_OK(zwebgpu_init(&g2));
    for (i = 1; i <= ZGPU_BUF_COUNT; ++i)
        ZD_CHECK(zwebgpu_create_buffer(&g2, 16) == i);
    ZD_CHECK_ERR(zwebgpu_create_buffer(&g2, 16), ZD_EOVERFLOW);
    ZD_CHECK_ERR(zwebgpu_create_buffer(&g2, 0), ZD_EINVAL);
    /* 64 channels then exhaustion */
    {
        static struct zgpu_ipc ipc;
        zgpu_ipc_reset(&ipc);
        for (i = 0; i < ZGPU_CHANNELS; ++i)
            ZD_CHECK(zgpu_chan_open(&ipc) == i);
        ZD_CHECK_ERR(zgpu_chan_open(&ipc), ZD_EOVERFLOW);
        ZD_CHECK(zgpu_chan_get(&ipc, ZGPU_CHANNELS) == NULL);
        ZD_CHECK(zgpu_chan_get(&ipc, -1) == NULL);
    }
}

/* ---- WebGPU subset surface (section 5.2/5.4) ---- */

static struct zwebgpu_device GD;

static const char WVS[] =
"@vertex fn vs(@location(0) p : vec3<f32>) -> @builtin(position) vec4<f32> {\n"
"  return vec4<f32>(p, 1.0);\n"
"}\n";
static const char WFS_RED[] =
"@fragment fn fs() -> @location(0) vec4<f32> {\n"
"  return vec4<f32>(1.0, 0.0, 0.0, 1.0);\n"
"}\n";
static const char WVS_UV[] =
"struct VO { @builtin(position) pos : vec4<f32>, @location(0) vuv : vec2<f32> };\n"
"@vertex fn vs(@location(0) p : vec3<f32>, @location(1) u : vec2<f32>) -> VO {\n"
"  return VO(vec4<f32>(p, 1.0), u);\n"
"}\n";
static const char WFS_TEX[] =
"var tex : texture_2d<f32>;\n"
"var smp : sampler;\n"
"@fragment fn fs(@location(0) vuv : vec2<f32>) -> @location(0) vec4<f32> {\n"
"  return textureSample(tex, smp, vuv);\n"
"}\n";
static const char WFS_GREEN[] =
"@fragment fn fs() -> @location(0) vec4<f32> {\n"
"  return vec4<f32>(0.0, 1.0, 0.0, 1.0);\n"
"}\n";

static void gpu_render_clear(void) {
    int mod_vs, mod_fs, pipe;
    ZD_CHECK_OK(zwebgpu_request_adapter(&GD));
    ZD_CHECK_OK(zwebgpu_request_device(&GD));
    mod_vs = zwebgpu_create_shader_module(&GD, WVS, (uint32_t)strlen(WVS));
    mod_fs = zwebgpu_create_shader_module(&GD, WFS_RED,
                                          (uint32_t)strlen(WFS_RED));
    ZD_CHECK(mod_vs == 1 && mod_fs == 2);
    pipe = zwebgpu_create_render_pipeline(&GD, mod_vs, mod_fs);
    ZD_CHECK(pipe == 1);
    ZD_CHECK_OK(zwebgpu_begin_render_pass(&GD, 0, 1.0f, 0.0f, 0.0f, 1.0f));
    ZD_CHECK_OK(zwebgpu_present(&GD));
    ZD_CHECK(zwebgpu_submit(&GD.q) == 2);
    ZD_CHECK(zwebgpu_get_error(&GD) == 0);
    ZD_CHECK(GD.q.dev.presents == 1);
    {
        static uint8_t px[ZGL_W * 4];
        int i, bad = 0;
        zgl_read_pixels(&GD.q.dev.gl, 0, 0, ZGL_W, 1, px);
        for (i = 0; i < ZGL_W; ++i) {
            if (px[i * 4] != 255 || px[i * 4 + 1] != 0 ||
                px[i * 4 + 3] != 255)
                bad++;
        }
        ZD_CHECK(bad == 0); /* whole top row red from the clear */
    }
}

static void gpu_render_textured(void) {
    int mod_vs, mod_fs, pipe, tex, buf;
    uint8_t img[16] = { 255, 0, 0, 255,   0, 255, 0, 255,
                        0, 0, 255, 255,   255, 255, 255, 255 };
    float verts[15] = { -1.0f, -1.0f, 0.0f, 0.25f, 0.25f,
                         3.0f, -1.0f, 0.0f, 0.25f, 0.25f,
                        -1.0f,  3.0f, 0.0f, 0.25f, 0.25f };
    ZD_CHECK_OK(zwebgpu_request_device(&GD));
    mod_vs = zwebgpu_create_shader_module(&GD, WVS_UV, (uint32_t)strlen(WVS_UV));
    mod_fs = zwebgpu_create_shader_module(&GD, WFS_TEX,
                                          (uint32_t)strlen(WFS_TEX));
    pipe = zwebgpu_create_render_pipeline(&GD, mod_vs, mod_fs);
    ZD_CHECK(pipe == 1);
    tex = zwebgpu_create_texture(&GD, 2, 2);
    ZD_CHECK(tex == 1);
    ZD_CHECK_OK(zwebgpu_queue_write_texture(&GD, tex, 2, 2, img));
    ZD_CHECK_OK(zwebgpu_create_sampler(&GD, 0));
    buf = zwebgpu_dev_create_buffer(&GD, 4096, 1);
    ZD_CHECK(buf == 1);
    {
        void *m = zwebgpu_buffer_map(&GD, buf);
        ZD_CHECK(m != NULL);
        memcpy(m, verts, sizeof(verts));
        ZD_CHECK_OK(zwebgpu_buffer_unmap(&GD, buf));
    }
    ZD_CHECK_OK(zwebgpu_begin_render_pass(&GD, 0, 0.0f, 0.0f, 0.0f, 1.0f));
    ZD_CHECK_OK(zwebgpu_set_pipeline(&GD, pipe));
    ZD_CHECK_OK(zwebgpu_set_texture(&GD, tex));
    ZD_CHECK_OK(zwebgpu_set_vertex_buffer(&GD, buf, 0, 20));
    ZD_CHECK_OK(zwebgpu_draw(&GD, 0, 3));
    ZD_CHECK_OK(zwebgpu_present(&GD));
    ZD_CHECK(zwebgpu_submit(&GD.q) == 6);
    ZD_CHECK(zwebgpu_get_error(&GD) == 0);
    {
        static uint8_t px[ZGL_W * 4];
        zgl_read_pixels(&GD.q.dev.gl, 0, 0, ZGL_W, 1, px);
        /* sample (0.25, 0.25) -> texel (0,0) = red */
        ZD_CHECK(px[0] == 255 && px[1] == 0 && px[2] == 0 && px[3] == 255);
    }
    /* copyTextureToBuffer: the texture's pixels land in a buffer */
    {
        int b2 = zwebgpu_dev_create_buffer(&GD, 4096, 0);
        uint8_t out[16];
        ZD_CHECK(b2 == 2);
        ZD_CHECK_OK(zwebgpu_copy_texture_to_buffer(&GD, tex, b2, 0));
        ZD_CHECK_OK(zwebgpu_buffer_read(&GD.q, b2, 0, out, 16));
        ZD_CHECK(memcmp(out, img, 16) == 0);
    }
}

static void gpu_draw_indexed(void) {
    int mod_vs, mod_fs, pipe, vb, ib;
    float verts[12] = { -1.0f, -1.0f, 0.0f,   0.0f, -1.0f, 0.0f,
                        -1.0f,  1.0f, 0.0f,   0.0f,  1.0f, 0.0f };
    uint16_t idx[6] = { 0, 1, 2,  1, 3, 2 };
    ZD_CHECK_OK(zwebgpu_request_device(&GD));
    mod_vs = zwebgpu_create_shader_module(&GD, WVS, (uint32_t)strlen(WVS));
    mod_fs = zwebgpu_create_shader_module(&GD, WFS_GREEN,
                                          (uint32_t)strlen(WFS_GREEN));
    pipe = zwebgpu_create_render_pipeline(&GD, mod_vs, mod_fs);
    ZD_CHECK(pipe == 1);
    vb = zwebgpu_dev_create_buffer(&GD, 4096, 1);
    ib = zwebgpu_dev_create_buffer(&GD, 4096, 1);
    memcpy(zwebgpu_buffer_map(&GD, vb), verts, sizeof(verts));
    zwebgpu_buffer_unmap(&GD, vb);
    memcpy(zwebgpu_buffer_map(&GD, ib), idx, sizeof(idx));
    zwebgpu_buffer_unmap(&GD, ib);
    ZD_CHECK_OK(zwebgpu_begin_render_pass(&GD, 0, 0.0f, 0.0f, 0.0f, 1.0f));
    ZD_CHECK_OK(zwebgpu_set_pipeline(&GD, pipe));
    ZD_CHECK_OK(zwebgpu_set_vertex_buffer(&GD, vb, 0, 12));
    ZD_CHECK_OK(zwebgpu_set_index_buffer(&GD, ib, 0));
    ZD_CHECK_OK(zwebgpu_draw_indexed(&GD, 6, ZGL_UNSIGNED_SHORT, 0));
    ZD_CHECK(zwebgpu_submit(&GD.q) == 5);
    ZD_CHECK(zwebgpu_get_error(&GD) == 0);
    {
        static uint8_t row[ZGL_W * 4];
        int col, green = 0, other = 0;
        zgl_read_pixels(&GD.q.dev.gl, 0, 0, ZGL_W, 1, row);
        for (col = 0; col < ZGL_W; ++col) {
            if (row[col * 4 + 1] == 255 && row[col * 4] == 0)
                green++;
            else
                other++;
        }
        /* left half (x in [-1,0]) = cols 0..959 */
        ZD_CHECK(green == 960 && other == 960);
    }
}

static void gpu_render_validation(void) {
    int pipe;
    ZD_CHECK_OK(zwebgpu_request_device(&GD));
    {
        int mod_vs = zwebgpu_create_shader_module(&GD, WVS,
                                                  (uint32_t)strlen(WVS));
        int mod_fs = zwebgpu_create_shader_module(&GD, WFS_RED,
                                                  (uint32_t)strlen(WFS_RED));
        pipe = zwebgpu_create_render_pipeline(&GD, mod_vs, mod_fs);
        ZD_CHECK(pipe == 1);
    }
    /* draw without pipeline -> execution error, no crash */
    ZD_CHECK_OK(zwebgpu_begin_render_pass(&GD, 1, 0, 0, 0, 1));
    ZD_CHECK_OK(zwebgpu_draw(&GD, 0, 3));
    ZD_CHECK(zwebgpu_submit(&GD.q) < 0);
    ZD_CHECK(zwebgpu_get_error(&GD) != 0);
    /* fresh device: bogus offsets never touch memory */
    ZD_CHECK_OK(zwebgpu_request_device(&GD));
    {
        int b = zwebgpu_dev_create_buffer(&GD, 64, 1);
        int mod_vs, mod_fs;
        memset(zwebgpu_buffer_map(&GD, b), 0xa5, 64);
        zwebgpu_buffer_unmap(&GD, b);
        mod_vs = zwebgpu_create_shader_module(&GD, WVS, (uint32_t)strlen(WVS));
        mod_fs = zwebgpu_create_shader_module(&GD, WFS_RED,
                                              (uint32_t)strlen(WFS_RED));
        pipe = zwebgpu_create_render_pipeline(&GD, mod_vs, mod_fs);
        ZD_CHECK_OK(zwebgpu_begin_render_pass(&GD, 1, 0, 0, 0, 1));
        ZD_CHECK_OK(zwebgpu_set_pipeline(&GD, pipe));
        /* vertex range overruns the 64-byte buffer (3 verts x 12B from
         * vertex 2 = 24+36 > 64) */
        ZD_CHECK_OK(zwebgpu_set_vertex_buffer(&GD, b, 0, 12));
        ZD_CHECK_OK(zwebgpu_draw(&GD, 2, 3));
        ZD_CHECK(zwebgpu_submit(&GD.q) < 0);
        /* index buffer offset past the end */
        ZD_CHECK_OK(zwebgpu_set_index_buffer(&GD, b, 60));
        ZD_CHECK_OK(zwebgpu_draw_indexed(&GD, 6, ZGL_UNSIGNED_SHORT, 0));
        ZD_CHECK(zwebgpu_submit(&GD.q) < 0);
        /* index references a vertex past the end */
        {
            uint8_t bad_idx[6] = { 9, 0, 0, 0, 0, 0 };
            memcpy(zwebgpu_buffer_map(&GD, b), bad_idx, 6);
            zwebgpu_buffer_unmap(&GD, b);
        }
        ZD_CHECK_OK(zwebgpu_set_vertex_buffer(&GD, b, 0, 12));
        ZD_CHECK_OK(zwebgpu_set_index_buffer(&GD, b, 0));
        ZD_CHECK_OK(zwebgpu_draw_indexed(&GD, 6, ZGL_UNSIGNED_SHORT, 0));
        ZD_CHECK(zwebgpu_submit(&GD.q) < 0);
        /* bogus texture handle */
        ZD_CHECK_OK(zwebgpu_set_texture(&GD, 99));
        ZD_CHECK_OK(zwebgpu_draw(&GD, 0, 3));
        ZD_CHECK(zwebgpu_submit(&GD.q) < 0);
        /* the 64-byte buffer was never touched by the bogus draws */
        {
            uint8_t out[64], same = 1;
            int i;
            ZD_CHECK_OK(zwebgpu_buffer_read(&GD.q, b, 0, out, 64));
            for (i = 0; i < 64; ++i) {
                if (out[i] != 0xa5 && i >= 6)
                    same = 0;
            }
            ZD_CHECK(same);
        }
    }
}

void zd_test_zwebgpu_suite(void) {
    ZD_RUN(gpu_ring_basic);
    ZD_RUN(gpu_ring_neg);
    ZD_RUN(gpu_queue_flow);
    ZD_RUN(gpu_kernels);
    ZD_RUN(gpu_bogus_offsets);
    ZD_RUN(gpu_malformed);
    ZD_RUN(gpu_pools);
    ZD_RUN(gpu_render_clear);
    ZD_RUN(gpu_render_textured);
    ZD_RUN(gpu_draw_indexed);
    ZD_RUN(gpu_render_validation);
}
