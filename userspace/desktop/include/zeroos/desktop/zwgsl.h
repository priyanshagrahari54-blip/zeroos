#ifndef ZEROOS_DESKTOP_ZWGSL_H
#define ZEROOS_DESKTOP_ZWGSL_H

/* GLSL ES 3.00 shader front end (lexer, parser, type checker) and an
 * interpreter for the subset that WebGL2 content uses in simple programs.
 * zwgsl_check says whether a shader is well formed and reports its interface;
 * zwgsl_compile does the same and then runs it (see the executor section).
 *
 * Supported: #version 300 es as the first line; precision statements; in, out
 * and uniform globals (layout(location = N) on in and out); const; bool, int, float,
 * vec2..vec4; uniform sampler2D (uniform globals only); user functions (defined before use, no recursion, up to 4
 * parameters); void main(); if/else, return, discard (fragment only); local
 * declarations; the operators + - * / < > <= >= == != && || ! and unary -, +;
 * swizzles (xyzw, rgba, stpq); constructors; and the built-ins sin, cos, sqrt,
 * abs, floor, fract, normalize, min, max, dot, length, texture (sampler2D, vec2).
 *
 * Not supported (rejected with an error, never silently accepted): other
 * preprocessor lines, matrices, arrays, structs, ternary, loops,
 * break/continue, ++/--, bitwise operators, uint, and numeric suffixes (f, u).  Initialisers are type-checked but not constant-folded,
 * so a const is not checked to have a constant initialiser.
 *
 * Built-ins: gl_Position (vertex, writable) and gl_FragCoord (fragment,
 * read-only) are the only ones.
 *
 * Fragment shaders must declare a float default precision before the first
 * float (ES 3.00 section 4.5.3).  Expression nesting is bounded by
 * ZWGSL_MAX_NEST, so the parser's stack use is bounded.  Symbols and functions
 * live in fixed pools (no heap). */

#include <zeroos/desktop/common.h>

#define ZWGSL_STAGE_VERTEX 0
#define ZWGSL_STAGE_FRAGMENT 1
#define ZWGSL_ERR_MSG 80
#define ZWGSL_MAX_NEST 64
#define ZWGSL_MAX_SYMS 128
#define ZWGSL_MAX_FUNCS 16

struct zwgsl_info {
    uint32_t inputs;    /* in globals */
    uint32_t outputs;   /* out globals */
    uint32_t uniforms;  /* uniform globals */
    uint32_t functions; /* defined functions, including main */
    int has_main;
};

struct zwgsl_error {
    uint32_t line, col; /* 1-based; 0, 0 for errors not tied to a token */
    char msg[ZWGSL_ERR_MSG];
};

/* Not reentrant: the parser state is static, so run one check at a time. */
/* Returns 0 when the source is accepted.  Returns -ZD_EINVAL with err filled
 * for a source error, or -ZD_ENOSPC when a pool or nesting limit is hit. */
int zwgsl_check(const char *src, size_t len, int stage, struct zwgsl_info *info,
                struct zwgsl_error *err);

/* ---- executor -----------------------------------------------------------
 * zwgsl_compile checks the source with zwgsl_check, then builds an AST in a
 * fixed node pool and zwgsl_run interprets it.  Everything the checker accepts
 * is executed: locals, globals (uniform, in, out, const), user functions (no
 * recursion), if/else, return, discard, swizzles and swizzle assignment,
 * constructors, and the built-ins above.
 *
 * Values are floats.  int and bool values are stored as floats; int division
 * truncates toward zero.  Division by zero yields 0 (GLSL leaves it undefined).
 * discard ends the current statement and then the run; the rest of the
 * expression being evaluated when discard runs still completes.  Every
 * variable has its own slot, so the interpreter needs no call stack.
 *
 * Caller-owned storage: struct zwgsl_prog is large (about 120 KB), keep it
 * static.  Not reentrant: zwgsl_compile uses static parser state. */

#define ZWGSL_MAX_SLOTS 256
#define ZWGSL_MAX_NODES 2048
#define ZWGSL_MAX_VARS 32
#define ZWGSL_VAR_IN 0
#define ZWGSL_VAR_OUT 1
#define ZWGSL_VAR_UNIFORM 2

struct zwgsl_val {
    int32_t ty;   /* TY_* from zwgsl.c: bool, int, float, vec2..vec4 */
    float v[4];
};

struct zwgsl_node {
    uint8_t kind, op, nswz;
    uint8_t swz[4];
    int32_t ty, a, b, c, first, next;
    float lit[4];
};

struct zwgsl_fn {
    int32_t body;
    int32_t np;
    int32_t pslot[4];
    int32_t ret;
};

struct zwgsl_var {
    char name[32];
    uint32_t nlen;
    int32_t slot;
    int32_t kind; /* ZWGSL_VAR_* */
};

/* Texture fetch hook.  texture(s, uv) calls it with the sampler's unit (the
 * value the caller set with zwgsl_var_set on the sampler, 0 by default), and
 * the coordinates; it writes the RGBA result to out. */
typedef void (*zwgsl_tex_fn)(void *ctx, int unit, float s, float t, float out[4]);

struct zwgsl_prog {
    zwgsl_tex_fn tex_fn; /* NULL: texture() returns (0, 0, 0, 0) */
    void *tex_ctx;
    int32_t stage;
    int32_t main_fn; /* -1 until main is compiled */
    int32_t init;    /* global initialiser statements, -1 when none */
    struct zwgsl_val slots[ZWGSL_MAX_SLOTS];
    uint32_t nslots;
    struct zwgsl_node nodes[ZWGSL_MAX_NODES];
    uint32_t nnodes;
    struct zwgsl_fn fns[ZWGSL_MAX_FUNCS];
    uint32_t nfn;
    struct zwgsl_var vars[ZWGSL_MAX_VARS];
    uint32_t nvar;
    struct zwgsl_val ret;
    int32_t flow;      /* 0 running, 1 returned, 2 discarded */
    int32_t discarded;
};

/* Checks and compiles.  Returns 0, or the zwgsl_check error. */
int zwgsl_compile(struct zwgsl_prog *p, const char *src, size_t len, int stage,
                  struct zwgsl_error *err);
/* Index of a declared in, out or uniform variable (or gl_Position /
 * gl_FragCoord), or -1. */
int zwgsl_var_find(const struct zwgsl_prog *p, const char *name, size_t len);
/* Sets an in or uniform variable.  n must equal its component count (1 for
 * scalars).  -ZD_EINVAL for an out variable or a wrong count. */
int zwgsl_var_set(struct zwgsl_prog *p, int var, const float *v, int n);
/* Component count of a variable (1 for scalars, 2..4 for vectors), or 0 for
 * a bad index. */
int zwgsl_var_components(const struct zwgsl_prog *p, int var);
/* Reads any variable; *n receives its component count. */
int zwgsl_var_get(const struct zwgsl_prog *p, int var, float *v, int *n);
/* Runs global initialisers, then main().  -ZD_EINVAL without main. */
int zwgsl_run(struct zwgsl_prog *p);
int zwgsl_discarded(const struct zwgsl_prog *p);
/* Sets the texture() hook; set it after zwgsl_compile, which clears the program. */
void zwgsl_set_texture_fn(struct zwgsl_prog *p, zwgsl_tex_fn fn, void *ctx);

#endif
