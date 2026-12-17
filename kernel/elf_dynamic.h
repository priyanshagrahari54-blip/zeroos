#ifndef ZEROOS_ELF_DYNAMIC_H
#define ZEROOS_ELF_DYNAMIC_H

#include "types.h"

/*
 * ZEROOS dynamic-linking core (Stage 2: dynamic ELFs).
 *
 * This is the pure, host-testable half of the dynamic-loading contract. It
 * never maps memory, allocates, touches page tables, or calls into the
 * process/thread subsystem. Every result is a plan the kernel side
 * (kernel/elf_dynload.c) executes against a process address space, and
 * tests/elf_dynamic_test.c exercises it without a kernel.
 *
 * Supported model (deliberately small and fail-closed):
 *   - a dynamic executable is an ET_DYN (PIE) image with a PT_INTERP naming
 *     the ZEROOS runtime loader and a PT_DYNAMIC with DT_NEEDED entries;
 *   - each needed shared object is an ET_DYN image shipped alongside the
 *     executable; its exported symbols are found through the SysV hash
 *     (DT_HASH) or GNU hash (DT_GNU_HASH) table, whichever the image has;
 *   - symbols resolve by exact name; every undefined symbol in an image must
 *     resolve against one of the provided objects, or be weak (resolves 0);
 *   - relocations are R_X86_64_RELATIVE, R_X86_64_64, R_X86_64_GLOB_DAT and
 *     R_X86_64_JUMP_SLOT. Anything else is refused rather than skipped, so
 *     a binary needing a relocation this loader cannot prove is rejected
 *     instead of running with a wrong address;
 *   - ET_DYN objects are laid out by the planner inside the 2 MiB user
 *     window the kernel maps (ZEROOS_USER_BASE .. +0x1ff000), each object
 *     starting on a page boundary below the user stack page.
 *
 * File-offset rule: the parser translates every DT_* virtual address into a
 * file offset once, through the image's PT_LOAD table, and stores offsets.
 * Symbol lookup and relocation planning therefore only ever read the image
 * bytes at bounded offsets; they never dereference an ELF virtual address.
 */

#define ZEROOS_DYN_LOAD_BASE   0x00007f0000000000ULL
#define ZEROOS_DYN_LIMIT       0x00007f00001e0000ULL /* below the stack page */
#define ZEROOS_DYN_PAGE_SIZE   4096ULL
#define ZEROOS_DYN_MAX_OBJECTS 8U
#define ZEROOS_DYN_MAX_NEEDED  4U
#define ZEROOS_DYN_MAX_NAME    64U
#define ZEROOS_DYN_MAX_PHDR    32U

/* The only interpreter path this policy accepts (PT_INTERP is NUL-terminated). */
#define ZEROOS_DYN_INTERP_PATH "/zeroos/loader"
#define ZEROOS_DYN_INTERP_MAX  32U

/* Dynamic tags read by this loader (ELF gABI names). */
#define ZEROOS_DT_NULL      0LL
#define ZEROOS_DT_NEEDED    1LL
#define ZEROOS_DT_PLTRELSZ  2LL
#define ZEROOS_DT_PLTGOT    3LL
#define ZEROOS_DT_HASH      4LL
#define ZEROOS_DT_STRTAB    5LL
#define ZEROOS_DT_SYMTAB    6LL
#define ZEROOS_DT_RELA      7LL
#define ZEROOS_DT_RELASZ    8LL
#define ZEROOS_DT_RELAENT   9LL
#define ZEROOS_DT_STRSZ     10LL
#define ZEROOS_DT_SYMENT    11LL
#define ZEROOS_DT_SONAME    14LL
#define ZEROOS_DT_PLTREL    20LL
#define ZEROOS_DT_JMPREL    23LL
#define ZEROOS_DT_GNU_HASH  0x6ffffef5LL

/* ELF types this loader accepts. */
#define ZEROOS_ELF_ET_DYN   3U
#define ZEROOS_ELF_ET_EXEC  2U

/* Program header types this loader inspects. */
#define ZEROOS_PT_LOAD      1U
#define ZEROOS_PT_DYNAMIC   2U
#define ZEROOS_PT_INTERP    3U
#define ZEROOS_PT_GNU_RELRO 0x6474e552U

/* Segment permission flags (ELF p_flags). */
#define ZEROOS_PF_X 1U
#define ZEROOS_PF_W 2U
#define ZEROOS_PF_R 4U

/* Relocation types supported by the planner (x86-64 psABI). */
#define ZEROOS_R_X86_64_NONE       0U
#define ZEROOS_R_X86_64_64         1U
#define ZEROOS_R_X86_64_GLOB_DAT   6U
#define ZEROOS_R_X86_64_JUMP_SLOT  7U
#define ZEROOS_R_X86_64_RELATIVE   8U

/* Symbol binding / visibility values read by the resolver. */
#define ZEROOS_STB_LOCAL   0U
#define ZEROOS_STB_GLOBAL  1U
#define ZEROOS_STB_WEAK    2U
#define ZEROOS_SHN_UNDEF   0U

/* Negative result codes (errno-like magnitudes). */
#define ZEROOS_DYN_EINVAL 1
#define ZEROOS_DYN_ENOMEM 2
#define ZEROOS_DYN_ENOENT 3
#define ZEROOS_DYN_EBADELF 4
#define ZEROOS_DYN_EUNSUP 5
#define ZEROOS_DYN_ENOSYM 6

/* One DT_NEEDED entry: string-table offset plus the decoded name. */
struct zeroos_dyn_needed {
    uint32_t strtab_offset;
    uint32_t length;
    char name[ZEROOS_DYN_MAX_NAME];
};

/*
 * Parsed facts for one ELF image. All `*_offset` fields are file offsets,
 * already translated from the virtual addresses the dynamic section holds.
 * `valid` means the image passed header/program-header validation and has a
 * PT_DYNAMIC segment whose table fits inside the image.
 */
struct zeroos_dyn_info {
    uint8_t valid;
    uint8_t is_dyn;          /* 1 = ET_DYN, 0 = ET_EXEC */
    uint8_t has_interp;
    uint8_t interp_ok;       /* PT_INTERP equals ZEROOS_DYN_INTERP_PATH */
    uint8_t has_rela;
    uint8_t has_jmprel;
    uint8_t has_gnu_hash;
    uint8_t has_sysv_hash;
    uint8_t has_relro;
    uint8_t reserved;
    uint16_t phnum;
    uint16_t phentsize;
    uint32_t needed_count;
    uint32_t soname_offset;
    uint32_t interp_length;
    uint32_t segment_count;
    char interp[ZEROOS_DYN_INTERP_MAX];
    uint64_t entry;
    uint64_t phoff;
    uint64_t load_min;        /* lowest page-aligned PT_LOAD vaddr */
    uint64_t load_max;        /* highest page-aligned PT_LOAD end */
    uint64_t dynamic_offset;
    uint64_t dynamic_size;
    uint64_t strtab_offset;
    uint64_t strsz;
    uint64_t symtab_offset;
    uint64_t syment;
    uint64_t hash_offset;
    uint64_t gnu_hash_offset;
    uint64_t rela_offset;
    uint64_t relasz;
    uint64_t relaent;
    uint64_t jmprel_offset;
    uint64_t pltrelsz;
    uint64_t pltrel;
    uint64_t pltgot_offset;
    uint64_t relro_offset;
    uint64_t relro_size;
    struct zeroos_dyn_needed needed[ZEROOS_DYN_MAX_NEEDED];
};

/* One PT_LOAD segment (virtual bounds; offsets are file offsets). */
struct zeroos_dyn_segment {
    uint32_t flags;
    uint32_t reserved;
    uint64_t offset;
    uint64_t virtual_address;
    uint64_t file_size;
    uint64_t memory_size;
};

/* Final value to store at `address` for one relocation. */
struct zeroos_dyn_reloc {
    uint32_t type;
    uint32_t symbol_index;
    uint64_t address;         /* absolute virtual address (bias applied) */
    uint64_t value;           /* 8-byte little-endian value to write */
};

/* Symbol resolution callback: the kernel side searches the loaded objects in
 * load order; the host test supplies a table. Returns 0 and the final
 * (bias-applied) address in `value_out`, or -ZEROOS_DYN_ENOSYM. */
struct zeroos_dyn_resolver {
    void *context;
    int (*lookup)(void *context, const char *name, uint64_t *value_out);
};

/*
 * Parse and validate an ELF64 little-endian x86-64 image. Fills `info` and,
 * when `segments` is non-NULL, up to `segment_capacity` PT_LOAD entries in
 * load order (the count is written to `segment_count_out` when non-NULL; a
 * layout that exceeds the capacity is EBADELF rather than truncated).
 * Validates: magic/class/data/version, e_machine, e_type (ET_DYN or
 * ET_EXEC), header sizes, program-header table bounds, phnum, PT_LOAD
 * offset/alignment/filesz<=memsz and in-image file ranges, PT_DYNAMIC
 * inside a PT_LOAD, PT_INTERP bounded and NUL-terminated, and that every
 * dynamic table entry this loader reads is inside the image.
 * Returns 0 on success; zeroes `info` and returns -ZEROOS_DYN_* on failure.
 */
int zeroos_dyn_parse(const void *image, uint64_t image_size,
                     struct zeroos_dyn_info *info,
                     struct zeroos_dyn_segment *segments,
                     uint32_t segment_capacity,
                     uint32_t *segment_count_out);

/*
 * Look up `name` in the dynamic symbol table of `image` using its SysV or
 * GNU hash table. Only defined, globally/weakly bound symbols match.
 * Returns 0 with the un-biased st_value in `value_out`, -ZEROOS_DYN_ENOSYM
 * when absent, or a negative code when the hash table is malformed.
 */
int zeroos_dyn_lookup_symbol(const void *image, const struct zeroos_dyn_info *info,
                             const char *name, uint64_t *value_out);

/*
 * Read the un-biased value and binding/definition state of dynamic symbol
 * `index`. Used by the planner to decide whether an undefined symbol is
 * weak (allowed to resolve 0) or a hard failure.
 */
int zeroos_dyn_symbol(const void *image, const struct zeroos_dyn_info *info,
                      uint32_t index, uint64_t *value_out,
                      uint8_t *bind_out, uint8_t *defined_out,
                      const char **name_out);

/*
 * Plan the relocations in `image` (DT_RELA and, when present, DT_JMPREL):
 * every supported entry becomes `{address, value}` for `main_bias`, written
 * into `out` up to `capacity`. Resolvable symbols go through `resolver`;
 * undefined symbols that cannot resolve fail the plan unless weak.
 * Returns the number placed (>= 0), or a negative ZEROOS_DYN_* code when a
 * table is malformed, an entry type is unsupported, an undefined symbol is
 * unresolved, or the plan does not fit in `capacity`.
 */
int zeroos_dyn_plan_relocs(const void *image, const struct zeroos_dyn_info *info,
                           uint64_t main_bias,
                           const struct zeroos_dyn_resolver *resolver,
                           struct zeroos_dyn_reloc *out, uint32_t capacity,
                           uint32_t *reloc_count_out);

/*
 * Lay out `count` ET_DYN objects starting at ZEROOS_DYN_LOAD_BASE, in order,
 * each aligned to ZEROOS_DYN_PAGE_SIZE. `spans` holds each object's
 * (load_max - load_min) span in bytes; `load_min` is the object's lowest
 * page-aligned PT_LOAD virtual address (0 for a PIE whose header page is
 * mapped, non-zero otherwise). `biases_out[i]` receives
 * (object runtime base - load_min[i]), the value to add to link-time virtual
 * addresses. Returns 0, or a negative ZEROOS_DYN_* code with the same value
 * in `error_out` when an object's span would cross ZEROOS_DYN_LIMIT.
 */
int zeroos_dyn_plan_layout(const uint64_t *spans, const uint64_t *load_min,
                           uint32_t count, uint64_t *biases_out,
                           int *error_out);

/*
 * Deterministic self-test of the parser, hash tables, symbol resolver and
 * relocation planner against synthetic ELF images. Safe on any machine.
 * Returns 0 on success.
 */
int zeroos_elf_dynamic_self_test(void);

#endif /* ZEROOS_ELF_DYNAMIC_H */
