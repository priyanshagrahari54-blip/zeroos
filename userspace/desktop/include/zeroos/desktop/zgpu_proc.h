#ifndef ZEROOS_DESKTOP_ZGPU_PROC_H
#define ZEROOS_DESKTOP_ZGPU_PROC_H

/* zgpu_proc — GPU command processor: TLV dispatch over zgpu_ipc rings.
 *
 * zbrowser "zgpu_proc": a fixed device with
 *   - 64 buffers x 64 KB (handles 1..64; zero heap),
 *   - 4 compute kernels (fill u32, copy bytes, xor-fold u32, dot u32),
 *   - a fence counter.
 *
 * Every command carries HANDLES + OFFSETS only — never raw pointers — and
 * every offset+size is bounds-checked against the buffer it names.  A
 * bogus handle, an offset past the end, or an offset+size overflow aborts
 * the command with -ZD_EINVAL (no partial write) and raises the device
 * error latch; the ring keeps its consistent state.
 *
 * Payload layouts (little endian, all u32 unless noted):
 *   WRITE    : handle, offset, u32 n, bytes[n]
 *   COPY     : src, src_off, dst, dst_off, u32 size
 *   CLEAR    : handle, offset, u32 size, u8 value, 3 pad
 *   DISPATCH : kernel, u32 count, handle, offset
 *   FENCE    : u64 value (recorded in dev->fence)
 *   Response : ERR: u32 code + u32 cmd_type   /  OK: empty */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zgpu_ipc.h>
#include <zeroos/desktop/zwebgl2.h>

#define ZGPU_BUF_COUNT 64
#define ZGPU_BUF_BYTES (64u * 1024u)
#define ZGPU_KERNELS   4

#define ZGPU_K_FILL 0 /* u32 fill: words at (handle,off) = count pattern  */
#define ZGPU_K_COPY 1 /* reserved (use COPY cmd)                          */
#define ZGPU_K_XOR  2 /* u32 xor-fold words -> out[0]                     */
#define ZGPU_K_DOT  3 /* u32 dot(a,b) -> out[0]: a=src, b=dst as second   */

#define ZGPU_PIPES 16

/* render pipeline: a compiled WGSL program + tight-packed vertex layout
 * (attr i occupies bytes sum(attr_size[0..i-1])*4 .. within each vertex) */
struct zgpu_pipe {
    uint8_t used;
    int prog;                   /* zgl program handle */
    uint8_t attr_count;
    uint8_t attr_size[ZWGSL_MAX_ATTRS];
    uint32_t attr_off[ZWGSL_MAX_ATTRS]; /* bytes within the vertex */
};

struct zgpu_dev {
    uint8_t mem[ZGPU_BUF_COUNT][ZGPU_BUF_BYTES];
    uint32_t size[ZGPU_BUF_COUNT]; /* 0 = free; else allocated bytes */
    uint64_t fence;
    uint32_t err_code;  /* latched first error */
    uint32_t err_cmd;
    uint32_t submitted, executed;
    /* render service (reuses the zwebgl2 raster core) */
    struct zgl_ctx gl;
    struct zgpu_pipe pipes[ZGPU_PIPES];
    int cur_pipe;               /* pipe handle 1..16, 0 = none */
    int cur_vbuf, cur_ibuf;     /* buffer handles, 0 = none */
    uint32_t vbuf_off, vbuf_stride, ibuf_off;
    int cur_tex;                /* zgl texture handle, -1 = none */
    int vstage, istage;         /* zgl staging buffers for draw data */
    uint32_t presents;
};

void zgpu_dev_reset(struct zgpu_dev *d);

/* Execute one decoded TLV command (handles+offsets validated here). */
int zgpu_cmd_dispatch(struct zgpu_dev *d, uint32_t type, const uint8_t *val,
                      uint32_t len);

/* buffer management: handle 1..64 or -err.  Bounds are checked
 * against the buffer's own size (offset+len <= size), not the slot. */
int zgpu_dev_create_buffer(struct zgpu_dev *d, uint32_t init_bytes);
int zgpu_dev_write(struct zgpu_dev *d, int handle, uint32_t offset,
                   const void *data, uint32_t len); /* direct host path */
int zgpu_dev_read(struct zgpu_dev *d, int handle, uint32_t offset,
                  void *out, uint32_t len);

/* Render service: compile a VS+FS WGSL pair (one source, both entries)
 * into a pipeline; returns pipe handle 1..ZGPU_PIPES or -err. */
int zgpu_dev_create_pipeline(struct zgpu_dev *d, const char *wgsl,
                             uint32_t len);
/* Create a texture in the raster core; returns zgl texture handle or -err. */
int zgpu_dev_create_texture(struct zgpu_dev *d, uint32_t w, uint32_t h,
                            const uint8_t *rgba);

/* Execute every complete TLV currently pending on the channel's cmd ring.
 * Returns the number of commands executed or negative on a malformed
 * stream (the error latch records the offending cmd). */
int zgpu_chan_run(struct zgpu_dev *d, struct zgpu_chan *c);

#endif
