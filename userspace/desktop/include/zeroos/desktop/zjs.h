/* ZBrowser JavaScript engine — REAL working core.
 * Lexer -> single-pass Pratt parser -> bytecode -> stack VM.
 * Freestanding C11, zero-heap, fixed pools. */
#ifndef ZEROOS_DESKTOP_ZJS_H
#define ZEROOS_DESKTOP_ZJS_H

#include <stdint.h>
#include <zeroos/desktop/common.h>

#define ZJS_SRC_MAX      65536u
#define ZJS_STRINGS      32768
#define ZJS_STR_ARENA    8388608u
#define ZJS_OBJECTS      256
#define ZJS_PROPS       24      /* per object (DOM wrappers use ~15) */
#define ZJS_SHAPES       128    /* hidden classes (shared prop layouts) */
#define ZJS_IC           48     /* monomorphic inline-cache slots */
#define ZJS_GLOBALS      128
#define ZJS_ARR_ARENA    131072
#define ZJS_CODE_ARENA   32768u
#define ZJS_STACK        2048
#define ZJS_FRAMES       256
#define ZJS_JIT_THRESHOLD 4u   /* calls before tier-2 (baseline) promotion */
#define ZJS_JIT_HOT_THRESHOLD 24u /* calls before type-specialized recompile */
#define ZJS_FB_ARGS        8   /* type-feedback arity cap */
#define ZJS_LOCALS       64
#define ZJS_NATIVES      96
#define ZJS_PRINT_CAP    512

enum zjs_type {
    ZJS_T_UNDEFINED = 0,
    ZJS_T_NULL,
    ZJS_T_BOOL,
    ZJS_T_NUMBER,
    ZJS_T_STRING,
    ZJS_T_OBJECT,
    ZJS_T_FUNCTION,
    ZJS_T_NATIVE,
    ZJS_T_ARRAY,
    ZJS_T_BMETHOD /* builtin method value: u.obj = enum zjs_bm id, receiver
                  * travels in the call's this-slot */
};

/* builtin methods exposed on string/array/object values */
enum zjs_bm {
    ZJS_BM_NONE = 0,
    ZJS_BM_STR_TOUPPER, ZJS_BM_STR_TOLOWER, ZJS_BM_STR_CHARAT,
    ZJS_BM_STR_CHARCODEAT, ZJS_BM_STR_INDEXOF, ZJS_BM_STR_SUBSTRING,
    ZJS_BM_STR_SUBSTR, ZJS_BM_STR_SLICE, ZJS_BM_STR_SPLIT,
    ZJS_BM_STR_REPLACE, ZJS_BM_STR_TRIM, ZJS_BM_STR_CONCAT,
    ZJS_BM_ARR_PUSH, ZJS_BM_ARR_POP, ZJS_BM_ARR_JOIN, ZJS_BM_ARR_INDEXOF,
    ZJS_BM_ARR_SLICE, ZJS_BM_ARR_SHIFT, ZJS_BM_ARR_CONCAT,
    ZJS_BM_ARR_SORT, ZJS_BM_OBJ_HASOWN
};

struct zjs_val {
    uint8_t type;
    uint8_t _pad[7];
    union {
        double number;
        uint32_t boolean;
        uint32_t str;
        uint32_t obj;
    } u;
};

enum zjs_op {
    ZJS_OP_NOP = 0,
    ZJS_OP_PUSH_UNDEF, ZJS_OP_PUSH_NULL, ZJS_OP_PUSH_TRUE,
    ZJS_OP_PUSH_FALSE, ZJS_OP_PUSH_NUM, ZJS_OP_PUSH_STR,
    ZJS_OP_POP, ZJS_OP_DUP, ZJS_OP_DUP2, ZJS_OP_SWAP,
    ZJS_OP_GET_THIS,
    ZJS_OP_ADD, ZJS_OP_SUB, ZJS_OP_MUL, ZJS_OP_DIV, ZJS_OP_MOD,
    ZJS_OP_EQ, ZJS_OP_NE, ZJS_OP_LT, ZJS_OP_LE, ZJS_OP_GT, ZJS_OP_GE,
    ZJS_OP_NOT, ZJS_OP_NEG,
    ZJS_OP_JMP, ZJS_OP_JMP_IF_FALSE, ZJS_OP_JMP_IF_TRUE,
    ZJS_OP_JMP_IF_FALSE_KEEP, ZJS_OP_JMP_IF_TRUE_KEEP,
    ZJS_OP_CALL, ZJS_OP_CALL_NEW, ZJS_OP_RET,
    ZJS_OP_GET_LOCAL, ZJS_OP_SET_LOCAL,
    ZJS_OP_GET_GLOBAL, ZJS_OP_SET_GLOBAL,
    ZJS_OP_GET_PROP, ZJS_OP_SET_PROP,
    ZJS_OP_GET_ELEM, ZJS_OP_SET_ELEM,
    ZJS_OP_NEW_OBJECT, ZJS_OP_NEW_ARRAY,
    ZJS_OP_PUSH_FUNC,           /* u32 code_off, arity, locals, code_end */
    ZJS_OP_HALT,
    ZJS_OP_COUNT
};

struct zjs_frame {
    uint32_t ip, base, code_end;
    uint8_t is_new;            /* frame created by `new` */
};

struct zjs; /* forward: natives reference the engine */

/* hidden class: the ordered own-property name list of a family of
 * objects that grew their properties in the same order */
struct zjs_shape {
    uint8_t count;
    uint8_t pad[3];
    uint32_t parent;           /* shape before the last property, 0xFFFF root */
    uint32_t names[ZJS_PROPS];
};

/* monomorphic inline cache slot: cached (shape -> prop index) */
struct zjs_ic {
    uint32_t name;
    uint16_t shape;
    uint16_t idx;
};

struct zjs_obj {
    uint8_t kind;              /* OBJECT / FUNCTION / NATIVE / ARRAY */
    uint8_t used;
    uint16_t prop_count;
    uint16_t shape;            /* hidden-class id (invariant: props[i].name
                                * == shapes[shape].names[i]) */
    uint16_t pad_shape;
    uint32_t code_off, arity, locals;
    uint32_t code_end;         /* bytecode extent for JIT */
    int32_t native;
    uint32_t call_count;       /* hot-call counter for tier promotion */
    int32_t jit_off;           /* native offset in jit buffer, -1 = none */
    uint8_t fb_sig[ZJS_FB_ARGS]; /* observed arg types: 0 none, type+1 */
    uint8_t fb_mono;           /* 1 = all observations agree so far */
    uint8_t tier;              /* 0 interp, 1 baseline native, 2 specialized */
    uint8_t fb_pad[2];
    uint32_t proto;            /* prototype obj idx, UINT32_MAX = none */
    uint32_t arr_off, arr_len;
    struct {
        uint32_t name;         /* string idx */
        struct zjs_val value;
    } props[ZJS_PROPS];
};

struct zjs_native {
    uint32_t name;
    int32_t used;
    struct zjs_val (*fn)(struct zjs *j, const struct zjs_val *args,
                         uint32_t argc);
};

struct zjs_global {
    uint32_t name;
    struct zjs_val value;
    uint8_t used;
};

struct zjs_stats {
    uint32_t lex_tokens, bytecode_ops, vm_ops, calls, errors;
    uint32_t jit_compiles, jit_entries, jit_slowcalls;
    uint32_t ic_hits, ic_misses;
    uint32_t jit_hot_compiles, jit_deopts, jit_cfi_rejects, fb_poly;
};

struct zjs {
    char src[ZJS_SRC_MAX];
    uint32_t src_len, pos, line;
    uint32_t str_off[ZJS_STRINGS];
    uint16_t str_len[ZJS_STRINGS];
    char str_arena[ZJS_STR_ARENA];
    uint32_t str_count, str_used;
    double numbers[2048];
    uint32_t number_count;
    uint8_t code[ZJS_CODE_ARENA];
    uint32_t code_len;
    struct zjs_val stack[ZJS_STACK];
    uint32_t sp;
    struct zjs_frame frames[ZJS_FRAMES];
    uint32_t frame_count;
    struct zjs_obj objects[ZJS_OBJECTS];
    uint32_t obj_count;
    struct zjs_shape shapes[ZJS_SHAPES];
    uint16_t shape_count;
    struct zjs_ic ic[ZJS_IC];
    struct zjs_val arr_arena[ZJS_ARR_ARENA];
    uint32_t arr_used;
    struct zjs_global globals[ZJS_GLOBALS];
    struct zjs_native natives[ZJS_NATIVES];
    uint32_t native_count;
    char print[ZJS_PRINT_CAP];
    uint32_t print_len;
    struct zjs_stats stats;
    int last_error;
    int intern_oom;   /* string/array pool exhausted during this run */
    /* baseline JIT (tier 2): host-supplied executable arena */
    uint8_t *jit_code;
    uint32_t jit_cap, jit_used;
    int jit_force_interp;      /* A/B testing + fallback */
    int jit_deopt;             /* set by specialized-code guard exit */
    uint32_t jit_ent[32];      /* CFI: valid native entry offsets */
    uint64_t jit_blind;        /* constant-blinding key (per engine) */
    uint64_t jit_rnd;          /* layout-randomization PRNG state */
    uint8_t jit_nent;
};

typedef struct zjs_val (*zjs_native_fn)(struct zjs *j,
                                        const struct zjs_val *args,
                                        uint32_t argc);

void zjs_init(struct zjs *j);
int zjs_load(struct zjs *j, const char *src, uint32_t len);
int zjs_intern(struct zjs *j, const char *s, uint32_t len);

/* Register a host function under `name`.  0 / -ZD_ENOSPC. */
/* Dispatch a builtin method call (internal to the VM). */
struct zjs_val zjs_builtin_method(struct zjs *j, uint32_t meth,
                                 struct zjs_val this_val,
                                 const struct zjs_val *args, uint32_t argc);

int zjs_register_native(struct zjs *j, const char *name, zjs_native_fn fn);

/* Host-side value construction (JSON parsers, DOM wrappers, ...). */
struct zjs_val zjs_new_object(struct zjs *j);
struct zjs_val zjs_new_array(struct zjs *j);
/* Set a named property on an object value; returns 0 or <0. */
int zjs_obj_set(struct zjs *j, struct zjs_val obj, const char *name,
                struct zjs_val v);
/* Append to an array value; returns 0 or <0. */
int zjs_arr_push(struct zjs *j, struct zjs_val arr, struct zjs_val v);
/* String value from C text (NULL-safe, capped). */
struct zjs_val zjs_str_val(struct zjs *j, const char *s);
/* Read side (JSON.stringify, debugging, ...). */
uint32_t zjs_arr_len(struct zjs *j, struct zjs_val arr);
struct zjs_val zjs_arr_get(struct zjs *j, struct zjs_val arr, uint32_t i);
uint32_t zjs_obj_nprops(struct zjs *j, struct zjs_val obj);
int zjs_obj_prop_at(struct zjs *j, struct zjs_val obj, uint32_t i,
                    char *name_out, uint32_t cap, struct zjs_val *val_out);
/* Render any value as text into out (NUL-terminated, capped). */
int zjs_val_as_str(struct zjs *j, struct zjs_val v, char *out, uint32_t cap);

/* Compile + run `src`.  `result` gets the completion value (last
 * expression / return of top-level code).  0, or -ZD_EINVAL syntax /
 * -ZD_EBUSY runtime error (j->last_error). */
int zjs_eval(struct zjs *j, const char *src, uint32_t len,
             struct zjs_val *result);
int zjs_get_global(struct zjs *j, const char *name, struct zjs_val *out);
int zjs_set_global(struct zjs *j, const char *name, struct zjs_val v);

/* truthiness + to-number helpers (shared with natives/tests) */
int zjs_truthy(struct zjs_val v);
double zjs_number(struct zjs *j, struct zjs_val v);

/* ---- baseline JIT (tier 2): bytecode -> x86-64 ---- */
/* Attach an executable arena.  `exec_buf` must be writable AND
 * executable memory of `cap` bytes supplied by the host (ZEROOS
 * maps it, hosted tests mmap it).  Compiled code is invalidated on
 * every zjs_eval.  0 / -ZD_EINVAL. */
int zjs_jit_init(struct zjs *j, void *exec_buf, uint32_t cap);
/* Seed the JIT's constant-blinding key + layout PRNG. Call before the
 * first compile for a per-run key; tests seed explicitly. */
void zjs_jit_seed(struct zjs *j, uint64_t seed);
void zjs_jit_invalidate(struct zjs *j);       /* drop all native code */
/* Compile bytecode [code_off, code_end) into the arena.  0, or
 * -ZD_ENOSPC (arena full) / -ZD_EINVAL.  Internal use + tests. */
int zjs_jit_compile(struct zjs *j, uint32_t code_off, uint32_t code_end,
                    int32_t *native_off);
/* Type-specialized recompile of a hot function body (tier 3): argument
 * type guards with a deopt exit, unchecked numeric fast paths for
 * typed slots.  0 / -ZD_ENOSPC (stays on the baseline tier). */
int zjs_jit_compile_hot(struct zjs *j, const struct zjs_obj *f,
                        int32_t *native_off);
/* CFI: 1 iff `off` is a registered entry point of the live arena. */
int zjs_jit_valid_entry(const struct zjs *j, int32_t off);
typedef void (*zjs_jit_fn)(struct zjs *j, struct zjs_val *result);

/* engine-side primitives shared by the VM and JIT slow paths */
struct zjs_val zjs_vm_binop(struct zjs *j, uint8_t op,
                            struct zjs_val a, struct zjs_val b);
/* stack: [this, callee, args...] ; runs callee (native if compiled,
 * else interpreted); leaves the call result as one value.  0 / err. */
int zjs_vm_call(struct zjs *j, uint32_t argc, int is_new,
                struct zjs_val *result);

/* JIT slow-path helpers: `top` = one past the stack top (j->sp is
 * synced to it around every helper call).  Implement the exact VM
 * semantics of the corresponding opcodes. */
void zjs_jh_binop(struct zjs *j, struct zjs_val *top, uint8_t op);
void zjs_jh_neg(struct zjs *j, struct zjs_val *top);
void zjs_jh_not(struct zjs *j, struct zjs_val *top);
int zjs_jh_truthy(struct zjs *j, struct zjs_val *slot);
void zjs_jh_get_global(struct zjs *j, struct zjs_val *top, uint32_t name);
void zjs_jh_set_global(struct zjs *j, struct zjs_val *top, uint32_t name);
void zjs_jh_get_prop(struct zjs *j, struct zjs_val *top, uint32_t name);
void zjs_jh_set_prop(struct zjs *j, struct zjs_val *top, uint32_t name);
/* IC-aware variants: `slot` indexes j->ic[]; the slow path records
 * (shape, prop index) for the JIT's next guarded fast path. */
void zjs_jh_get_prop_ic(struct zjs *j, struct zjs_val *top, uint32_t name,
                        uint32_t slot);
void zjs_jh_set_prop_ic(struct zjs *j, struct zjs_val *top, uint32_t name,
                        uint32_t slot);
void zjs_jh_get_elem(struct zjs *j, struct zjs_val *top);
void zjs_jh_set_elem(struct zjs *j, struct zjs_val *top);
void zjs_jh_new_object(struct zjs *j, struct zjs_val *top);
void zjs_jh_new_array(struct zjs *j, struct zjs_val *top);
void zjs_jh_push_func(struct zjs *j, struct zjs_val *top,
                      uint32_t code_off, uint32_t arity,
                      uint32_t locals, uint32_t code_end);
void zjs_jh_call(struct zjs *j, struct zjs_val *top,
                 uint32_t argc, int is_new);
void zjs_jh_get_this(struct zjs *j, struct zjs_val *top);

/* ---- lexer ---- */
enum zjs_tok {
    ZJS_TOK_EOF = 0, ZJS_TOK_ERROR,
    ZJS_TOK_NUM, ZJS_TOK_STR, ZJS_TOK_IDENT,
    ZJS_TOK_LP, ZJS_TOK_RP, ZJS_TOK_LB, ZJS_TOK_RB,
    ZJS_TOK_LBR, ZJS_TOK_RBR, ZJS_TOK_SEMI, ZJS_TOK_COMMA, ZJS_TOK_DOT,
    ZJS_TOK_PLUS, ZJS_TOK_MINUS, ZJS_TOK_STAR, ZJS_TOK_SLASH, ZJS_TOK_MOD,
    ZJS_TOK_ASSIGN, ZJS_TOK_EQ, ZJS_TOK_NE, ZJS_TOK_LT, ZJS_TOK_LE,
    ZJS_TOK_GT, ZJS_TOK_GE, ZJS_TOK_NOT, ZJS_TOK_AND, ZJS_TOK_OR,
    ZJS_TOK_INC, ZJS_TOK_DEC, ZJS_TOK_PLUS_ASSIGN, ZJS_TOK_MINUS_ASSIGN,
    ZJS_TOK_COLON, ZJS_TOK_QUESTION,
    ZJS_TOK_KW_VAR, ZJS_TOK_KW_LET, ZJS_TOK_KW_CONST,
    ZJS_TOK_KW_IF, ZJS_TOK_KW_ELSE, ZJS_TOK_KW_WHILE, ZJS_TOK_KW_FOR,
    ZJS_TOK_KW_FUNCTION, ZJS_TOK_KW_RETURN, ZJS_TOK_KW_TRUE,
    ZJS_TOK_KW_FALSE, ZJS_TOK_KW_NULL, ZJS_TOK_KW_UNDEF,
    ZJS_TOK_KW_CLASS, ZJS_TOK_KW_NEW, ZJS_TOK_KW_THIS,
    ZJS_TOK_KW_BREAK, ZJS_TOK_KW_CONTINUE
};

struct zjs_token {
    uint16_t kind;
    uint32_t start, len, str_idx;
    double number;
};

int zjs_next(struct zjs *j, struct zjs_token *tok);
int zjs_peek(struct zjs *j, struct zjs_token *tok);

#endif /* ZEROOS_DESKTOP_ZJS_H */
