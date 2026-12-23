/* zwasm — WebAssembly 2.0 runtime for ZEROOS (decoder + interpreter).
 *
 * Fixed-capacity by convention: the module decode writes into caller
 * provided / statically sized tables, linear memory comes from the host
 * (like the zjs JIT arena).  The value model shares the JS engine's
 * reference world: externref values are handles into the engine's
 * object/value space (shared IR for interop), funcref points at module
 * functions.
 *
 * Feature set (WASM 2.0): full core numeric i32/i64/f32/f64, structured
 * control flow (block/loop/if/br/br_table/return/call/call_indirect),
 * locals/globals, full load/store + bulk memory, reference types
 * (funcref/externref, tables), SIMD v128 arithmetic/bitwise/lane ops,
 * threads (shared memory, atomics, wait/notify, fence).
 */
#ifndef ZEROOS_DESKTOP_ZWASM_H
#define ZEROOS_DESKTOP_ZWASM_H

#include <zeroos/desktop/common.h>

/* ---- limits (fixed capacity, no heap) ---- */
#define ZW_MAX_TYPES     32
#define ZW_MAX_FUNCS     96    /* imported + defined */
#define ZW_MAX_PARAMS    16
#define ZW_MAX_RESULTS   4
#define ZW_MAX_LOCALS    64
#define ZW_MAX_TABLES    4
#define ZW_MAX_MEMS      1
#define ZW_MAX_GLOBALS   32
#define ZW_MAX_EXPORTS   32
#define ZW_MAX_ELEMS     8
#define ZW_MAX_DATA      8
#define ZW_INS_MAX       8192  /* decoded instruction budget */
#define ZW_STACK_MAX     2048  /* value stack */
#define ZW_FRAMES_MAX    128
#define ZW_LABELS_MAX    64
#define ZW_MEM_MIN       4096u /* host memory granularity */
#define ZW_HOSTS         16

/* value kinds */
enum zw_kind {
    ZW_K_I32 = 0, ZW_K_I64, ZW_K_F32, ZW_K_F64, ZW_K_V128,
    ZW_K_FUNCREF, ZW_K_EXTERNREF, ZW_K_NONE = 255
};

struct zw_val {
    uint8_t kind;
    uint8_t pad[7];
    union {
        int32_t i32;
        uint32_t u32;
        int64_t i64;
        uint64_t u64;
        float f32;
        double f64;
        uint64_t v128[2]; /* v128.lane[0..1] little-endian lanes */
        uint32_t ref;     /* funcref: func idx | EXTERN bit; externref handle */
    } u;
};

#define ZW_REF_NULL   0xffffffffu
#define ZW_REF_EXTERN 0x80000000u /* externref tag in u.ref */

/* ---- decoded instruction (fixed width, the shared IR) ---- */
struct zw_ins {
    uint8_t op;    /* ZW_OP_* */
    uint8_t k;     /* operand/value kind for typed ops */
    uint16_t aux;  /* lane index / mem align hint / flags */
    uint32_t a;    /* imm / index / resolved target */
    uint32_t b;    /* imm hi / second index */
};

/* opcode space (internal) */
enum zw_op {
    ZW_OP_UNREACHABLE = 0, ZW_OP_NOP,
    ZW_OP_BLOCK, ZW_OP_LOOP, ZW_OP_IF, ZW_OP_ELSE, ZW_OP_END,
    ZW_OP_BR, ZW_OP_BR_IF, ZW_OP_BR_TABLE,
    ZW_OP_RETURN, ZW_OP_CALL, ZW_OP_CALL_INDIRECT,
    ZW_OP_DROP, ZW_OP_SELECT,
    ZW_OP_LOCAL_GET, ZW_OP_LOCAL_SET, ZW_OP_LOCAL_TEE,
    ZW_OP_GLOBAL_GET, ZW_OP_GLOBAL_SET,
    ZW_OP_LOAD, ZW_OP_STORE,
    ZW_OP_MEMORY_SIZE, ZW_OP_MEMORY_GROW,
    ZW_OP_MEMORY_COPY, ZW_OP_MEMORY_FILL, ZW_OP_MEMORY_INIT, ZW_OP_DATA_DROP,
    ZW_OP_CONST,
    ZW_OP_EQZ, ZW_OP_EQ, ZW_OP_NE,
    ZW_OP_LT, ZW_OP_GT, ZW_OP_LE, ZW_OP_GE,
    ZW_OP_CLZ, ZW_OP_CTZ, ZW_OP_POPCNT,
    ZW_OP_ADD, ZW_OP_SUB, ZW_OP_MUL, ZW_OP_DIV, ZW_OP_REM,
    ZW_OP_AND, ZW_OP_OR, ZW_OP_XOR, ZW_OP_SHL, ZW_OP_SHR, ZW_OP_ROTL,
    ZW_OP_ROTR,
    ZW_OP_ABS, ZW_OP_NEG, ZW_OP_CEIL, ZW_OP_FLOOR, ZW_OP_TRUNC_S,
    ZW_OP_TRUNC_U, ZW_OP_NEAREST, ZW_OP_SQRT, ZW_OP_MIN, ZW_OP_MAX,
    ZW_OP_COPYSIGN,
    ZW_OP_I32_WRAP_I64, ZW_OP_I64_EXTEND_I32,
    ZW_OP_I64_EXTEND_I32U = ZW_OP_I64_EXTEND_I32,
    ZW_OP_TRUNC_F2I, ZW_OP_CONVERT_I2F, ZW_OP_EXTEND_S,
    ZW_OP_DEMOTE, ZW_OP_PROMOTE, ZW_OP_REINTERP,
    ZW_OP_REF_NULL, ZW_OP_REF_IS_NULL, ZW_OP_REF_FUNC,
    ZW_OP_TABLE_GET, ZW_OP_TABLE_SET, ZW_OP_TABLE_SIZE,
    ZW_OP_TABLE_GROW, ZW_OP_TABLE_FILL, ZW_OP_TABLE_COPY,
    ZW_OP_TABLE_INIT, ZW_OP_ELEM_DROP,
    ZW_OP_V128_CONST,
    ZW_OP_SPLAT, ZW_OP_EXTRACT_LANE, ZW_OP_REPLACE_LANE,
    ZW_OP_V128_LOAD, ZW_OP_V128_STORE,
    ZW_OP_V128_BITOP,     /* and/or/xor/not/bitselect */
    ZW_OP_V128_SHIFT,     /* shl/shr_s/shr_u per lane kind */
    ZW_OP_V128_ARITH,     /* add/sub/mul/min/max per lane kind */
    ZW_OP_V128_COMPARE,   /* eq/ne/lt/gt/le/ge per lane kind */
    ZW_OP_V128_MISC,      /* swizzle, shuffle, narrow, abs, neg, sqrt */
    ZW_OP_V128_SHUFFLE, ZW_OP_V128_SWIZZLE,
    ZW_OP_V128_UNOP, ZW_OP_V128_BINOP, ZW_OP_V128_CMP, ZW_OP_V128_BIT,
    ZW_OP_FENCE,
    ZW_OP_ATOMIC_LOAD, ZW_OP_ATOMIC_STORE,
    ZW_OP_ATOMIC_RMW,     /* add/sub/and/or/xor/xchg/cmpxchg (k=kind) */
    ZW_OP_ATOMIC_WAIT, ZW_OP_ATOMIC_NOTIFY,
    ZW_OP__COUNT
};

/* atomic RMW sub-ops in aux */
enum zw_rmw {
    ZW_RMW_ADD = 0, ZW_RMW_SUB, ZW_RMW_AND, ZW_RMW_OR, ZW_RMW_XOR,
    ZW_RMW_XCHG, ZW_RMW_CMPXCHG
};

/* ---- module tables ---- */
struct zw_type {
    uint8_t nparams, nres;
    uint8_t params[ZW_MAX_PARAMS];
    uint8_t res[ZW_MAX_RESULTS];
};

struct zw_func {
    uint32_t type;
    uint32_t start;     /* first decoded ins (defined funcs) */
    uint32_t end;       /* one past last */
    uint16_t nlocals;
    uint8_t local_k[ZW_MAX_LOCALS]; /* kinds of declared locals */
    uint8_t is_host;
    uint32_t host_idx;  /* index into ctx hosts */
    uint8_t imported;
};

struct zw_table {
    uint8_t kind;       /* funcref / externref */
    uint32_t size;
    uint32_t max;
    uint32_t elems[256];
};

struct zw_global {
    uint8_t kind;
    uint8_t mut;
    struct zw_val val;
};

struct zw_export {
    uint32_t name;      /* offset into names[] */
    uint8_t kind;       /* 0 func, 1 table, 2 mem, 3 global */
    uint32_t idx;
};

struct zw_elem {
    uint32_t table;     /* table index */
    uint32_t offset;    /* const expr result */
    uint32_t n;
    uint32_t funcs[128];
};

struct zw_data {
    uint32_t offset;
    uint32_t len;
    const uint8_t *bytes; /* points into the original module buffer */
};

struct zwasm_module {
    struct zw_type types[ZW_MAX_TYPES];
    uint32_t ntypes;
    struct zw_func funcs[ZW_MAX_FUNCS];
    uint32_t nfuncs;
    struct zw_table tables[ZW_MAX_TABLES];
    uint32_t ntables;
    uint8_t mem_flags[ZW_MAX_MEMS]; /* bit0 = shared */
    uint32_t mem_pages[ZW_MAX_MEMS]; /* min pages (decoded) */
    uint32_t mem_max[ZW_MAX_MEMS];
    uint32_t nmems;
    struct zw_global globals[ZW_MAX_GLOBALS];
    uint32_t nglobals;
    struct zw_export exports[ZW_MAX_EXPORTS];
    uint32_t nexports;
    struct zw_elem elems[ZW_MAX_ELEMS];
    uint32_t nelems;
    struct zw_data datas[ZW_MAX_DATA];
    uint32_t ndatas;
    uint8_t shuf[32][16];                /* shuffle/const immediate bytes */
    uint8_t nshuf;
    int32_t start_fn;   /* -1 = none */
    struct zw_ins ins[ZW_INS_MAX];
    uint32_t nins;
    char names[2048];   /* export name bytes */
    uint32_t nnames;
    uint8_t has_mem;
};

/* ---- runtime ---- */
/* Host call: `args` are the callee's params; the host writes up to `nres`
 * results into `res` (may alias `args`, since results replace params on
 * the value stack).  Return 0 on success (trap otherwise). */
typedef int (*zw_host_fn)(struct zw_val *args, uint32_t argc,
                          struct zw_val *res, uint32_t nres, void *user);

struct zwasm_ctx {
    struct zwasm_module *mod;
    uint8_t *mem;             /* host-provided linear memory */
    uint32_t mem_cap;         /* bytes */
    uint32_t mem_size;        /* current bytes (multiple of page) */
    uint32_t mem_pages_cur;
    uint8_t shared;           /* memory is shared (threads) */
    struct zw_val stack[ZW_STACK_MAX];
    uint32_t sp;
    struct {
        uint32_t ret_ip;
        uint32_t base;        /* value stack base */
        uint32_t func;
        uint32_t arity;
    } frames[ZW_FRAMES_MAX];
    uint32_t nframes;
    struct {
        uint32_t kind;        /* 0 block/loop, 1 if */
        uint32_t target;      /* br target ins (loop: start) */
        uint32_t end;         /* end ins index */
        uint32_t stack_base;
        uint32_t arity;
        uint32_t is_loop;
        uint32_t has_else;
    } labels[ZW_LABELS_MAX];
    uint32_t nlabels;
    zw_host_fn hosts[ZW_HOSTS];
    void *host_user[ZW_HOSTS];
    uint32_t host_type[ZW_HOSTS];   /* type index describing the host fn */
    uint32_t nhosts;
    uint32_t stats_ops, stats_calls;
};

/* ---- API ---- */
/* Decode a wasm binary into `mod`.  0 / -ZD_EINVAL (bad or unsupported
 * module; decode is strict: unknown sections/opcodes fail closed). */
int zwasm_decode(struct zwasm_module *mod, const uint8_t *wasm,
                 uint32_t len);

/* Bind runtime: host memory + host functions.  0 / -ZD_EINVAL. */
int zwasm_init(struct zwasm_ctx *ctx, struct zwasm_module *mod,
               void *mem, uint32_t mem_cap);
int zwasm_add_host(struct zwasm_ctx *ctx, zw_host_fn fn, void *user,
                   uint32_t type_idx, uint32_t *idx_out);

/* Resolve an export by name; returns function index or -1. */
int32_t zwasm_find_func(const struct zwasm_module *mod, const char *name,
                        uint32_t namelen);

/* Run a function.  args laid out in `args` (argc values), results into
 * `res` (up to ZW_MAX_RESULTS).  0 / -ZD_E* (trap / bounds / capacity). */
int zwasm_exec(struct zwasm_ctx *ctx, uint32_t func_idx,
               const struct zw_val *args, uint32_t argc,
               struct zw_val *res, uint32_t nres);

#endif /* ZEROOS_DESKTOP_ZWASM_H */
