#ifndef ZEROOS_DESKTOP_ZWGPU_WGSL_H
#define ZEROOS_DESKTOP_ZWGPU_WGSL_H

/* WGSL compute subset for zwebgpu (Sprint 5 section 6).  One entry point:
 *
 *   @group(G) @binding(B) var<storage, read_write> name: array<T>;   (or <storage> = read)
 *   @compute @workgroup_size(X[, Y[, Z]])
 *   fn main(@builtin(global_invocation_id) id: vec3<u32>, ...) { body }
 *
 * T is f32, u32 or i32.  Builtins: global_invocation_id, local_invocation_id
 * and workgroup_id (vec3<u32>, read by .x .y .z).  Statements: let, var (with
 * optional type), assignment and = += -= *= /= ++ --, indexed storage
 * assignment, if/else, for (init; cond; update), break, continue, return, and
 * nested blocks.  Expressions: literals (abstract int and float, u and i and f
 * suffixes, true, false), the operators ! ~ - (unary), * / % + - << >>
 * < <= > >= == != & | ^ && ||, indexing storage arrays, .x .y .z on builtins,
 * f32() u32() i32() conversions, min max abs, and arrayLength(&name).
 *
 * Types are checked at compile time (zwgpu_wgsl_compile fails with a position).
 * Not supported: other functions, structs, vectors except the builtins, const
 * declarations, loops other than for, while, switch, pointers, atomics,
 * workgroup memory, and barriers.  Bitwise and comparison operators are not
 * checked for the WGSL rule that mixing them needs parentheses; programs that
 * the WGSL spec accepts behave the same.
 *
 * Semantics:
 *  - Integer division by zero yields the dividend (x / 0 = x, x % 0 = 0);
 *    i32 overflow for MIN / -1 yields MIN and MIN % -1 yields 0.  Shift counts
 *    use the low 5 bits.  Integer arithmetic wraps.
 *  - Float to integer conversion truncates toward zero and saturates; NaN
 *    converts to 0.
 *  - A storage read out of bounds yields 0 and a write out of bounds is
 *    dropped.  Both are counted in oob_count.
 *  - Each invocation may run at most ZWGPU_WGSL_MAX_STEPS evaluation steps.
 *    A dispatch that exceeds it stops and returns -ZD_EOVERFLOW.
 *  - Invocations run in order (x fastest), one at a time.
 *
 * The program struct is large: keep it static.  Compile is not reentrant.
 * Nothing here allocates. */

#include <zeroos/desktop/common.h>

#define ZWGPU_WGSL_MAX_NODES 1024
#define ZWGPU_WGSL_MAX_LOCALS 64
#define ZWGPU_WGSL_MAX_BINDINGS 8
#define ZWGPU_WGSL_MAX_SYMS 128
#define ZWGPU_WGSL_MAX_STEPS 65536u
#define ZWGPU_WGSL_ERR_MSG 80
#define ZWGPU_WGSL_MAX_WG_THREADS 256u

/* value types */
#define ZWGPU_WT_BOOL 1
#define ZWGPU_WT_I32 2
#define ZWGPU_WT_U32 3
#define ZWGPU_WT_F32 4

struct zwgpu_wgsl_error {
    uint32_t line, col; /* 1-based */
    char msg[ZWGPU_WGSL_ERR_MSG];
};

struct zwgpu_wgsl_node {
    uint8_t kind, op, ty, flags;
    uint8_t comp, optype;
    uint32_t lit;
    int32_t a, b, c, d, next;
    uint32_t idx;
};

struct zwgpu_wgsl_binfo {
    uint32_t group, binding;
    uint8_t elem; /* ZWGPU_WT_* */
    uint8_t read_only;
};

/* A storage buffer handed to zwgpu_wgsl_dispatch. */
struct zwgpu_wgsl_bind {
    uint32_t group, binding;
    uint8_t *data;
    uint32_t size; /* bytes, a multiple of 4 */
};

struct zwgpu_wgsl_prog {
    int ok;               /* set by a successful compile */
    uint32_t wg[3];       /* @workgroup_size */
    uint32_t nbind;
    struct zwgpu_wgsl_binfo bind[ZWGPU_WGSL_MAX_BINDINGS];
    uint32_t nnodes;
    struct zwgpu_wgsl_node nodes[ZWGPU_WGSL_MAX_NODES];
    int32_t body;         /* entry block */
    uint32_t nlocal;
    uint32_t locals[ZWGPU_WGSL_MAX_LOCALS];
    uint64_t oob_count;   /* out-of-bounds storage accesses since compile */
    /* run state, set by dispatch */
    uint32_t ids[3][3];   /* [builtin][component]: global, local, workgroup */
    uint8_t *rt_data[ZWGPU_WGSL_MAX_BINDINGS];
    uint32_t rt_len[ZWGPU_WGSL_MAX_BINDINGS]; /* elements */
    uint32_t steps;
    int trap;
};

/* Returns 0 with prog ready to dispatch.  err is filled on any failure. */
int zwgpu_wgsl_compile(struct zwgpu_wgsl_prog *p, const char *src, size_t len, struct zwgpu_wgsl_error *err);
/* Runs the entry point over gx * gy * gz workgroups.  Each binding of the
 * program must be present in binds (matched by group and binding), or the
 * dispatch fails with -ZD_ENOENT.  Returns -ZD_EINVAL for a group count over 65535,
 * -ZD_ESTATE for an uncompiled program, -ZD_EOVERFLOW when an invocation runs out of steps. */
int zwgpu_wgsl_dispatch(struct zwgpu_wgsl_prog *p, const struct zwgpu_wgsl_bind *binds, uint32_t nbinds,
                        uint32_t gx, uint32_t gy, uint32_t gz);

#endif
