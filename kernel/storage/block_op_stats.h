#ifndef ZEROOS_BLOCK_OP_STATS_H
#define ZEROOS_BLOCK_OP_STATS_H

#include "../types.h"

/* Operation values are also the indices used by per-operation statistics. */
enum block_op {
    BLOCK_OP_READ=0,
    BLOCK_OP_WRITE=1,
    BLOCK_OP_FLUSH=2
};

#define BLOCK_OP_STATS_COUNT (BLOCK_OP_FLUSH+1U)

/*
 * Convert an externally supplied request operation into a statistics-array
 * index. Invalid operations must never be used as an array subscript.
 * The output remains unchanged on failure.
 */
static inline int block_op_stats_index(uint32_t op, uint32_t *index) {
    if (!index || op>=BLOCK_OP_STATS_COUNT)
        return -1;
    *index=op;
    return 0;
}

#endif
