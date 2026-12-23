#include <zeroos/desktop/zwebgpu.h>

int zwgpu_request_adapter(struct zwgpu_adapter *out) {
    if (!out)
        return -ZD_EINVAL;
    out->fallback = 1;
    out->limits.max_buffer_size = 256u * 1024u * 1024u;
    out->limits.max_storage_buffer_binding_size = 128u * 1024u * 1024u;
    out->limits.max_compute_workgroup_size_x = 256u;
    out->limits.max_compute_workgroup_size_y = 256u;
    out->limits.max_compute_workgroup_size_z = 64u;
    out->limits.max_compute_invocations_per_workgroup = 256u;
    out->limits.max_compute_workgroups_per_dimension = 65535u;
    out->limits.max_storage_buffers_per_shader_stage = 8u;
    out->limits.max_bind_groups = 4u;
    return 0;
}

int zwgpu_device_init(struct zwgpu_device *dev, const struct zwgpu_adapter *a) {
    if (!dev || !a)
        return -ZD_EINVAL;
    dev->adapter = *a;
    dev->live_buffers = 0;
    return 0;
}

static int buffer_live(const struct zwgpu_buffer *b) {
    return b->data && !b->destroyed;
}

int zwgpu_buffer_create(struct zwgpu_device *dev, struct zwgpu_buffer *b, uint8_t *data, uint32_t size,
                        uint32_t usage, int mapped_at_creation) {
    if (!dev || !b || !data || size == 0 || size % ZWGPU_ALIGN != 0)
        return -ZD_EINVAL;
    if (size > dev->adapter.limits.max_buffer_size || (usage & ~ZWGPU_USAGE_ALL) || usage == 0)
        return -ZD_EINVAL;
    /* MAP_READ and MAP_WRITE are exclusive, as in WebGPU */
    if ((usage & ZWGPU_USAGE_MAP_READ) && (usage & ZWGPU_USAGE_MAP_WRITE))
        return -ZD_EINVAL;
    /* a MAP_READ buffer can only be copied into; a mapped-at-creation buffer must be writable */
    if ((usage & ZWGPU_USAGE_MAP_READ) && (usage & ~(ZWGPU_USAGE_MAP_READ | ZWGPU_USAGE_COPY_DST)))
        return -ZD_EINVAL;
    if (mapped_at_creation && (usage & ZWGPU_USAGE_MAP_READ))
        return -ZD_EINVAL;
    if (dev->live_buffers >= ZWGPU_MAX_BUFFERS)
        return -ZD_ENOSPC;
    zd_memset(data, 0, size);
    b->data = data;
    b->size = size;
    b->usage = usage;
    b->map_state = ZWGPU_UNMAPPED;
    b->destroyed = 0;
    if (mapped_at_creation) {
        if (!(usage & ZWGPU_USAGE_MAP_WRITE))
            return -ZD_EINVAL;
        b->map_state = ZWGPU_MAPPED;
    }
    dev->live_buffers++;
    return 0;
}

int zwgpu_buffer_destroy(struct zwgpu_device *dev, struct zwgpu_buffer *b) {
    if (!dev || !b)
        return -ZD_EINVAL;
    if (!buffer_live(b))
        return -ZD_ESTATE;
    b->destroyed = 1;
    b->map_state = ZWGPU_UNMAPPED;
    dev->live_buffers--;
    return 0;
}

int zwgpu_queue_write(struct zwgpu_device *dev, struct zwgpu_buffer *b, uint32_t offset, const uint8_t *src,
                      uint32_t len) {
    if (!dev || !b || !src)
        return -ZD_EINVAL;
    if (!buffer_live(b))
        return -ZD_ESTATE;
    if (!(b->usage & ZWGPU_USAGE_COPY_DST))
        return -ZD_EPERM;
    if (b->map_state != ZWGPU_UNMAPPED)
        return -ZD_ESTATE;
    if (offset % ZWGPU_ALIGN != 0 || len % ZWGPU_ALIGN != 0 || len == 0)
        return -ZD_EINVAL;
    if ((uint64_t)offset + len > b->size)
        return -ZD_EOVERFLOW;
    zd_memcpy(b->data + offset, src, len);
    return 0;
}

int zwgpu_buffer_copy(struct zwgpu_device *dev, struct zwgpu_buffer *src, uint32_t soff, struct zwgpu_buffer *dst,
                      uint32_t doff, uint32_t len) {
    if (!dev || !src || !dst)
        return -ZD_EINVAL;
    if (!buffer_live(src) || !buffer_live(dst))
        return -ZD_ESTATE;
    if (src == dst)
        return -ZD_EINVAL;
    if (!(src->usage & ZWGPU_USAGE_COPY_SRC) || !(dst->usage & ZWGPU_USAGE_COPY_DST))
        return -ZD_EPERM;
    if (src->map_state != ZWGPU_UNMAPPED || dst->map_state != ZWGPU_UNMAPPED)
        return -ZD_ESTATE;
    if (soff % ZWGPU_ALIGN != 0 || doff % ZWGPU_ALIGN != 0 || len % ZWGPU_ALIGN != 0 || len == 0)
        return -ZD_EINVAL;
    if ((uint64_t)soff + len > src->size || (uint64_t)doff + len > dst->size)
        return -ZD_EOVERFLOW;
    zd_memcpy(dst->data + doff, src->data + soff, len);
    return 0;
}

int zwgpu_buffer_map(struct zwgpu_buffer *b, uint32_t mode_usage, uint8_t **out) {
    if (!b || !out)
        return -ZD_EINVAL;
    if (mode_usage != ZWGPU_USAGE_MAP_READ && mode_usage != ZWGPU_USAGE_MAP_WRITE)
        return -ZD_EINVAL;
    if (!buffer_live(b) || b->map_state != ZWGPU_UNMAPPED)
        return -ZD_ESTATE;
    if (!(b->usage & mode_usage))
        return -ZD_EPERM;
    b->map_state = ZWGPU_MAPPED;
    *out = b->data;
    return 0;
}

int zwgpu_buffer_unmap(struct zwgpu_buffer *b) {
    if (!b)
        return -ZD_EINVAL;
    if (!buffer_live(b) || b->map_state != ZWGPU_MAPPED)
        return -ZD_ESTATE;
    b->map_state = ZWGPU_UNMAPPED;
    return 0;
}
