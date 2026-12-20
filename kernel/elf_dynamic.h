#ifndef ZEROOS_ELF_DYNAMIC_H
#define ZEROOS_ELF_DYNAMIC_H

#include "types.h"
#include "elf.h"

/* Pure, host-testable validation and bootstrap helpers for the dynamic ELF
 * path (DYNAMIC_LINKING.md sections 4 and 6).  Everything here works over
 * caller-supplied byte buffers and plain ranges: no process, no page
 * tables, no allocation.  exec.c owns the impure parts (copying, mapping,
 * writing through translated physical addresses). */

#define ZEROOS_DYN_POLICY_MAIN 0U
#define ZEROOS_DYN_POLICY_INTERPRETER 1U
#define ZEROOS_DYN_POLICY_LIBRARY 2U

#define ZEROOS_DYN_MAX_NEEDED 16U
#define ZEROOS_DYN_NAME_MAX 128U
#define ZEROOS_DYN_MAX_ENTRIES 512U
#define ZEROOS_DYN_MAX_RELOCS 8192U
#define ZEROOS_DYN_MAX_PLT_RELOCS 4096U

/* x86-64 relocation types the dynamic path understands (v2 completes the
 * set: static TLS access, COPY, and ifunc indirection join the v1 data
 * relocations).  The loader applies all of them; the kernel only walks
 * them for fail-closed validation.  REL (format) stays rejected: x86-64
 * toolchains emit RELA exclusively. */
#define ZEROOS_R_X86_64_NONE 0U
#define ZEROOS_R_X86_64_64 1U
#define ZEROOS_R_X86_64_COPY 5U
#define ZEROOS_R_X86_64_GLOB_DAT 6U
#define ZEROOS_R_X86_64_JUMP_SLOT 7U
#define ZEROOS_R_X86_64_RELATIVE 8U
#define ZEROOS_R_X86_64_32 10U
#define ZEROOS_R_X86_64_32S 11U
#define ZEROOS_R_X86_64_DTPMOD64 16U
#define ZEROOS_R_X86_64_DTPOFF64 17U
#define ZEROOS_R_X86_64_TPOFF64 18U
#define ZEROOS_R_X86_64_TLSDESC 36U
#define ZEROOS_R_X86_64_IRELATIVE 37U

struct __attribute__((packed)) zeroos_elf64_dyn {
    int64_t tag;
    uint64_t value;
};

struct __attribute__((packed)) zeroos_elf64_rela {
    uint64_t offset;
    uint64_t info;
    int64_t addend;
};

/* Values copied out of the dynamic section; nothing here points into the
 * image buffer, so the caller may reuse the buffer after parsing. */
struct zeroos_dyn_info {
    uint64_t strtab;
    uint64_t strsz;
    uint64_t symtab;
    uint64_t syment;
    uint64_t hash;
    uint64_t gnu_hash; /* DT_GNU_HASH: accepted as lookup substrate */
    uint64_t rela;
    uint64_t relasz;
    uint64_t relaent;
    uint64_t jmprel;
    uint64_t pltrelsz;
    uint32_t needed_count;
    uint8_t has_soname;
    uint8_t has_dynamic;
    char needed[ZEROOS_DYN_MAX_NEEDED][ZEROOS_DYN_NAME_MAX];
    char soname[ZEROOS_DYN_NAME_MAX];
};

/* Exactly one PT_INTERP whose payload is a NUL-terminated absolute path:
 * 1..127 bytes before the NUL, no control bytes, no empty/./.. components.
 * The path is validated, never resolved (image acquisition is the
 * caller's job in v1). */
int elf_dynamic_interp_path(const void *image, uint64_t image_size,
                            char *path_out, uint64_t path_capacity);

/* Parse and validate PT_DYNAMIC of `image` under `policy`:
 *   MAIN        - exactly one PT_INTERP, exactly one PT_PHDR, optional
 *                 PT_DYNAMIC, relocation set = v1 main set;
 *   INTERPRETER - ET_DYN, no PT_INTERP, optional PT_DYNAMIC, no DT_NEEDED,
 *                 relocation set = {NONE, RELATIVE} only;
 *   LIBRARY     - ET_DYN, no PT_INTERP, mandatory PT_DYNAMIC and DT_SONAME,
 *                 relocation set = v1 main set.
 * Rejects DT_REL/DT_RELR/DT_TEXTREL, non-RELA PLT relocations, unbounded
 * tables, and every relocation type outside the policy.  Returns 0 and
 * fills `info`, or -ZEROOS_EINVAL. */
int elf_dynamic_parse(const void *image, uint64_t image_size, uint32_t policy,
                      struct zeroos_dyn_info *info);

/* Every DT_NEEDED string of main and of each library must equal the
 * DT_SONAME of one of the preloaded libraries (v1 has no filesystem
 * acquisition, so an unmet dependency must fail the spawn). */
int elf_dynamic_check_needed(const struct zeroos_dyn_info *main_info,
                             const struct zeroos_dyn_info *libraries,
                             uint32_t library_count);

/* First unsatisfied DT_NEEDED name, or 0 when every dependency matches a
 * preload's DT_SONAME (SPAWN2 filesystem acquisition). */
int elf_dynamic_missing_needed(const struct zeroos_dyn_info *main_info,
                               const struct zeroos_dyn_info *libraries,
                               uint32_t library_count,
                               char *name_out, uint64_t capacity);

/* Apply the interpreter bootstrap relocations (R_X86_64_RELATIVE and
 * NONE; anything else fails) of `image` at `load_bias`.  Each target must
 * lie fully inside one of `ranges` (the interpreter's mapped PT_LOAD
 * ranges), so a relocation can never touch a hole or another image.  The
 * `store` callback performs the actual write (kernel: translated
 * physical; host test: plain buffer). */
int elf_dynamic_bootstrap(const void *image, uint64_t image_size,
                          uint64_t load_bias,
                          const struct zeroos_elf_segment_range *ranges,
                          uint32_t range_count,
                          void (*store)(void *context, uint64_t address,
                                        uint64_t value),
                          void *context);

#endif
