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
