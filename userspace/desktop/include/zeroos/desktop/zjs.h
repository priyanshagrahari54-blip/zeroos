#ifndef ZEROOS_DESKTOP_ZJS_H
#define ZEROOS_DESKTOP_ZJS_H

/* A small, bounded JavaScript-subset interpreter for the browser content
 * side.  It is a tree-walking interpreter over fixed storage: no heap, no
 * recursion deeper than ZJS_MAX_DEPTH, and a step budget that ends runaway
 * loops with ZJS_BUDGET.
 *
 * Supported:
 *   - statements: var/let declarations, assignment to a declared name,
 *     if/else (with else-if), while, blocks { }, empty statements, and
 *     expression statements; a single global scope (blocks do not scope);
 *   - values: integers (64-bit, overflow is a RangeError), strings
 *     ('...' or "..." with \n \t \r \\ \' \" \0 escapes), true, false,
 *     null, undefined;
 *   - operators: + - * / % (integer), < <= > >=, == != === !== (strict:
 *     no coercion; different types are unequal), && || (short-circuit,
 *     returning operands), ! and unary -, parentheses;
 *   - one built-in: print(a, b, ...) appends the values, separated by spaces,
 *     and a newline to the output buffer.
 *
 * Not supported (rejected with a SYNTAX or TYPE error, never guessed):
 *   functions, objects, arrays, floats, implicit coercion between types,
 *   and any other global.  Reading an undeclared name is a ReferenceError;
 *   assigning to one is a ReferenceError too (no implicit globals). */

#include <zeroos/desktop/common.h>

#define ZJS_SRC_MAX 4096
#define ZJS_NODES 384
#define ZJS_HEAP 8192
#define ZJS_VARS 48
#define ZJS_MAX_DEPTH 48
#define ZJS_STEP_BUDGET 200000u
#define ZJS_ERR_MAX 64

enum zjs_status {
    ZJS_OK = 0,
    ZJS_SYNTAX = 1,
    ZJS_REFERENCE = 2,
    ZJS_TYPE = 3,
    ZJS_RANGE = 4,
    ZJS_BUDGET = 5,
    ZJS_LIMIT = 6         /* nodes, heap, output or nesting limit */
};

struct zjs_result {
    int status;           /* enum zjs_status */
    uint32_t pos;         /* byte offset in the source of the failure */
    char message[ZJS_ERR_MAX];
};

struct zjs_node {
    uint8_t kind;
    uint8_t op;
    uint32_t pos;
    uint32_t name_off;    /* identifier: source offset; string literal: heap offset */
    uint32_t name_len;
    int32_t a, b, c, next;
    int64_t num;
};

struct zjs_val {
    uint8_t type;         /* enum zjs_type */
    int64_t num;          /* integer, or 0/1 for booleans */
    uint32_t off, len;    /* string: heap offset and length */
};

struct zjs_var {
    uint32_t name_off, name_len;   /* into the source */
    struct zjs_val value;
    uint8_t used;
};

/* All interpreter state.  Caller-owned; zjs_run() resets it.  Large (about
 * 20 KB), so keep it off small stacks. */
struct zjs_vm {
    const char *src;
    uint32_t src_len;
    struct zjs_node nodes[ZJS_NODES];
    uint32_t node_count;
    uint8_t heap[ZJS_HEAP];
    uint32_t heap_used;
    struct zjs_var vars[ZJS_VARS];
    uint32_t steps;
    int depth;
    /* lexer / parser cursor */
    uint32_t pos;
    uint8_t tok_kind;
    uint8_t tok_op;
    uint32_t tok_off, tok_len;
    int64_t tok_num;
    uint32_t tok_str_off;
    int32_t root;
    /* output */
    char *out;
    uint32_t out_cap, out_len;
    struct zjs_result *res;
    int failed;
};

/* Runs a program.  out receives print() output (may be NULL with out_cap 0,
 * which makes any print an output-limit error).  out_len is always set.
 * Returns the status (ZJS_OK on success); res describes a failure. */
int zjs_run(struct zjs_vm *vm, const char *src, uint32_t len, char *out, uint32_t out_cap,
            uint32_t *out_len, struct zjs_result *res);

#endif
