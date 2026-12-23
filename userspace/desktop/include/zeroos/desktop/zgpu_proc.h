#ifndef ZEROOS_DESKTOP_ZGPU_PROC_H
#define ZEROOS_DESKTOP_ZGPU_PROC_H

/* GPU command record and replay (Sprint 5 section 6).  The browser records GPU
 * commands into a fixed-format log; a submit replays the log against the
 * zwebgpu device in the same process.  The log format is fixed so a later
 * process split can move the log across a shared-memory boundary.
 *
 * Record format (64 bytes, little-endian integers, no padding):
 *   0..3    magic 'Z' 'G' 'P' '1'
 *   4..5    version (1)
 *   6..7    op
 *   8..11   seq: record number, consecutive over the life of the proc
 *   12..59  twelve u32 words w[0..11]; words past the op's count are zero
 *   60..63  checksum: FNV-1a 32 over bytes 0..59
 *
 * Ops and words:
 *   WRITE    w0 buffer, w1 offset, w2 blob offset, w3 length   (4 words)
 *   COPY     w0 src, w1 src offset, w2 dst, w3 dst offset, w4 length (5)
 *   DISPATCH w0 program, w1 gx, w2 gy, w3 gz, w4..w11 buffers, one per
 *            program binding in order, zero past the program's binding count (12)
 *   DESTROY  w0 buffer (1)
 *   FENCE    w0 fence value (1)
 *
 * Buffer handles are (generation << 8) | (slot + 1), so a stale handle never
 * names a reused slot.  WRITE data is copied into a blob pool at record time;
 * the record holds an offset into it.
 *
 * Buffer creation and program compilation happen at once, not in the log: the
 * log only carries commands.  Storage for buffers is caller-owned.  Replay
 * validates everything again (the same checks as the immediate API), because
 * a later process split cannot trust the producer.
 *
 * Fences: zgpu_proc_fence returns a value recorded as a FENCE record.  It is
 * DONE once replay reaches the record, and FAILED when an earlier record in the
 * same batch failed (the rest of the batch is discarded).  Up to
 * ZGPU_FENCE_RING fences may be outstanding; older values are retired and report
 * -ZD_EOVERFLOW.
 *
 * Nothing here allocates.  The proc struct is large: keep it static.  Not
 * thread-safe. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zwebgpu.h>
#include <zeroos/desktop/zwgpu_wgsl.h>

#define ZGPU_REC_SIZE 64u
#define ZGPU_REC_VERSION 1u
#define ZGPU_REC_WORDS 12u

#define ZGPU_OP_WRITE 1u
#define ZGPU_OP_COPY 2u
#define ZGPU_OP_DISPATCH 3u
#define ZGPU_OP_DESTROY 4u
#define ZGPU_OP_FENCE 5u

#define ZGPU_MAX_RECS 256u
#define ZGPU_BLOB_BYTES 16384u
#define ZGPU_MAX_PROGS 4u
#define ZGPU_FENCE_RING 64u

#define ZGPU_FENCE_PENDING 1
#define ZGPU_FENCE_DONE 2
#define ZGPU_FENCE_FAILED 3

struct zgpu_op {
    uint16_t op;
    uint32_t seq;
    uint32_t w[ZGPU_REC_WORDS];
};

/* Encodes one record.  -ZD_EINVAL for an unknown op or a nonzero unused word. */
int zgpu_rec_encode(uint8_t rec[ZGPU_REC_SIZE], uint32_t seq, const struct zgpu_op *op);
/* Checks magic, version, checksum, op, unused words, and that seq equals
 * expect_seq.  -ZD_EINVAL on any mismatch; out is filled only on success. */
int zgpu_rec_decode(const uint8_t rec[ZGPU_REC_SIZE], uint32_t expect_seq, struct zgpu_op *out);

struct zgpu_slot {
    struct zwgpu_buffer buf;
    uint32_t gen;
    uint8_t used;
    uint8_t pending_destroy; /* DESTROY recorded but not replayed */
};

struct zgpu_proc {
    struct zwgpu_device dev;
    struct zgpu_slot slots[ZWGPU_MAX_BUFFERS];
    struct zwgpu_wgsl_prog progs[ZGPU_MAX_PROGS];
    uint8_t prog_used[ZGPU_MAX_PROGS];
    uint8_t rec[ZGPU_MAX_RECS][ZGPU_REC_SIZE];
    uint32_t nrec;      /* records in the batch */
    uint32_t nreplayed; /* records of the batch already replayed */
    uint32_t batch_seq; /* seq of record 0 of the batch */
    uint32_t next_seq;
    uint8_t blob[ZGPU_BLOB_BYTES];
    uint32_t blob_used;
    uint32_t next_fence;
    uint8_t fence_state[ZGPU_FENCE_RING];
    uint32_t fence_value[ZGPU_FENCE_RING];
    int last_error;     /* 0, or the error of the last failed batch */
    uint32_t last_seq;  /* seq of the record that failed */
};

int zgpu_proc_init(struct zgpu_proc *p);

/* Immediate: creates a buffer over caller storage (see zwgpu_buffer_create).
 * *handle is set on success.  -ZD_ENOSPC when no slot is free. */
int zgpu_proc_buffer_create(struct zgpu_proc *p, uint8_t *data, uint32_t size, uint32_t usage, uint32_t *handle);

/* Immediate: compiles a WGSL program into a free program slot.  err is
 * required.  *id is set on success. */
int zgpu_proc_program_create(struct zgpu_proc *p, const char *src, size_t len, uint32_t *id,
                             struct zwgpu_wgsl_error *err);

/* Recorded commands.  Validation here is early; replay checks again.  Each
 * returns -ZD_ENOSPC when the log or blob pool is full, and -ZD_EINVAL for a bad
 * handle or argument. */
int zgpu_proc_write(struct zgpu_proc *p, uint32_t buf, uint32_t offset, const uint8_t *src, uint32_t len);
int zgpu_proc_copy(struct zgpu_proc *p, uint32_t src, uint32_t soff, uint32_t dst, uint32_t doff, uint32_t len);
int zgpu_proc_dispatch(struct zgpu_proc *p, uint32_t prog, uint32_t gx, uint32_t gy, uint32_t gz,
                       const uint32_t *bufs, uint32_t nbufs);
int zgpu_proc_destroy(struct zgpu_proc *p, uint32_t buf);
/* Inserts a fence after the commands recorded so far; *value is its value. */
int zgpu_proc_fence(struct zgpu_proc *p, uint32_t *value);

/* Replays the batch in order.  Returns 0, or the error of the first failing
 * record; that record and the rest of the batch are discarded. */
int zgpu_proc_submit(struct zgpu_proc *p);

/* Returns ZGPU_FENCE_PENDING, _DONE or _FAILED; -ZD_EINVAL for a value not
 * yet inserted, -ZD_EOVERFLOW for a retired value. */
int zgpu_proc_fence_status(const struct zgpu_proc *p, uint32_t value);
/* Submits if the fence is pending.  0 when DONE; -ZD_ESTATE when FAILED or
 * still pending; the status error otherwise. */
int zgpu_proc_fence_wait(struct zgpu_proc *p, uint32_t value);

/* Reads a buffer's storage.  -ZD_ESTATE while any record is pending. */
int zgpu_proc_buffer_data(struct zgpu_proc *p, uint32_t buf, uint8_t **out);

#endif
