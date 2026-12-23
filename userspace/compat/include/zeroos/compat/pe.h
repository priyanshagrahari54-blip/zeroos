/* PE/COFF image header validation + import-directory parsing/binding
 * (Stage 5 part C — first loader stages; import binding Stage 8).
 * Validates DOS/PE/COFF/optional headers and the section table
 * against truncation and out-of-bounds fields with explicit
 * diagnostics, walks the import descriptor/thunk tables into bounded
 * caller storage, and binds resolved DLLs through a caller resolver.
 * Binding does not execute foreign code; it records which imports a
 * loader could satisfy and pins each dependency through the resolver
 * (unwinding every pin if any dependency is missing, like Win32).
 * Host-testable, freestanding-safe. */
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
    ZPE_NOSPACE = -7,         /* more imports than caller storage holds */
    ZPE_NOTFOUND = -8         /* an imported DLL could not be resolved */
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

/* --- import directory ---------------------------------------------------
 * Bounded shapes: at most ZPE_MAX_IMPORT_DLLS descriptors and
 * ZPE_MAX_IMPORT_SYMS symbols per DLL are materialised; anything
 * larger is refused with ZPE_NOSPACE, never silently truncated. */
#define ZPE_MAX_IMPORT_DLLS 8
#define ZPE_MAX_IMPORT_SYMS 16
#define ZPE_IMPORT_NAME 32    /* DLL name buffer, including NUL */
#define ZPE_IMPORT_SYM 24     /* symbol name buffer, including NUL */
#define ZPE_NO_MISSING 0xffffffffu

struct zpe_import_sym {
    char name[ZPE_IMPORT_SYM]; /* empty when by_ordinal */
    uint16_t ordinal;
    uint8_t by_ordinal;
};

struct zpe_import_dll {
    char name[ZPE_IMPORT_NAME];
    struct zpe_import_sym syms[ZPE_MAX_IMPORT_SYMS];
    uint32_t count;
};

/* Parse the import directory of a validated PE32+ x86-64 image into
 * caller storage (out_cap entries).  OriginalFirstThunk is preferred,
 * FirstThunk used when OFT is zero, per the PE format.  Every RVA is
 * translated through the section table and every string/thunk read is
 * bounds-checked against the file; malformed tables fail with
 * ZPE_TRUNCATED (ran past the file) or ZPE_BAD_LAYOUT (not file-backed
 * or over-long string) — never a partial success.  An image without
 * an import directory parses to *out_count == 0, ZPE_OK. */
int zpe_parse_imports(const uint8_t *image, uint32_t file_size,
                      struct zpe_import_dll *out, uint32_t out_cap,
                      uint32_t *out_count);

/* Binding outcome.  symbols_bound counts symbols of DLLs that the
 * resolver accepted during the attempt; on failure the resolver
 * contract requires the caller-side pins to be unwound (see
 * zcompat_bind_imports), so a refused bind leaves no pin behind. */
struct zpe_import_report {
    uint32_t dlls;          /* descriptors walked */
    uint32_t dlls_loaded;   /* resolver accepted */
    uint32_t symbols;       /* total import symbols seen */
    uint32_t symbols_bound; /* symbols from accepted DLLs */
    uint32_t missing_dlls;
    uint32_t first_missing; /* descriptor index, or ZPE_NO_MISSING */
};

/* Resolve every descriptor through `resolve` (nonzero return = the
 * DLL is present and pinned by the resolver; zero = missing).
 * Returns ZPE_OK only when every DLL resolved; ZPE_NOTFOUND when at
 * least one is missing — the report is filled either way so the
 * caller can see exactly what a loader would refuse. */
int zpe_bind_imports(const struct zpe_import_dll *imports, uint32_t count,
                     int (*resolve)(void *ctx, const char *dll_name),
                     void *ctx, struct zpe_import_report *report);

#endif /* ZEROOS_COMPAT_PE_H */
