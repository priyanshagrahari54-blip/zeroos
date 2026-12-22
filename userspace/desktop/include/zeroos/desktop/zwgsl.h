#ifndef ZEROOS_DESKTOP_ZWGSL_H
#define ZEROOS_DESKTOP_ZWGSL_H

/* GLSL ES 3.00 shader front end (lexer, parser, type checker) for the subset
 * that WebGL2 content uses in simple programs.  This is a checker, not a code
 * generator: a successful check says the shader is well formed for the subset
 * and reports its interface, and a failure reports the first error.
 *
 * Supported: #version 300 es as the first line; precision statements; in, out
 * and uniform globals (layout(location = N) on in and out); const; bool, int, float,
 * vec2..vec4; user functions (defined before use, no recursion, up to 4
 * parameters); void main(); if/else, return, discard (fragment only); local
 * declarations; the operators + - * / < > <= >= == != && || ! and unary -, +;
 * swizzles (xyzw, rgba, stpq); constructors; and the built-ins sin, cos, sqrt,
 * abs, floor, fract, normalize, min, max, dot, length.
 *
 * Not supported (rejected with an error, never silently accepted): other
 * preprocessor lines, matrices, samplers, arrays, structs, ternary, loops,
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

#endif
