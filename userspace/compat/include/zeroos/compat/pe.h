/* PE/COFF image header validation (Stage 5 part C — first loader
 * stage).  Validates DOS/PE/COFF/optional headers and the section
 * table against truncation and out-of-bounds fields with explicit
 * diagnostics.  Emulation/API translation happens later on top of
 * this contract.  Host-testable, freestanding-safe. */
#ifndef ZEROOS_COMPAT_PE_H
#define ZEROOS_COMPAT_PE_H

#include <stdint.h>

enum zpe_result {
    ZPE_OK = 0,
    ZPE_BADARG = -1,          /* null/empty input */
    ZPE_TRUNCATED = -2,       /* declared structures run past the end */
    ZPE_BAD_MAGIC = -3,       /* MZ or PE signature wrong */
    ZPE_UNSUPPORTED_MACHINE = -4, /* not x86-64 */
    ZPE_UNSUPPORTED_FORMAT = -5,  /* not PE32+ */
    ZPE_BAD_LAYOUT = -6,       /* e_lfanew/entry/sections out of range */
    ZPE_UNSUPPORTED_RELOC = -7, /* relocation type not implemented */
    ZPE_IMAGE_TOO_LARGE = -8,   /* bounded loader image-size policy */
    ZPE_TOO_MANY_IMPORTS = -9,
    ZPE_IMPORT_WORKSPACE = -10,
    ZPE_EXPORT_NOT_FOUND = -11,
    ZPE_FORWARDER_UNSUPPORTED = -12,
    ZPE_IMPORT_DLL_MISSING = -13
};

struct zpe_info {
    uint32_t image_size;      /* SizeOfImage */
    uint32_t header_size;     /* SizeOfHeaders */
    uint32_t entry_rva;       /* AddressOfEntryPoint */
    uint32_t section_count;
    uint32_t file_size;       /* input size passed in */
};

#define ZPE_MAX_SECTIONS 96U
#define ZPE_MAX_MAPPED_IMAGE_BYTES (256U*1024U*1024U)
#define ZPE_MAX_IMPORT_RECORDS 4096U
#define ZPE_MAX_IMPORT_MODULES 128U
#define ZPE_MAX_EXPORTS 65536U
#define ZPE_MAX_EXPORT_NAME_BYTES 256U
#define ZPE_SCN_MEM_EXECUTE 0x20000000U
#define ZPE_SCN_MEM_READ    0x40000000U
#define ZPE_SCN_MEM_WRITE   0x80000000U

/* Validated mapping metadata only; this does not allocate or execute pages. */
struct zpe_section_plan {
    uint32_t virtual_address;
    uint32_t virtual_size;
    uint32_t raw_offset;
    uint32_t raw_size;
    uint32_t mapped_size;    /* max(virtual_size, raw_size) */
    uint32_t zero_fill_size; /* mapped_size beyond bytes in the file */
    uint32_t characteristics;
};

struct zpe_load_plan {
    uint64_t preferred_image_base;
    uint32_t image_size;
    uint32_t header_size;
    uint32_t entry_rva;
    uint32_t section_count;
    struct zpe_section_plan sections[ZPE_MAX_SECTIONS];
};

/* Import metadata references names inside the mapped image by RVA. For an
 * ordinal import, name_rva is zero and ordinal is populated. */
struct zpe_import_record {
    uint32_t module_name_rva;
    uint32_t name_rva;
    uint32_t iat_slot_rva;
    uint16_t ordinal;
    uint8_t by_ordinal;
    uint8_t reserved;
};

struct zpe_loaded_module {
    const char *name;          /* DLL basename, case-insensitive match */
    const uint8_t *image;      /* mapped PE32+ image */
    uint32_t image_size;
    uint64_t load_base;        /* target address-space base */
};

struct zpe_iat_patch {
    uint32_t iat_slot_rva;
    uint64_t target_address;
};

/* Validate a full in-memory image.  file_size must equal the buffer
 * length; every declared offset is bounds-checked against it. */
int zpe_validate(const uint8_t *image, uint32_t file_size,
                 struct zpe_info *out_info);
/* Build failure-atomic, bounded section metadata after full validation. */
int zpe_build_load_plan(const uint8_t *image, uint32_t file_size,
                        struct zpe_load_plan *out_plan);

/* Copy validated PE headers/sections into a caller-owned image buffer. This
 * is host-side loader work only; it does not allocate process memory or set
 * page permissions. Input/output ranges must not overlap. */
int zpe_map_image(const uint8_t *file, uint32_t file_size,
                  uint8_t *mapped_image, uint32_t mapped_capacity);

/* Validate PE32+ import descriptors/thunks and return a bounded list of
 * import-name RVAs/ordinals. Caller supplies records and capacity; output
 * count and records remain unchanged if validation fails. */
int zpe_inspect_imports(const uint8_t *file, uint32_t file_size,
                        struct zpe_import_record *records,
                        uint32_t record_capacity, uint32_t *out_count);

/* Resolve a named or ordinal export in an already mapped PE32+ image. Forwarded
 * exports are detected and rejected until bounded multi-DLL resolution exists.
 * out_rva is unchanged on failure. */
int zpe_resolve_export(const uint8_t *mapped_image, uint32_t mapped_size,
                       const char *name, uint32_t name_length,
                       uint16_t ordinal, int by_ordinal,
                       uint32_t *out_rva);

/* Resolve all imports in a mapped main image against an explicit loaded-DLL
 * set, then patch IAT slots atomically. Caller supplies patch scratch; this
 * does not load DLLs, map protected pages or execute the process. */
int zpe_bind_mapped_imports(uint8_t *main_image, uint32_t mapped_size,
                            const struct zpe_loaded_module *modules,
                            uint32_t module_count,
                            struct zpe_iat_patch *scratch,
                            uint32_t scratch_capacity,
                            uint32_t *out_patch_count);

/* Apply only IMAGE_REL_BASED_DIR64 relocations to an already mapped PE image.
 * Validate the complete bounded relocation stream before changing any target.
 * Relocation RVAs refer to the mapped image, not the original file layout. */
int zpe_apply_dir64_relocations(uint8_t *mapped_image,
                                uint32_t mapped_size,
                                uint32_t reloc_rva,
                                uint32_t reloc_size,
                                uint64_t preferred_base,
                                uint64_t actual_base);

const char *zpe_result_str(int result);

#endif /* ZEROOS_COMPAT_PE_H */
