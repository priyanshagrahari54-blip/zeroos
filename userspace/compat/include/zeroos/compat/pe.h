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
    ZPE_BAD_LAYOUT = -6,      /* e_lfanew/entry/sections out of range */
    ZPE_WX_VIOLATION = -7,    /* section requests write+execute */
    ZPE_NOSPACE = -8          /* mapping buffer too small */
};

struct zpe_info {
    uint32_t image_size;      /* SizeOfImage */
    uint32_t header_size;     /* SizeOfHeaders */
    uint32_t entry_rva;       /* AddressOfEntryPoint */
    uint32_t section_count;
    uint32_t file_size;       /* input size passed in */
};

/* Validate a full in-memory image.  file_size must equal the buffer
 * length; every declared offset is bounds-checked against it. */
int zpe_validate(const uint8_t *image, uint32_t file_size,
                 struct zpe_info *out_info);

const char *zpe_result_str(int result);

/* --- loader stage 2: section table, imports, image mapping ---------- */

/* Section permission bits derived from IMAGE_SCN_* characteristics.
 * The ZEROOS loader enforces W^X: a section that requests both write
 * and execute is rejected at map time (ZPE_WX_VIOLATION), so a hostile
 * PE cannot ask for a mutable executable region. */
#define ZPE_SEC_EXEC  0x1u
#define ZPE_SEC_READ  0x2u
#define ZPE_SEC_WRITE 0x4u
#define ZPE_SEC_CODE  0x8u

#define ZPE_MAX_SECTIONS 96u
#define ZPE_MAX_IMPORTS  32u

struct zpe_section {
    char name[9];             /* 8-char COFF name, NUL-padded */
    uint32_t virtual_address; /* RVA in the mapped image */
    uint32_t virtual_size;    /* declared virtual size */
    uint32_t raw_offset;      /* file offset of raw data */
    uint32_t raw_size;        /* raw data size */
    uint32_t characteristics; /* IMAGE_SCN_* bits */
    uint32_t permissions;     /* ZPE_SEC_* mask for the VMM */
};

struct zpe_import {
    char dll[64];             /* imported module name, NUL-terminated */
    uint32_t first_thunk_rva; /* IMAGE_FIRST_THUNK in the image */
    uint32_t name_count;      /* imports by name */
    uint32_t ordinal_count;   /* imports by ordinal */
};

/* Extract the section table after a successful zpe_validate.  Fails
 * with ZPE_TRUNCATED when max is smaller than the declared count —
 * callers never receive a silently truncated table. */
int zpe_parse_sections(const uint8_t *image, uint32_t file_size,
                       struct zpe_section *out, uint32_t max,
                       uint32_t *count);

/* Parse the import directory (data directory 1): each descriptor's
 * DLL name and its import name/ordinal thunks, every RVA translated
 * through the section table and bounds-checked against file_size.
 * A missing terminator or an out-of-range RVA is ZPE_TRUNCATED. */
int zpe_parse_imports(const uint8_t *image, uint32_t file_size,
                      struct zpe_import *out, uint32_t max,
                      uint32_t *count);

/* Map the image into a caller-owned buffer of memory_cap bytes:
 * zero-fill SizeOfImage, copy headers, copy each section's raw bytes
 * to its RVA.  Validates first, refuses W+X sections and refuses to
 * write past memory_cap.  The resulting permissions per section are
 * available through zpe_parse_sections for the caller's VMM. */
int zpe_map_image(const uint8_t *image, uint32_t file_size,
                  uint8_t *memory, uint32_t memory_cap,
                  struct zpe_info *out_info);

/* IMAGE_SCN_* -> ZPE_SEC_* permission mask. */
uint32_t zpe_section_permissions(uint32_t characteristics);

#endif /* ZEROOS_COMPAT_PE_H */
