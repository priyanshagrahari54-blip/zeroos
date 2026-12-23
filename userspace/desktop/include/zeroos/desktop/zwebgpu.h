#ifndef ZEROOS_DESKTOP_ZWEBGPU_H
#define ZEROOS_DESKTOP_ZWEBGPU_H

/* WebGPU core (Sprint 5 section 6): adapter, device, and buffers with the
 * WebGPU usage and mapping rules.  Compute shaders are in zwgpu_wgsl and the
 * command record and replay are in zgpu_proc.
 *
 * The adapter is a fallback adapter: the G560 has no WebGPU hardware, so the
 * device runs on the CPU (WebGPU permits a fallback adapter, and
 * isFallbackAdapter is true).  Limits are the WebGPU defaults.
 *
 * Storage is caller-owned and nothing here allocates.  A device counts its
 * live buffers (ZWGPU_MAX_BUFFERS).  Buffers are zero-filled at creation.  Byte
 * offsets and lengths for writes and copies are multiples of 4, as WebGPU
 * requires.  Map is synchronous: a buffer is mapped as a whole, and while it
 * is mapped the queue and copies refuse it (-ZD_ESTATE). */

#include <zeroos/desktop/common.h>

#define ZWGPU_MAX_BUFFERS 64u
#define ZWGPU_ALIGN 4u

/* usage bits, as GPUBufferUsage */
#define ZWGPU_USAGE_MAP_READ 0x0001u
#define ZWGPU_USAGE_MAP_WRITE 0x0002u
#define ZWGPU_USAGE_COPY_SRC 0x0004u
#define ZWGPU_USAGE_COPY_DST 0x0008u
#define ZWGPU_USAGE_UNIFORM 0x0040u
#define ZWGPU_USAGE_STORAGE 0x0080u
#define ZWGPU_USAGE_ALL 0x00cfu

struct zwgpu_limits {
    uint32_t max_buffer_size;
    uint32_t max_storage_buffer_binding_size;
    uint32_t max_compute_workgroup_size_x;
    uint32_t max_compute_workgroup_size_y;
    uint32_t max_compute_workgroup_size_z;
    uint32_t max_compute_invocations_per_workgroup;
    uint32_t max_compute_workgroups_per_dimension;
    uint32_t max_storage_buffers_per_shader_stage;
    uint32_t max_bind_groups;
};

struct zwgpu_adapter {
    uint8_t fallback; /* always 1: CPU implementation */
    struct zwgpu_limits limits;
};

struct zwgpu_device {
    struct zwgpu_adapter adapter;
    uint32_t live_buffers;
};

enum zwgpu_map_state { ZWGPU_UNMAPPED = 0, ZWGPU_MAPPED = 1 };

struct zwgpu_buffer {
    uint8_t *data;   /* caller storage, at least size bytes */
    uint32_t size;
    uint32_t usage;
    uint8_t map_state;  /* enum zwgpu_map_state */
    uint8_t destroyed;
};

/* Returns 0 with the adapter filled in. */
int zwgpu_request_adapter(struct zwgpu_adapter *out);
int zwgpu_device_init(struct zwgpu_device *dev, const struct zwgpu_adapter *a);

/* size must be a positive multiple of 4, at most the device limit, and data
 * must hold size bytes.  mapped_at_creation maps the buffer at once (the
 * caller unmaps it).  -ZD_EINVAL for bad arguments, -ZD_ENOSPC when
 * ZWGPU_MAX_BUFFERS live buffers exist. */
int zwgpu_buffer_create(struct zwgpu_device *dev, struct zwgpu_buffer *b, uint8_t *data, uint32_t size,
                        uint32_t usage, int mapped_at_creation);
/* Frees the device slot.  A destroyed buffer refuses further use. */
int zwgpu_buffer_destroy(struct zwgpu_device *dev, struct zwgpu_buffer *b);
/* queue.writeBuffer: needs COPY_DST, not mapped; offset and len multiples of 4. */
int zwgpu_queue_write(struct zwgpu_device *dev, struct zwgpu_buffer *b, uint32_t offset, const uint8_t *src,
                      uint32_t len);
/* copyBufferToBuffer: src needs COPY_SRC, dst needs COPY_DST, the two must be
 * different buffers, neither mapped, ranges in bounds, multiples of 4. */
int zwgpu_buffer_copy(struct zwgpu_device *dev, struct zwgpu_buffer *src, uint32_t soff, struct zwgpu_buffer *dst,
                      uint32_t doff, uint32_t len);
/* mapAsync: MAP_READ or MAP_WRITE, currently unmapped.  *out is the whole
 * buffer.  -ZD_ESTATE when already mapped or destroyed. */
int zwgpu_buffer_map(struct zwgpu_buffer *b, uint32_t mode_usage, uint8_t **out);
int zwgpu_buffer_unmap(struct zwgpu_buffer *b);

#endif
