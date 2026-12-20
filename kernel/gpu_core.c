#include "gpu_core.h"

#define GPU_HANDLE_OWNER_SHIFT 32U
#define GPU_HANDLE_SLOT_MASK 0xffU

/* Handle encoding: low 8 bits = slot index, bits 8..31 = generation, high
 * 32 bits = owner. A handle is valid only while the slot is live and both
 * owner and generation match, so reuse of a slot can never alias. */
static uint64_t gpu_handle_make(uint32_t owner, uint32_t generation,
                                uint32_t slot) {
    return ((uint64_t)owner << GPU_HANDLE_OWNER_SHIFT) |
           ((uint64_t)(generation & 0xffffffU) << 8U) |
           (uint64_t)(slot & GPU_HANDLE_SLOT_MASK);
}

static struct zd_gpu_surface *gpu_surface_lookup(struct zd_gpu_core *core,
                                                 uint32_t owner,
                                                 uint64_t handle) {
    uint32_t slot = (uint32_t)(handle & GPU_HANDLE_SLOT_MASK);
    uint32_t generation = (uint32_t)((handle >> 8U) & 0xffffffU);
    uint32_t handle_owner = (uint32_t)(handle >> GPU_HANDLE_OWNER_SHIFT);

    if (!core || slot >= ZD_GPU_MAX_SURFACES)
        return 0;
    if (handle_owner != owner)
        return 0;
    if (core->surfaces[slot].owner != owner)
        return 0;
    if ((core->surfaces[slot].generation & 0xffffffU) != generation)
        return 0;
    return &core->surfaces[slot];
}

void gpu_core_init(struct zd_gpu_core *core) {
    if (!core)
        return;
    for (uint32_t i = 0; i < sizeof(*core); ++i)
        ((uint8_t *)core)[i] = 0;
    core->next_generation = 1;
    core->state = ZD_GPU_READY;
}

int gpu_core_surface_create(struct zd_gpu_core *core, uint32_t owner,
                            uint32_t width, uint32_t height,
                            uint32_t stride_bytes, uint8_t privileged,
                            uint32_t authority, uint64_t *handle_out) {
    uint32_t slot = ZD_GPU_MAX_SURFACES;
    uint64_t bytes;

    if (!core || !handle_out || !owner || !width || !height ||
        width > ZD_GPU_MAX_DIMENSION || height > ZD_GPU_MAX_DIMENSION) {
        if (core)
            core->stats.surfaces_rejected++;
        return -22;
    }
    if (privileged && authority != ZD_GPU_RESET_AUTHORITY) {
        core->stats.surfaces_rejected++;
        core->stats.privileged_rejections++;
        return -1; /* -EPERM: untrusted client cannot allocate scanout memory */
    }
    /* Stride must hold one row and stay inside the per-surface ceiling. */
    if ((uint64_t)stride_bytes < (uint64_t)width * ZD_GPU_BYTES_PER_PIXEL) {
        core->stats.surfaces_rejected++;
        core->stats.bounds_rejections++;
        return -22;
    }
    bytes = (uint64_t)stride_bytes * height;
    if (bytes == 0 || bytes > ZD_GPU_MAX_SURFACE_BYTES) {
        core->stats.surfaces_rejected++;
        core->stats.bounds_rejections++;
        return -22;
    }
    for (uint32_t i = 0; i < ZD_GPU_MAX_SURFACES; ++i)
        if (!core->surfaces[i].owner) {
            slot = i;
            break;
        }
    if (slot == ZD_GPU_MAX_SURFACES) {
        core->stats.surfaces_rejected++;
        return -28; /* -ENOSPC */
    }
    uint32_t generation = core->next_generation++;
    if (core->next_generation == 0)
        core->next_generation = 1;
    core->surfaces[slot].owner = owner;
    core->surfaces[slot].generation = generation;
    core->surfaces[slot].width = width;
    core->surfaces[slot].height = height;
    core->surfaces[slot].stride_bytes = stride_bytes;
    core->surfaces[slot].bytes = bytes;
    core->surfaces[slot].privileged = privileged ? 1U : 0U;
    *handle_out = gpu_handle_make(owner, generation, slot);
    core->stats.surfaces_created++;
    return 0;
}

int gpu_core_surface_validate(const struct zd_gpu_core *core, uint32_t owner,
                              uint64_t handle, uint32_t x, uint32_t y,
                              uint32_t w, uint32_t h, uint64_t *bytes_out) {
    struct zd_gpu_core *mutable_core = (struct zd_gpu_core *)core;
    struct zd_gpu_surface *surface;

    if (!core)
        return -22;
    surface = gpu_surface_lookup(mutable_core, owner, handle);
    if (!surface) {
        mutable_core->stats.handle_rejections++;
        return -9; /* -EBADF: stale, foreign or malformed handle */
    }
    if (surface->privileged) {
        mutable_core->stats.privileged_rejections++;
        return -9; /* privileged scanout is not a client-mappable surface */
    }
    if (!w || !h || x >= surface->width || w > surface->width - x ||
        y >= surface->height || h > surface->height - y) {
        mutable_core->stats.bounds_rejections++;
        return -22;
    }
    uint64_t span = (uint64_t)(h - 1U) * surface->stride_bytes +
                    (uint64_t)w * ZD_GPU_BYTES_PER_PIXEL;
    if (span > surface->bytes) {
        mutable_core->stats.bounds_rejections++;
        return -22;
    }
    if (bytes_out)
        *bytes_out = span;
    return 0;
}

int gpu_core_surface_destroy(struct zd_gpu_core *core, uint32_t owner,
                             uint64_t handle) {
    struct zd_gpu_surface *surface;

    if (!core)
        return -22;
    surface = gpu_surface_lookup(core, owner, handle);
    if (!surface) {
        core->stats.handle_rejections++;
        return -9;
    }
    if (surface->privileged) {
        core->stats.privileged_rejections++;
        return -1;
    }
    surface->owner = 0;
    surface->privileged = 0;
    surface->bytes = 0;
    core->stats.surfaces_destroyed++;
    return 0;
}

uint32_t gpu_core_release_owner(struct zd_gpu_core *core, uint32_t owner) {
    uint32_t released = 0;

    if (!core || !owner)
        return 0;
    for (uint32_t i = 0; i < ZD_GPU_MAX_SURFACES; ++i) {
        if (core->surfaces[i].owner == owner &&
            !core->surfaces[i].privileged) {
            core->surfaces[i].owner = 0;
            core->surfaces[i].bytes = 0;
            ++released;
        }
    }
    if (released)
        core->stats.owner_releases++;
    return released;
}

int gpu_core_begin_command(struct zd_gpu_core *core, uint64_t now_tick) {
    if (!core)
        return -22;
    if (core->state != ZD_GPU_READY) {
        core->stats.commands_rejected++;
        return -5; /* -EIO: GPU hung, fail closed until reset */
    }
    if (core->in_flight) {
        core->stats.commands_rejected++;
        return -16; /* -EBUSY: one command in flight is the queue bound */
    }
    core->in_flight = 1;
    core->in_flight_started = now_tick;
    core->stats.commands_submitted++;
    return 0;
}

int gpu_core_end_command(struct zd_gpu_core *core, uint64_t now_tick,
                         int success) {
    (void)success;
    if (!core || !core->in_flight)
        return -22;
    if (core->state != ZD_GPU_READY) {
        /* A command that completed after the watchdog marked the core hung
         * is accounted but never clears the hung state. */
        core->in_flight = 0;
        return 0;
    }
    if (now_tick - core->in_flight_started > ZD_GPU_COMMAND_TIMEOUT_TICKS) {
        core->in_flight = 0;
        core->state = ZD_GPU_HUNG;
        core->stats.hangs++;
        return 0;
    }
    core->in_flight = 0;
    core->stats.commands_completed++;
    return 0;
}

void gpu_core_tick(struct zd_gpu_core *core, uint64_t now_tick) {
    if (!core)
        return;
    if (core->state != ZD_GPU_READY)
        return;
    if (core->in_flight &&
        now_tick - core->in_flight_started > ZD_GPU_COMMAND_TIMEOUT_TICKS) {
        core->in_flight = 0;
        core->state = ZD_GPU_HUNG;
        core->stats.hangs++;
    }
}

int gpu_core_reset(struct zd_gpu_core *core, uint32_t authority) {
    if (!core)
        return -22;
    if (authority != ZD_GPU_RESET_AUTHORITY) {
        core->stats.commands_rejected++;
        return -1; /* -EPERM: only the kernel reset owner may reset */
    }
    /* Invalidate every surface so no handle from before the reset can be
     * used to reach a slot that is (re)allocated after it. Privileged
     * surfaces are re-created by their kernel owner, not kept stale. */
    for (uint32_t i = 0; i < ZD_GPU_MAX_SURFACES; ++i) {
        core->surfaces[i].owner = 0;
        core->surfaces[i].privileged = 0;
        core->surfaces[i].bytes = 0;
    }
    core->in_flight = 0;
    core->in_flight_started = 0;
    core->state = ZD_GPU_READY;
    core->stats.resets++;
    return 0;
}

int gpu_core_hung(const struct zd_gpu_core *core) {
    return core && core->state == ZD_GPU_HUNG;
}

uint32_t gpu_core_surface_count(const struct zd_gpu_core *core) {
    uint32_t count = 0;

    if (!core)
        return 0;
    for (uint32_t i = 0; i < ZD_GPU_MAX_SURFACES; ++i)
        if (core->surfaces[i].owner)
            ++count;
    return count;
}
