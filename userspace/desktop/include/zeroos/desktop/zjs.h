/* ZBrowser JavaScript engine (Phase 2) — public API + bytecode ISA.
 *
 * 3-tier design (locked spec): bytecode interpreter -> baseline JIT ->
 * optimizing JIT.  Freestanding C11, zero-heap: values, objects and the
 * code arena are fixed pools inside `struct zjs`; the JIT emits into an
 * executable arena with W^X discipline (RW while building, RX after).
 *
 * Sprint 1 scope (this scaffold): lexer + value model + arena.
 */
#ifndef ZEROOS_DESKTOP_ZJS_H
#define ZEROOS_DESKTOP_ZJS_H

#include <stdint.h>
#include <zeroos/desktop/common.h>

#define ZJS_SRC_MAX      65536u
#define ZJS_STRINGS      2048
#define ZJS_STR_ARENA    32768u
#define ZJS_OBJECTS      1024
#define ZJS_PROPS        4096
#define ZJS_CODE_ARENA   32768u
#define ZJS_STACK        1024
#define ZJS_FRAMES       64

/* Value model: tagged 64-bit (double-compat payload for numbers). */
enum zjs_type {
    ZJS_T_UNDEFINED = 0,
    ZJS_T_NULL,
    ZJS_T_BOOL,
    ZJS_T_NUMBER,
    ZJS_T_STRING,
    ZJS_T_OBJECT,
    ZJS_T_FUNCTION
};

struct zjs_val {
    uint8_t type;              /* enum zjs_type */
    uint8_t _pad[7];
    union {
        double number;
        uint32_t boolean;
        uint32_t str;          /* string table index */
        uint32_t obj;          /* object table index */
    } u;
};

/* Bytecode ISA (Sprint 1 core set). */
enum zjs_op {
    ZJS_OP_NOP = 0,
    ZJS_OP_PUSH_UNDEF, ZJS_OP_PUSH_NULL, ZJS_OP_PUSH_TRUE,
    ZJS_OP_PUSH_FALSE, ZJS_OP_PUSH_NUM,   /* idx -> number pool */
    ZJS_OP_PUSH_STR,                      /* idx -> string table */
    ZJS_OP_POP, ZJS_OP_DUP,
    ZJS_OP_ADD, ZJS_OP_SUB, ZJS_OP_MUL, ZJS_OP_DIV, ZJS_OP_MOD,
    ZJS_OP_EQ, ZJS_OP_NE, ZJS_OP_LT, ZJS_OP_LE, ZJS_OP_GT, ZJS_OP_GE,
    ZJS_OP_NOT, ZJS_OP_NEG,
    ZJS_OP_JMP, ZJS_OP_JMP_IF_FALSE, ZJS_OP_JMP_IF_TRUE,
    ZJS_OP_CALL, ZJS_OP_RET,
    ZJS_OP_GET_LOCAL, ZJS_OP_SET_LOCAL,
    ZJS_OP_GET_GLOBAL, ZJS_OP_SET_GLOBAL,
    ZJS_OP_GET_PROP, ZJS_OP_SET_PROP,
    ZJS_OP_NEW_OBJECT, ZJS_OP_NEW_ARRAY,
    ZJS_OP_COUNT
};

struct zjs_frame {
    uint32_t ip;
    uint32_t base;             /* stack base of locals */
    uint32_t code_off;
};

struct zjs_stats {
    uint32_t lex_tokens, parse_nodes, bytecode_ops, vm_ops,
             jit_compiles, jit_hits, errors;
};

struct zjs {
    /* source + lexer cursor */
    char src[ZJS_SRC_MAX];
    uint32_t src_len, pos;
    uint32_t line;
    /* string table */
    uint32_t str_off[ZJS_STRINGS];
    uint16_t str_len[ZJS_STRINGS];
    char str_arena[ZJS_STR_ARENA];
    uint32_t str_count, str_used;
    /* number pool (bytecode immediates) */
    double numbers[256];
    uint32_t number_count;
    /* code arena */
    uint8_t code[ZJS_CODE_ARENA];
    uint32_t code_len;
    /* VM */
    struct zjs_val stack[ZJS_STACK];
    uint32_t sp;
    struct zjs_frame frames[ZJS_FRAMES];
    uint32_t frame_count;
    struct zjs_stats stats;
    int last_error;
};

void zjs_init(struct zjs *j);
/* Load source (copied into the arena).  0 or -ZD_ENOSPC. */
int zjs_load(struct zjs *j, const char *src, uint32_t len);

/* ---- lexer (Sprint 1) ---- */
enum zjs_tok {
    ZJS_TOK_EOF = 0, ZJS_TOK_ERROR,
    ZJS_TOK_NUM, ZJS_TOK_STR, ZJS_TOK_IDENT,
    ZJS_TOK_LP, ZJS_TOK_RP, ZJS_TOK_LB, ZJS_TOK_RB,
    ZJS_TOK_LBR, ZJS_TOK_RBR, ZJS_TOK_SEMI, ZJS_TOK_COMMA, ZJS_TOK_DOT,
    ZJS_TOK_PLUS, ZJS_TOK_MINUS, ZJS_TOK_STAR, ZJS_TOK_SLASH,
    ZJS_TOK_ASSIGN, ZJS_TOK_EQ, ZJS_TOK_NE, ZJS_TOK_LT, ZJS_TOK_LE,
    ZJS_TOK_GT, ZJS_TOK_GE, ZJS_TOK_NOT, ZJS_TOK_AND, ZJS_TOK_OR,
    ZJS_TOK_KW_VAR, ZJS_TOK_KW_LET, ZJS_TOK_KW_CONST,
    ZJS_TOK_KW_IF, ZJS_TOK_KW_ELSE, ZJS_TOK_KW_WHILE,
    ZJS_TOK_KW_FUNCTION, ZJS_TOK_KW_RETURN, ZJS_TOK_KW_TRUE,
    ZJS_TOK_KW_FALSE, ZJS_TOK_KW_NULL, ZJS_TOK_KW_UNDEFINED,
    ZJS_TOK_KW_CLASS, ZJS_TOK_KW_NEW, ZJS_TOK_KW_THIS
};

struct zjs_token {
    uint16_t kind;             /* enum zjs_tok */
    uint32_t start, len;       /* span in src */
    uint32_t str_idx;          /* NUM/STR/IDENT interned index */
    double number;             /* NUM literal */
};

/* Scan the next token.  Always advances on non-EOF. */
int zjs_next(struct zjs *j, struct zjs_token *tok);
/* Peek without consuming. */
int zjs_peek(struct zjs *j, struct zjs_token *tok);

/* Intern a string; returns index or -ZD_ENOSPC. */
int zjs_intern(struct zjs *j, const char *s, uint32_t len);

#endif /* ZEROOS_DESKTOP_ZJS_H */
