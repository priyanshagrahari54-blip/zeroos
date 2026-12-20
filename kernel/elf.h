#ifndef ZEROOS_ELF_H
#define ZEROOS_ELF_H

#include "types.h"

struct process;

#define ZEROOS_ELF_ET_EXEC 2U
#define ZEROOS_ELF_ET_DYN  3U
#define ZEROOS_ELF_EM_X86_64 62U
#define ZEROOS_ELF_PT_LOAD 1U
#define ZEROOS_ELF_PT_DYNAMIC 2U
#define ZEROOS_ELF_PT_INTERP 3U
#define ZEROOS_ELF_PT_TLS 7U
#define ZEROOS_ELF_PT_PHDR 6U
#define ZEROOS_ELF_PF_X 1U
#define ZEROOS_ELF_PF_W 2U
#define ZEROOS_ELF_PF_R 4U
#define ZEROOS_ELF_MAX_PROGRAM_HEADERS 32U
#define ZEROOS_ELF_MAX_TOTAL_PAGES 4096ULL

/* elf_load_image policy flags.  The static SPAWN path passes
 * ZEROOS_ELF_LOAD_STATIC, which keeps the historical contract: PT_INTERP
 * and PT_DYNAMIC are rejected with -ZEROOS_EINVAL.  Only the SPAWN2
 * dynamic path may set the allow bits (see DYNAMIC_LINKING.md). */
#define ZEROOS_ELF_LOAD_STATIC 0U
#define ZEROOS_ELF_LOAD_ALLOW_INTERP (1U << 0)
#define ZEROOS_ELF_LOAD_ALLOW_DYNAMIC (1U << 1)
/* Libraries never transfer control, so their e_entry (0 for a shared
 * object) does not have to land inside an executable segment.  Main and
 * interpreter loads keep the strict entry rule. */
#define ZEROOS_ELF_LOAD_ALLOW_NO_ENTRY (1U << 2)

struct __attribute__((packed)) zeroos_elf64_ehdr {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
};

struct __attribute__((packed)) zeroos_elf64_phdr {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t virtual_address;
    uint64_t physical_address;
    uint64_t file_size;
    uint64_t memory_size;
    uint64_t alignment;
};

/* Runtime page range of one PT_LOAD segment (bias already applied). */
struct zeroos_elf_segment_range {
    uint64_t start;
    uint64_t end;
};

struct zeroos_elf_load_result {
    uint64_t entry;
    uint64_t load_bias;
    /* Runtime address of the program-header table when a readable PT_LOAD
     * contains it; zero means the static image has no mapped PHDR contract. */
    uint64_t program_header_address;
    uint64_t lowest_address;
    uint64_t highest_address;
    uint64_t mapped_pages;
    /* Main-image program-header geometry for the auxiliary vector, captured
     * at load time so callers never have to keep the image bytes around. */
    uint16_t phnum;
    uint16_t phentsize;
    /* Static-TLS segment (PT_TLS); zero when the image carries none.  The
     * kernel builds the child's static-TLS block from these (Variant II:
     * template at [tls_vaddr+load_bias, +tls_memsz), size tls_align). */
    uint64_t tls_vaddr;
    uint64_t tls_filesz;
    uint64_t tls_memsz;
    uint64_t tls_align;
    /* Bias-adjusted segment ranges carried in the result: unload and
     * rollback consume these instead of re-parsing image bytes (which the
     * SPAWN2 staging buffer reuses for the next module). */
    uint32_t segment_count;
    struct zeroos_elf_segment_range segments[ZEROOS_ELF_MAX_PROGRAM_HEADERS];
};

/* Validate and map PT_LOAD segments into a process-owned user address space.
 * The input remains kernel-owned; no pointer from the image is retained.
 * dynamic_base selects where an ET_DYN image lands (ZEROOS_USER_BASE for
 * executables, the fixed interpreter/library slots for SPAWN2); load_flags
 * is ZEROOS_ELF_LOAD_STATIC or the ZEROOS_ELF_LOAD_ALLOW_* combination. */
int elf_system_init(void);
int elf_load_image(struct process *process, const void *image,
                   uint64_t image_size, uint64_t dynamic_base,
                   uint32_t load_flags,
                   struct zeroos_elf_load_result *result);
/* Roll back all PT_LOAD mappings recorded in result. Missing pages are
 * tolerated so this is safe after a partially completed load; the image
 * bytes are deliberately not required. */
int elf_unload_image(struct process *process,
                     const struct zeroos_elf_load_result *result);
int elf_debug_validate(void);

#endif
