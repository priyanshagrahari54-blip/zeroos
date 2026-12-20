#ifndef ZEROOS_LOADER_DYNLINK_H
#define ZEROOS_LOADER_DYNLINK_H

/* Loader-side dynamic linking core (DYNAMIC_LINKING.md section 8).
 *
 * Everything here is freestanding C over plain integer addresses, so the
 * same translation unit is linked into zeroos-ld.so AND compiled into the
 * host test tests/loader_reloc_test.c.  Address-typed reads use the packed
 * ELF structs from the kernel headers; those declarations are only ever
 * consumed, never called, in Ring 3.
 *
 * Include order matters: <zeroos/syscall.h> pulls <stdint.h> first so
 * UINT64_MAX is defined and kernel/types.h skips its fallback typedefs. */
#include <zeroos/syscall.h>
#include "elf.h"
#include "elf_dynamic.h"

/* Loader exit codes: distinct per failure class so a parent (or the boot
 * gate) can diagnose without a debugger. */
#define DYN_EXIT_OK 0
#define DYN_EXIT_AUXV 120
#define DYN_EXIT_PARSE 121
#define DYN_EXIT_NEEDED 122
#define DYN_EXIT_SYMBOL 123
#define DYN_EXIT_RANGE 124
#define DYN_EXIT_RELOC 125
#define DYN_EXIT_HASH 126
#define DYN_EXIT_RELRO 127

#define DYN_MAX_MODULES (1U + ZEROOS_SPAWN2_MAX_LIBRARIES)
#define DYN_MAX_SEGMENTS ZEROOS_ELF_MAX_PROGRAM_HEADERS
#define DYN_MAX_DYN_ENTRIES 512U

struct dyn_module {
    uint64_t base;                      /* load bias */
    uint64_t phdr;                      /* runtime phdr table */
    uint64_t phnum;
    uint64_t strtab;                    /* runtime */
    uint64_t strsz;
    uint64_t symtab;                    /* runtime */
    uint64_t syment;
    uint64_t hash;                      /* runtime (DT_HASH, SYSV) */
    uint64_t gnu_hash;                  /* runtime (DT_GNU_HASH) */
    uint64_t relr;                      /* runtime (DT_RELR) */
    uint64_t relrsz;                    /* bytes */
    uint64_t relro_start;               /* runtime, page-rounded */
    uint64_t relro_end;                 /* exclusive; 0 = no PT_GNU_RELRO */
    uint64_t tls_address;               /* runtime PT_TLS template base */
    uint64_t tls_filesz;
    uint64_t tls_memsz;
    uint64_t tls_align;
    uint32_t module_id;                 /* 1-based: main=1, libraries=2.. */
    uint8_t has_tls;
    uint64_t rela;                      /* runtime */
    uint64_t relasz;
    uint64_t relaent;
    uint64_t jmprel;                    /* runtime (PLT) */
    uint64_t pltrelsz;
    uint64_t pltrel;                    /* DT_PLTREL: must be DT_RELA */
    uint64_t soname_offset;             /* into strtab, ~0ULL = absent */
    uint64_t needed_offset[ZEROOS_DYN_MAX_NEEDED];
    uint32_t needed_count;
    uint32_t segment_count;
    struct zeroos_elf_segment_range segments[DYN_MAX_SEGMENTS];
    uint8_t has_dynamic;
};

/* Parse PT_DYNAMIC of the module at base+phdr into `module`.  Returns
 * DYN_EXIT_OK or DYN_EXIT_PARSE (malformed dynamic section, unsupported
 * tags, missing DT_NULL, ...). */
int dyn_module_init(struct dyn_module *module, uint64_t base, uint64_t phdr,
                    uint64_t phnum);

/* SYSV elf hash of `name`. */
uint32_t dyn_elf_hash(const char *name);

/* Static-TLS state published by the loader from AT_ZO_TLS (auxv).  The
 * tpoff array is in auxv order: slot 0 = main image, then libraries. */
void dyn_tls_init(uint64_t tp, uint64_t module_count, const int64_t *tpoff);

/* __tls_get_addr: General-Dynamic access, ti = {module_id, offset}. */
void *dyn_tls_get_addr(uint64_t *ti);

/* TLSDESC resolver (assembly in dynlink.c): entered with %rax pointing
 * at the descriptor, returns descriptor[1] (the item's TP offset). */
extern uint64_t dyn_tlsdesc_resolver(void);

/* Resolve `name` across the global scope (modules in load order: preloads
 * first, main last).  Defined symbols win; UNDEF entries fall through to
 * the next module.  Returns DYN_EXIT_OK and stores the runtime value, or
 * DYN_EXIT_SYMBOL. */
int dyn_lookup(const struct dyn_module *modules, uint32_t count,
               const char *name, uint64_t *value_out);

/* Every DT_NEEDED of `main_module` and of each module in `scope` must
 * match the DT_SONAME of one of the scope's preload modules (entries
 * 0..library_count-1).  Returns DYN_EXIT_OK or DYN_EXIT_NEEDED. */
int dyn_check_needed(const struct dyn_module *main_module,
                     const struct dyn_module *scope, uint32_t scope_count,
                     uint32_t library_count);

/* Apply DT_RELA + DT_JMPREL relocations of `module`, resolving symbols
 * through `scope`.  Targets must land inside the module's own PT_LOAD
 * ranges.  Returns DYN_EXIT_OK, DYN_EXIT_SYMBOL, DYN_EXIT_RANGE or
 * DYN_EXIT_RELOC. */
int dyn_apply_relocations(struct dyn_module *module,
                          const struct dyn_module *scope, uint32_t scope_count);

/* Apply DT_RELR compact relative relocations of `module`.  Each even
 * entry is a target address (link-time vaddr); each odd entry is a
 * bitmap of 63 subsequent 8-byte slots.  Addends live in place. */
int dyn_apply_relr(struct dyn_module *module);

#endif
