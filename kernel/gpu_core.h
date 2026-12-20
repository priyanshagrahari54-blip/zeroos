#ifndef ZEROOS_GPU_CORE_H
#define ZEROOS_GPU_CORE_H

/*
 * GPU command and resource validation core (Section P of
 * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md).
 *
 * ZEROOS has no accelerated GPU driver: the live graphics path is the
 * kernel's linear scanout (kernel/fb.c) presented through DISPLAY_PRESENT,
 * and the compositor rasterizes in software. This core is the policy layer
 * that a GPU client path must satisfy and that the live present path
 * already uses:
 *
 *   - handles: every surface is a generation-tagged, owner-bound handle
 *     (a stale handle after destroy/reset or another owner's handle is
 *     rejected, never aliased);
 *   - buffers: dimensions and stride are validated against a hard per-surface
 *     byte ceiling before any pixel copy is accepted;
 *   - privileged memory: the scanout surface is privileged (kernel-only);
 *     an unprivileged client can never create or validate against it;
 *   - queues: at most one command in flight (the present path's bound), so a
 *     queue can never grow without limit;
 *   - hung GPU: a command that does not complete within the timeout marks
 *     the core hung and fails closed (-EIO) until an authorised reset;
 *   - reset ownership: only the kernel reset token may reset the core; a
 *     reset invalidates every surface (all handles become stale), so one
 *     bad client cannot corrupt another client's surface;
 *   - client isolation: surfaces are owned; releasing a client only drops
 *     that owner's surfaces and never touches another owner's handles.
 *
 * The core is pure and host-testable; the kernel keeps exactly one instance
 * in kernel/fb.c, protected by the present-path lock.
 */

#include "types.h"

#define ZD_GPU_MAX_SURFACES 8U
#define ZD_GPU_MAX_SURFACE_BYTES (4ULL * 1024ULL * 1024ULL)
#define ZD_GPU_MAX_DIMENSION 8192U
#define ZD_GPU_BYTES_PER_PIXEL 4U
#define ZD_GPU_COMMAND_TIMEOUT_TICKS 50U

/* Reset authority token: the kernel graphics owner. Passing anything else to
 * gpu_core_reset() is refused (-EPERM) so a user client cannot reset the
 * GPU to invalidate other clients' surfaces. */
#define ZD_GPU_RESET_AUTHORITY 0x47505552U /* "GPUR" */

enum zd_gpu_state {
    ZD_GPU_READY = 0,
    ZD_GPU_HUNG = 1
};

struct zd_gpu_surface {
    uint32_t owner;          /* client id (process pid), 0 = free slot */
    uint32_t generation;
    uint32_t width, height;
    uint32_t stride_bytes;
    uint64_t bytes;
    uint8_t privileged;      /* 1 = kernel scanout resource, never client-mappable */
};

struct zd_gpu_stats {
    uint64_t surfaces_created, surfaces_destroyed, surfaces_rejected;
    uint64_t commands_submitted, commands_completed, commands_rejected;
    uint64_t handle_rejections, bounds_rejections, privileged_rejections;
    uint64_t hangs, resets, owner_releases;
};

struct zd_gpu_core {
    struct zd_gpu_surface surfaces[ZD_GPU_MAX_SURFACES];
    uint32_t next_generation;
    enum zd_gpu_state state;
    uint8_t in_flight;
    uint64_t in_flight_started;
    struct zd_gpu_stats stats;
};

/* Zero the core and enter READY. */
void gpu_core_init(struct zd_gpu_core *core);

/* Create a client surface (XRGB8888, 4 bytes/pixel). `authority` must be
 * ZD_GPU_RESET_AUTHORITY to request a privileged surface; any client
 * requesting privileged memory is refused (-EPERM). Returns 0 with a
 * non-zero generation-tagged handle, or -EINVAL (arguments/limits),
 * -EPERM (privileged request), -ENOSPC (surface table full). */
int gpu_core_surface_create(struct zd_gpu_core *core, uint32_t owner,
                            uint32_t width, uint32_t height,
                            uint32_t stride_bytes, uint8_t privileged,
                            uint32_t authority, uint64_t *handle_out);

/* Validate a client's present of rect (x,y,w,h) against a live surface the
 * owner owns. A stale/foreign/privileged handle is -EBADF; a rect outside
 * the surface or overflow is -EINVAL; `bytes_out` (optional) receives the
 * exact source span. Returns 0 when the request is safe to execute. */
int gpu_core_surface_validate(const struct zd_gpu_core *core, uint32_t owner,
                              uint64_t handle, uint32_t x, uint32_t y,
                              uint32_t w, uint32_t h, uint64_t *bytes_out);

/* Destroy a handle the owner owns. Returns 0, -EBADF (unknown/foreign),
 * or -EPERM (privileged surface is kernel-owned, not client-destroyable). */
int gpu_core_surface_destroy(struct zd_gpu_core *core, uint32_t owner,
                             uint64_t handle);

/* Drop every surface owned by `owner` (client exit). Returns the count. */
uint32_t gpu_core_release_owner(struct zd_gpu_core *core, uint32_t owner);

/* Bounded command queue: at most one command in flight. Returns 0, -EIO
 * (GPU hung: fail closed until reset) or -EBUSY (a command is already in
 * flight: the queue bound refuses the next one). */
int gpu_core_begin_command(struct zd_gpu_core *core, uint64_t now_tick);

/* Complete the in-flight command (success 0/1). Returns 0 or -EINVAL when
 * nothing was in flight. A command that overran the timeout is already
 * abandoned by gpu_core_tick() and does not clear the hung state. */
int gpu_core_end_command(struct zd_gpu_core *core, uint64_t now_tick,
                         int success);

/* Advance the hang watchdog: an in-flight command older than
 * ZD_GPU_COMMAND_TIMEOUT_TICKS marks the core HUNG and abandons it. */
void gpu_core_tick(struct zd_gpu_core *core, uint64_t now_tick);

/* Reset ownership: only `authority == ZD_GPU_RESET_AUTHORITY` may reset.
 * A reset returns the core to READY and invalidates every surface by
 * advancing the generation, so all outstanding handles become stale. */
int gpu_core_reset(struct zd_gpu_core *core, uint32_t authority);

int gpu_core_hung(const struct zd_gpu_core *core);
uint32_t gpu_core_surface_count(const struct zd_gpu_core *core);

#endif
