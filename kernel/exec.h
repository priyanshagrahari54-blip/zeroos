#ifndef ZEROOS_EXEC_H
#define ZEROOS_EXEC_H

#include "types.h"

struct process;

#define ZEROOS_EXEC_MAX_IMAGE (64U * 1024U)
#define ZEROOS_EXEC_MAX_ARGUMENTS 16U
#define ZEROOS_EXEC_MAX_STRING 128U
#define ZEROOS_EXEC_MAX_STRING_BYTES 2048U

/* SPAWN2 descriptor contract (DYNAMIC_LINKING.md section 3).  The public
 * header mirrors these macros and structs; abi_consistency.py checks the
 * numeric parity.  size is in 64-bit words so a future kernel can accept
 * a longer descriptor from newer userspace while still rejecting one
 * larger than it understands. */
#define ZEROOS_SPAWN2_MAX_LIBRARIES 4U
#define ZEROOS_SPAWN2_DESC_WORDS 12U

struct zeroos_spawn2_library {
    uint64_t image;
    uint64_t image_size;
};

struct zeroos_spawn2_desc {
    uint64_t size;            /* descriptor size in bytes */
    uint64_t flags;           /* must be 0 */
    uint64_t image;           /* main executable bytes (PT_INTERP required) */
    uint64_t image_size;
    uint64_t interpreter;     /* interpreter image bytes */
    uint64_t interpreter_size;
    uint64_t libraries;       /* user pointer to zeroos_spawn2_library[] */
    uint64_t library_count;   /* 0..ZEROOS_SPAWN2_MAX_LIBRARIES */
    uint64_t argv;
    uint64_t argc;
    uint64_t envp;
    uint64_t envc;
};

/* ZEROOS auxv extension: preload table handed to dynamic children
 * (DYNAMIC_LINKING.md section 7).  Mirrored in the public header. */
#define ZEROOS_AUXV_ZO_PRELOAD_TABLE 0x5a4f0001ULL

struct zeroos_zo_preload_entry {
    uint64_t base;
    uint64_t phdr;
    uint64_t phnum;
};

struct zeroos_zo_preload_table {
    uint64_t count;
    struct zeroos_zo_preload_entry entries[ZEROOS_SPAWN2_MAX_LIBRARIES];
};

struct zeroos_exec_spawn_result {
    uint64_t pid;
    uint64_t tid;
};

int exec_system_init(void);
/* Copy a validated static ELF and bounded argv/envp vectors from parent,
 * construct the initial user stack, and publish one child thread. */
int exec_spawn(struct process *parent, uint64_t user_image,
               uint64_t image_size, uint64_t user_argv, uint64_t argc,
               uint64_t user_envp, uint64_t envc,
               struct zeroos_exec_spawn_result *result);
/* SPAWN2: map a PT_INTERP main image plus its interpreter and preloaded
 * libraries, bootstrap the interpreter, and start the child at the
 * interpreter entry with a dynamic auxiliary vector. */
int exec_spawn2(struct process *parent, uint64_t user_desc,
                struct zeroos_exec_spawn_result *result);
int exec_debug_validate(void);

#endif
