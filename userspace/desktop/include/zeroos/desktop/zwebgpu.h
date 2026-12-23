#ifndef ZEROOS_DESKTOP_ZWEBGPU_H
#define ZEROOS_DESKTOP_ZWEBGPU_H

/* zwebgpu — WebGPU-style queue surface over the zgpu_proc command stream.
 *
 * zbrowser "zwebgpu": callers see a queue (writeBuffer, copyBufferToBuffer,
 * clearBuffer, dispatch, fence).  Each call is encoded as a TLV command on
 * the channel ring (zgpu_ipc) and executes only after zwebgpu_submit()
 * drains the ring through zgpu_proc.  All buffer references are
 * HANDLE + OFFSET pairs; offsets are validated at execution, so a bogus
 * offset never touches memory outside its buffer.
 *
 * RAM: struct zwebgpu embeds the 32 MB ipc pool + 4 MB device.  Zero heap. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zgpu_proc.h>

struct zwebgpu {
    struct zgpu_ipc ipc;
    struct zgpu_dev dev;
    int chan;
    uint64_t submitted;
};

int zwebgpu_init(struct zwebgpu *g);
int zwebgpu_create_buffer(struct zwebgpu *g, uint32_t init_bytes);

/* queue* calls append commands; they validate only shape (not handles —
 * execution-time checks own that).  Each returns 0 or -ZD_ENOSPC/-EINVAL. */
int zwebgpu_queue_write_buffer(struct zwebgpu *g, uint32_t handle,
                               uint32_t offset, const void *data,
                               uint32_t len);
int zwebgpu_queue_copy(struct zwebgpu *g, uint32_t src, uint32_t src_off,
                       uint32_t dst, uint32_t dst_off, uint32_t size);
int zwebgpu_queue_clear(struct zwebgpu *g, uint32_t handle, uint32_t offset,
                        uint32_t size, uint8_t value);
int zwebgpu_queue_dispatch(struct zwebgpu *g, uint32_t kernel, uint32_t count,
                           uint32_t handle, uint32_t offset);
int zwebgpu_queue_fence(struct zwebgpu *g, uint64_t value);

/* drain the ring; returns executed count or negative error */
int zwebgpu_submit(struct zwebgpu *g);

int zwebgpu_buffer_write(struct zwebgpu *g, int handle, uint32_t offset,
                         const void *data, uint32_t len);
int zwebgpu_buffer_read(struct zwebgpu *g, int handle, uint32_t offset,
                        void *out, uint32_t len);

#endif

/* ---- WebGPU subset surface (docs/s5b_handoff_prompt.md section 5.2) ----
 *
 * requestAdapter/requestDevice (single software adapter), createBuffer
 * (mapped-at-creation + map), createTexture (rgba8unorm 2d), createSampler,
 * createShaderModule, createRenderPipeline (vertex+fragment), beginRenderPass
 * (color clear/load), setPipeline/setVertexBuffer/setIndexBuffer/draw/
 * drawIndexed, copyTextureToBuffer, queue writeBuffer/writeTexture/submit,
 * present.  Validation errors latch in an error scope readable with
 * zwebgpu_get_error() and never crash.  Every queue* call encodes TLV
 * commands that execute only at zwebgpu_submit(); buffer references are
 * handles + offsets on both sides of the channel. */

#define ZWEBGPU_MAX_MODULES 8
#define ZWEBGPU_MODULE_SRC  4096

struct zwebgpu_module {
    uint8_t used;
    char src[ZWEBGPU_MODULE_SRC];
    uint32_t len;
};

struct zwebgpu_ext {
    struct zwebgpu_module modules[ZWEBGPU_MAX_MODULES];
    uint8_t buf_mapped[ZGPU_BUF_COUNT];
    uint32_t err_first;    /* first validation/device error */
    int sampler;           /* 0 = nearest, 1 = linear */
    uint32_t passes;
};

/* the full host state = queue core + object pools */
struct zwebgpu_device {
    struct zwebgpu q;      /* rings + dev + queue */
    struct zwebgpu_ext e;
};

int zwebgpu_request_adapter(struct zwebgpu_device *g);
int zwebgpu_request_device(struct zwebgpu_device *g);

/* createBuffer: mapped=1 models mapped-at-creation (memory is directly
 * writable through zwebgpu_buffer_map). */
int zwebgpu_dev_create_buffer(struct zwebgpu_device *g, uint32_t size,
                              int mapped);
void *zwebgpu_buffer_map(struct zwebgpu_device *g, int handle);
int zwebgpu_buffer_unmap(struct zwebgpu_device *g, int handle);

int zwebgpu_create_texture(struct zwebgpu_device *g, uint32_t w, uint32_t h);
int zwebgpu_queue_write_texture(struct zwebgpu_device *g, int tex,
                                uint32_t w, uint32_t h, const uint8_t *rgba);
int zwebgpu_create_sampler(struct zwebgpu_device *g, int filter);

int zwebgpu_create_shader_module(struct zwebgpu_device *g, const char *src,
                                 uint32_t len);
int zwebgpu_create_render_pipeline(struct zwebgpu_device *g, int vs_module,
                                   int fs_module);

int zwebgpu_begin_render_pass(struct zwebgpu_device *g, int load_op,
                              float r, float gr, float b, float a);
int zwebgpu_set_pipeline(struct zwebgpu_device *g, int pipe);
int zwebgpu_set_vertex_buffer(struct zwebgpu_device *g, int buf,
                              uint32_t offset, uint32_t stride);
int zwebgpu_set_index_buffer(struct zwebgpu_device *g, int buf,
                             uint32_t offset);
int zwebgpu_set_texture(struct zwebgpu_device *g, int tex);
int zwebgpu_draw(struct zwebgpu_device *g, uint32_t first, uint32_t count);
int zwebgpu_draw_indexed(struct zwebgpu_device *g, uint32_t count,
                         uint32_t type, uint32_t index_offset);
int zwebgpu_copy_texture_to_buffer(struct zwebgpu_device *g, int tex,
                                   int buf, uint32_t offset);
int zwebgpu_present(struct zwebgpu_device *g);

/* first-error latch (validation errors included); 0 = none */
uint32_t zwebgpu_get_error(struct zwebgpu_device *g);
