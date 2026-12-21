#ifndef ZEROOS_DESKTOP_ZWASM_H
#define ZEROOS_DESKTOP_ZWASM_H

/* WebAssembly binary decoder, validator and interpreter (zwasm).
 *
 * STATUS: PARTIAL.  Verified on the host only, by hand-encoded unit tests
 * (test_zwasm.c).  No differential check against a reference runtime yet, and
 * not verified on target hardware.
 *
 * Subset: WebAssembly 1.0 binary format, i32 values only, one linear memory
 * (at most ZWASM_MEM_PAGES pages), no imports, no tables, no globals, no
 * start function, no i64/f32/f64.  Exports are functions only.  Unsupported
 * sections and opcodes are rejected at load time, never ignored.
 *
 * Owns: a zwasm_module (code, types, validated control tables, data) and a
 * zwasm_instance (linear memory, value stack, label stack).  Both are caller
 * storage: no heap.  The module must outlive instances that use it.
 *
 * Validation runs fully at load time: operand-stack depth and control-flow
 * structure are checked for every function, so execution cannot underflow the
 * operand stack or jump into an invalid target.
 *
 * Execution: every instruction consumes fuel; running out is a trap
 * (ZW_TRAP_BUDGET), so a runaway loop cannot hang the caller.  Traps leave the
 * instance usable for a new invocation (the stacks are reset on each call). */

#include <zeroos/desktop/common.h>

#define ZWASM_CODE_MAX 8192
#define ZWASM_TYPES 32
#define ZWASM_FUNCS 32
#define ZWASM_EXPORTS 16
#define ZWASM_NAME_MAX 32
#define ZWASM_PARAMS 8
#define ZWASM_LOCALS 64
#define ZWASM_CTL_MAX 1024
#define ZWASM_DATA_MAX 4096
#define ZWASM_DATA_SEGS 8
#define ZWASM_MEM_PAGES 2
#define ZWASM_MEM_BYTES (ZWASM_MEM_PAGES * 65536u)
#define ZWASM_STACK 1024
#define ZWASM_LABELS 256
#define ZWASM_CALL_DEPTH 16

enum zwasm_status {
    ZW_OK = 0,
    ZW_TRAP_UNREACHABLE = 1,
    ZW_TRAP_MEMORY = 2,        /* out-of-bounds load/store */
    ZW_TRAP_DIVIDE = 3,        /* integer divide by zero */
    ZW_TRAP_OVERFLOW = 4,      /* INT32_MIN / -1 */
    ZW_TRAP_CALL_DEPTH = 5,
    ZW_TRAP_BUDGET = 6,        /* fuel exhausted */
    ZW_TRAP_STACK = 7,         /* value or label stack exhausted */
    ZW_ERR_ARG = 8,            /* bad argument count or index */
    ZW_ERR_NOT_FOUND = 9       /* no such export */
};

struct zwasm_func {
    uint8_t nparams;
    uint8_t nresults;          /* 0 or 1 */
    uint8_t nlocals;           /* params + declared locals */
    uint32_t code_off;         /* first instruction */
    uint32_t code_end;         /* offset of the body's final end opcode */
};

struct zwasm_export {
    char name[ZWASM_NAME_MAX];
    uint8_t name_len;
    uint32_t func;
};

struct zwasm_module {
    uint8_t code[ZWASM_CODE_MAX];
    uint32_t code_len;
    uint8_t type_np[ZWASM_TYPES];
    uint8_t type_nr[ZWASM_TYPES];
    uint32_t ntypes;
    struct zwasm_func funcs[ZWASM_FUNCS];
    uint32_t nfuncs;
    struct zwasm_export exports[ZWASM_EXPORTS];
    uint32_t nexports;
    uint8_t has_memory;
    uint32_t mem_min_pages;
    uint32_t nsegs;
    struct {
        uint32_t offset;       /* byte offset in linear memory */
        uint32_t len;
        uint32_t data_off;     /* into data[] */
    } segs[ZWASM_DATA_SEGS];
    uint8_t data[ZWASM_DATA_MAX];
    uint32_t data_len;
    /* control-flow side tables, indexed by the pc of a block/loop/if/else/end */
    uint16_t ctl_idx[ZWASM_CODE_MAX];
    uint32_t ctl_end[ZWASM_CTL_MAX];   /* pc of the matching end */
    uint32_t ctl_else[ZWASM_CTL_MAX];  /* pc of the else, or 0 */
    uint32_t nctl;
};

struct zwasm_label {
    uint32_t height;           /* absolute operand-stack height at entry */
    uint32_t cont;             /* pc to continue at on branch */
    uint8_t arity;
    uint8_t is_loop;
    uint8_t is_func;
};

struct zwasm_instance {
    const struct zwasm_module *m;
    uint8_t mem[ZWASM_MEM_BYTES];
    uint32_t mem_pages;
    uint32_t stack[ZWASM_STACK];
    uint32_t sp;
    struct zwasm_label labels[ZWASM_LABELS];
    uint32_t nlabels;
    uint32_t depth;
    int64_t fuel;
};

/* Decodes and validates a module.  Returns 0, or -ZD_EINVAL for malformed or
 * invalid input, -ZD_EOVERFLOW for input over a fixed limit, -ZD_ENOSPC for
 * an unsupported feature (imports, tables, globals, start, i64/f32/f64). */
int zwasm_load(struct zwasm_module *m, const uint8_t *bin, uint32_t len);

/* Creates an instance: zeroes memory and applies data segments.  Returns 0 or
 * -ZD_EOVERFLOW when a segment does not fit the memory. */
int zwasm_instantiate(struct zwasm_instance *inst, const struct zwasm_module *m);

/* Index of an exported function, or -1. */
int zwasm_find_export(const struct zwasm_module *m, const char *name);

/* Calls an exported function with i32 arguments.  On ZW_OK, *result holds the
 * single result (or 0 for functions without one).  fuel bounds the work done.
 * Returns a zwasm_status. */
int zwasm_invoke(struct zwasm_instance *inst, uint32_t export_index,
                 const uint32_t *args, uint32_t nargs, uint32_t *result, int64_t fuel);

#endif
