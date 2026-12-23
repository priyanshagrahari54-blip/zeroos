#ifndef ZEROOS_DESKTOP_ZGPU_IPC_H
#define ZEROOS_DESKTOP_ZGPU_IPC_H

/* zgpu_ipc — GPU command transport: bounded rings + doorbells + TLV.
 *
 * zbrowser "zgpu_ipc": 64 channels, each a 256 KB command ring + a 256 KB
 * response ring + a 64-byte doorbell block.  Zero heap: the pool is one
 * fixed 32 MB byte area committed lazily.
 *
 * Wire format inside a ring is a TLV stream:
 *   struct { u32 type; u32 len; u8 val[len]; }  (little endian, native
 *   build; len never trusted — readers bound-check against ring bytes.)
 *
 * Semantics: single producer / single consumer.  The producer writes at
 * `head` (wrapping), publishes by bumping `head` and ringing the doorbell
 * (a 64-byte block whose first u32 is the channel's new head, the rest is
 * padding so a doorbell write is one cache-line store).  The consumer
 * drains up to `head`, advancing `tail`.  All arithmetic is mod
 * ZGPU_RING_BYTES and every read/write is bounds-checked: a malformed TLV
 * (type unknown, len overrunning the stream) aborts the batch with
 * -ZD_EINVAL and the channel keeps its previous consistent state. */

#include <zeroos/desktop/common.h>

#define ZGPU_CHANNELS   64
#define ZGPU_RING_BYTES (256u * 1024u)
#define ZGPU_DB_BYTES   64
#define ZGPU_TLV_HDR    8

/* command types (val payload layout documented per cmd in zgpu_proc.h) */
#define ZGPU_CMD_NOP      0x00u
#define ZGPU_CMD_WRITE    0x01u /* handle, offset, bytes */
#define ZGPU_CMD_COPY     0x02u /* src handle/offset, dst handle/offset, size */
#define ZGPU_CMD_CLEAR    0x03u /* handle, offset, size, byte */
#define ZGPU_CMD_DISPATCH 0x04u /* kernel id, count */
#define ZGPU_CMD_FENCE    0x05u /* u64 value */
#define ZGPU_RESP_OK      0x80u
#define ZGPU_RESP_ERR     0x81u

/* render command types (WebGPU-shaped, executed on the zwebgl2 core) */
#define ZGPU_CMD_SET_PIPELINE 0x10u /* u32 pipe handle */
#define ZGPU_CMD_SET_VBUF     0x11u /* u32 buf, u32 offset, u32 stride */
#define ZGPU_CMD_SET_IBUF     0x12u /* u32 buf, u32 offset */
#define ZGPU_CMD_SET_TEXTURE  0x13u /* u32 tex handle */
#define ZGPU_CMD_PASS_BEGIN   0x14u /* u32 load_op (0 clear/1 load), 4 f32 */
#define ZGPU_CMD_PASS_END     0x15u /* empty */
#define ZGPU_CMD_DRAW         0x16u /* u32 first, u32 count */
#define ZGPU_CMD_DRAW_INDEXED 0x17u /* u32 count, u32 type, u32 index_off */
#define ZGPU_CMD_PRESENT      0x18u /* empty */

#define ZGPU_TLV_MAX 4096

struct zgpu_ring {
    uint8_t data[ZGPU_RING_BYTES];
    uint32_t head; /* producer cursor (monotonic; index = mod RING_BYTES) */
    uint32_t tail; /* consumer cursor */
    uint8_t scratch[ZGPU_TLV_MAX]; /* peek() copies wrapped payloads here */
};

struct zgpu_chan {
    struct zgpu_ring cmd;
    struct zgpu_ring resp;
    uint8_t doorbell[ZGPU_DB_BYTES];
    uint8_t used;
};

/* Process-wide channel pool (bounded, zero heap). */
struct zgpu_ipc {
    struct zgpu_chan chans[ZGPU_CHANNELS];
};

void zgpu_ipc_reset(struct zgpu_ipc *ipc);
int zgpu_chan_open(struct zgpu_ipc *ipc);          /* channel id or -err */
struct zgpu_chan *zgpu_chan_get(struct zgpu_ipc *ipc, int id);

/* Producer: append one TLV to the cmd ring (wraps; -ZD_ENOSPC when the
 * payload cannot fit between head and tail).  Rings the doorbell. */
int zgpu_ring_push(struct zgpu_ring *r, uint32_t type, const void *val,
                   uint32_t len);

/* Consumer: peek/commit one TLV.  peek returns 0 and fills type/len/val
 * (val points into the ring; only valid until commit), -ZD_ENOENT when
 * empty, -ZD_EINVAL on a malformed TLV. */
int zgpu_ring_peek(struct zgpu_ring *r, uint32_t *type, const void **val,
                   uint32_t *len);
int zgpu_ring_commit(struct zgpu_ring *r);

uint32_t zgpu_ring_pending(const struct zgpu_ring *r);

#endif
