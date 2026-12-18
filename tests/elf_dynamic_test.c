/*
 * ZEROOS dynamic-linking core host tests (Stage 2).
 *
 * Covers the parser, SysV/GNU hash lookup, symbol reader, relocation planner
 * and layout planner documented in kernel/elf_dynamic.h. The embedded
 * self-test runs first; the assertions below add independent cases built
 * from the ELF64/x86-64 psABI layout so a regression in the offsets or the
 * relocation arithmetic fails here instead of in a boot probe.
 *
 * tools/test_elf_dynamic_real.py additionally runs the same functions
 * against a real gcc -pie / ld -shared image pair, so this file never has to
 * depend on a toolchain being present at `make hardware-core-test` time.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "elf_dynamic.h"

static int checks;

static void check(int cond, const char *what) {
    ++checks;
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", what);
        assert(cond);
    }
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
    p[2] = (uint8_t)((v >> 16) & 0xffU);
    p[3] = (uint8_t)((v >> 24) & 0xffU);
}

static void put64(uint8_t *p, uint64_t v) {
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

/* ------------------------------------------------------------------ */
/* A minimal but layout-correct ET_DYN fixture, built field by field.  */
/* ------------------------------------------------------------------ */

struct fixture {
    uint8_t bytes[0x3000];
    uint64_t size;
    uint32_t phnum;
    uint8_t *phdr;
    uint8_t *dyn;      /* file 0x2200 */
    uint64_t dyn_entries;
    uint8_t *dynstr;   /* file 0x280 */
    uint8_t *dynsym;   /* file 0x380 */
    uint8_t *hash;     /* file 0x680 */
    uint8_t *rela;     /* file 0x700 */
    uint8_t *jmprel;   /* file 0x880 */
    uint8_t *gnu_hash; /* file 0xa00 */
};

static void fixture_dt(struct fixture *f, int64_t tag, uint64_t value) {
    put64(f->dyn + f->dyn_entries * 16U, (uint64_t)tag);
    put64(f->dyn + f->dyn_entries * 16U + 8, value);
    ++f->dyn_entries;
}

/*
 * Build a PIE-shaped image:
 *   PT_LOAD  R-X  file [0,0x1000)      vaddr 0x1000
 *   PT_LOAD  R-W  file [0x2000,0x3000) vaddr 0x2000
 *   PT_DYNAMIC    file 0x2200          vaddr 0x2200
 *   PT_INTERP     file 0x200 (inside the R-X load at vaddr 0x1200)
 *   PT_GNU_RELRO  vaddr 0x2000 size 0x800
 * dynstr: "" @0, "target" @1, "helper" @8, "libz.so.1" @16, "soname.so" @26
 * dynsym: 0 undefined, 1 "target" GLOBAL defined @0x1000 (shndx 5),
 *         2 "helper" WEAK undefined, 3 "data" GLOBAL defined @0x2000
 */
static void fixture_build(struct fixture *f, int with_interp,
                          const char *interp_text) {
    memset(f->bytes, 0, sizeof(f->bytes));
    f->size = sizeof(f->bytes);
    f->dyn_entries = 0;

    uint8_t *b = f->bytes;
    b[0] = 0x7f; b[1] = 'E'; b[2] = 'L'; b[3] = 'F';
    b[4] = 2; b[5] = 1; b[6] = 1;
    put16(b + 16, ZEROOS_ELF_ET_DYN);
    put16(b + 18, 62U);
    put32(b + 20, 1U);
    put64(b + 24, 0x1000); /* e_entry */
    put64(b + 32, 64U);    /* e_phoff */
    put16(b + 52, 64U);    /* e_ehsize */
    put16(b + 54, 56U);    /* e_phentsize */
    f->phnum = with_interp ? 5U : 4U;
    put16(b + 56, (uint16_t)f->phnum);
    f->phdr = b + 64U;

    uint8_t *ph = f->phdr;
    /* PT_LOAD R-X */
    put32(ph, ZEROOS_PT_LOAD); put32(ph + 4, ZEROOS_PF_R | ZEROOS_PF_X);
    put64(ph + 8, 0); put64(ph + 16, 0x1000);
    put64(ph + 32, 0x1000); put64(ph + 40, 0x1000);
    put64(ph + 48, 4096); ph += 56;
    /* PT_LOAD R-W */
    put32(ph, ZEROOS_PT_LOAD); put32(ph + 4, ZEROOS_PF_R | ZEROOS_PF_W);
    put64(ph + 8, 0x2000); put64(ph + 16, 0x2000);
    put64(ph + 32, 0x1000); put64(ph + 40, 0x1000);
    put64(ph + 48, 4096); ph += 56;
    /* PT_DYNAMIC */
    put32(ph, ZEROOS_PT_DYNAMIC); put32(ph + 4, ZEROOS_PF_R | ZEROOS_PF_W);
    put64(ph + 8, 0x2200); put64(ph + 16, 0x2200);
    put64(ph + 32, 0x400); put64(ph + 40, 0x400);
    put64(ph + 48, 8); ph += 56;
    /* PT_GNU_RELRO */
    put32(ph, ZEROOS_PT_GNU_RELRO); put32(ph + 4, ZEROOS_PF_R);
    put64(ph + 8, 0x2000); put64(ph + 16, 0x2000);
    put64(ph + 32, 0); put64(ph + 40, 0x800);
    put64(ph + 48, 4096); ph += 56;
    if (with_interp) {
        memcpy(b + 0x200, interp_text, strlen(interp_text) + 1U);
        put32(ph, ZEROOS_PT_INTERP); put32(ph + 4, ZEROOS_PF_R);
        put64(ph + 8, 0x200); put64(ph + 16, 0x1200);
        put64(ph + 32, strlen(interp_text) + 1U);
        put64(ph + 40, strlen(interp_text) + 1U);
        put64(ph + 48, 1);
    }

    f->dyn = b + 0x2200;
    f->dynstr = b + 0x280;
    memcpy(f->dynstr + 1, "target", 7);
    memcpy(f->dynstr + 8, "helper", 7);
    memcpy(f->dynstr + 16, "libz.so.1", 10);
    memcpy(f->dynstr + 26, "soname.so", 10);

    f->dynsym = b + 0x380;
    /* symbol 1: target, GLOBAL FUNC, defined, value 0x1000 */
    put32(f->dynsym + 24, 1U);
    f->dynsym[24 + 4] = 0x12U;
    put16(f->dynsym + 24 + 6, 5U);
    put64(f->dynsym + 24 + 8, 0x1000);
    /* symbol 2: helper, WEAK FUNC, undefined */
    put32(f->dynsym + 48, 8U);
    f->dynsym[48 + 4] = 0x22U;
    put16(f->dynsym + 48 + 6, 0U);
    /* symbol 3: data, GLOBAL OBJECT, defined, value 0x2000 */
    put32(f->dynsym + 72, 26U);
    f->dynsym[72 + 4] = 0x11U;
    put16(f->dynsym + 72 + 6, 5U);
    put64(f->dynsym + 72 + 8, 0x2000);

    /* SysV hash: 4 buckets, 4 chains, only "target" (symbol 1) reachable. */
    f->hash = b + 0x680;
    put32(f->hash, 4U);
    put32(f->hash + 4, 4U);
    for (int i = 0; i < 4; ++i)
        put32(f->hash + 8 + (uint32_t)i * 4U, 0U);
    put32(f->hash + 8, 1U);           /* bucket[0] -> symbol 1 */
    put32(f->hash + 8 + 16U, 0U);     /* chain[0] */
    put32(f->hash + 8 + 20U, 0U);     /* chain[1] terminator */
    put32(f->hash + 8 + 24U, 0U);     /* chain[2] */
    put32(f->hash + 8 + 28U, 0U);     /* chain[3] */

    f->rela = b + 0x700;
    f->jmprel = b + 0x880;
    f->gnu_hash = b + 0xa00;
}

static void fixture_rel(struct fixture *f, uint32_t index, uint64_t offset,
                        uint32_t type, uint32_t sym, int64_t addend) {
    uint8_t *r = f->rela + (uint64_t)index * 24U;
    put64(r, offset);
    put64(r + 8, ((uint64_t)sym << 32) | type);
    put64(r + 16, (uint64_t)addend);
}

static void fixture_jmp(struct fixture *f, uint32_t index, uint64_t offset,
                        uint32_t type, uint32_t sym, int64_t addend) {
    uint8_t *r = f->jmprel + (uint64_t)index * 24U;
    put64(r, offset);
    put64(r + 8, ((uint64_t)sym << 32) | type);
    put64(r + 16, (uint64_t)addend);
}

/* Resolver matching the two-export library used in the tests. */
struct export_table {
    const char *name;
    uint64_t address;
};

static int export_lookup(void *context, const char *name, uint64_t *value_out) {
    const struct export_table *table = context;
    for (; table && table->name; ++table) {
        if (strcmp(table->name, name) == 0) {
            *value_out = table->address;
            return 0;
        }
    }
    return -ZEROOS_DYN_ENOSYM;
}

/* ------------------------------------------------------------------ */

static void test_parse_fields(void) {
    struct fixture f;
    struct zeroos_dyn_info info;
    struct zeroos_dyn_segment segs[ZEROOS_DYN_MAX_OBJECTS];
    uint32_t seg_count = 0;
    fixture_build(&f, 1, ZEROOS_DYN_INTERP_PATH);
    fixture_dt(&f, ZEROOS_DT_NEEDED, 16U);
    fixture_dt(&f, ZEROOS_DT_SONAME, 26U);
    fixture_dt(&f, ZEROOS_DT_STRTAB, 0x1280);
    fixture_dt(&f, ZEROOS_DT_STRSZ, 0x40);
    fixture_dt(&f, ZEROOS_DT_SYMTAB, 0x1380);
    fixture_dt(&f, ZEROOS_DT_SYMENT, 24U);
    fixture_dt(&f, ZEROOS_DT_HASH, 0x1680);
    fixture_dt(&f, ZEROOS_DT_RELA, 0x1700);
    fixture_dt(&f, ZEROOS_DT_RELASZ, 24U);
    fixture_dt(&f, ZEROOS_DT_RELAENT, 24U);
    fixture_dt(&f, ZEROOS_DT_JMPREL, 0x1880);
    fixture_dt(&f, ZEROOS_DT_PLTRELSZ, 24U);
    fixture_dt(&f, ZEROOS_DT_PLTREL, ZEROOS_DT_RELA);
    fixture_dt(&f, ZEROOS_DT_NULL, 0);

    check(zeroos_dyn_parse(f.bytes, f.size, &info, segs,
                           ZEROOS_DYN_MAX_OBJECTS, &seg_count) == 0,
          "parse: PIE fixture");
    check(info.valid && info.is_dyn, "parse: valid ET_DYN");
    check(info.has_interp && info.interp_ok, "parse: interp matches policy");
    check(info.needed_count == 1 && strcmp(info.needed[0].name, "libz.so.1") == 0,
          "parse: DT_NEEDED name decoded");
    check(info.soname_offset == 26U, "parse: DT_SONAME captured");
    check(seg_count == 2 && info.segment_count == 2, "parse: two PT_LOAD");
    check(info.load_min == 0x1000 && info.load_max == 0x3000,
          "parse: load range page-aligned");
    check(info.dynamic_offset == 0x2200, "parse: dynamic offset");
    check(info.strtab_offset == 0x280, "parse: strtab offset translated");
    check(info.symtab_offset == 0x380, "parse: symtab offset translated");
    check(info.hash_offset == 0x680, "parse: hash offset translated");
    check(info.rela_offset == 0x700 && info.relasz == 24U, "parse: rela");
    check(info.jmprel_offset == 0x880 && info.pltrelsz == 24U, "parse: jmprel");
    check(info.has_relro && info.relro_offset == 0x2000 &&
          info.relro_size == 0x800, "parse: relro");
    check(info.entry == 0x1000, "parse: entry");
}

static void test_interp_policy(void) {
    struct fixture f;
    struct zeroos_dyn_info info;
    fixture_build(&f, 1, "/lib/ld-linux-x86-64.so.2");
    fixture_dt(&f, ZEROOS_DT_NULL, 0);
    check(zeroos_dyn_parse(f.bytes, f.size, &info, 0, 0, 0) == 0,
          "interp: non-policy path still parses");
    check(info.has_interp && !info.interp_ok,
          "interp: non-policy path flagged not ok");

    /* Static ET_EXEC has no interp; it parses but is not dynamic. */
    fixture_build(&f, 0, 0);
    fixture_dt(&f, ZEROOS_DT_NULL, 0);
    put16(f.bytes + 16, ZEROOS_ELF_ET_EXEC);
    check(zeroos_dyn_parse(f.bytes, f.size, &info, 0, 0, 0) == 0 &&
          !info.is_dyn && !info.has_interp,
          "interp: ET_EXEC parses without dynamic facts");

    /* Unterminated interp is rejected. */
    fixture_build(&f, 1, ZEROOS_DYN_INTERP_PATH);
    fixture_dt(&f, ZEROOS_DT_NULL, 0);
    /* overwrite the terminating NUL by shortening filesz: build a file that
     * claims a longer string than it has bytes for. */
    struct fixture g;
    fixture_build(&g, 1, ZEROOS_DYN_INTERP_PATH);
    uint8_t *ph = g.phdr + 4U * 56U;
    put64(ph + 32, ZEROOS_DYN_INTERP_MAX + 8U); /* filesz past buffer limit */
    put64(ph + 40, ZEROOS_DYN_INTERP_MAX + 8U);
    check(zeroos_dyn_parse(g.bytes, g.size, &info, 0, 0, 0) != 0,
          "interp: oversized PT_INTERP rejected");
}

static void test_malformed_rejected(void) {
    struct fixture f;
    struct zeroos_dyn_info info;
    fixture_build(&f, 1, ZEROOS_DYN_INTERP_PATH);
    fixture_dt(&f, ZEROOS_DT_NULL, 0);

    check(zeroos_dyn_parse(f.bytes, 63U, &info, 0, 0, 0) != 0,
          "malformed: short buffer");
    check(zeroos_dyn_parse(0, f.size, &info, 0, 0, 0) != 0,
          "malformed: NULL image");
    check(zeroos_dyn_parse(f.bytes, f.size, 0, 0, 0, 0) != 0,
          "malformed: NULL info");

    uint8_t *b = f.bytes;
    uint8_t saved[8];
    memcpy(saved, b, 8);
    b[4] = 1; /* ELFCLASS32 */
    check(zeroos_dyn_parse(b, f.size, &info, 0, 0, 0) != 0,
          "malformed: ELFCLASS32");
    b[4] = 2; b[5] = 2; /* big-endian */
    check(zeroos_dyn_parse(b, f.size, &info, 0, 0, 0) != 0,
          "malformed: big-endian");
    memcpy(b, saved, 8);

    /* Non-x86-64 machine. */
    put16(b + 18, 40U);
    check(zeroos_dyn_parse(b, f.size, &info, 0, 0, 0) != 0,
          "malformed: wrong e_machine");
    put16(b + 18, 62U);

    /* phnum beyond the cap. */
    put16(b + 56, ZEROOS_DYN_MAX_PHDR + 1U);
    check(zeroos_dyn_parse(b, f.size, &info, 0, 0, 0) != 0,
          "malformed: phnum over cap");
    put16(b + 56, (uint16_t)f.phnum);

    /* Program-header table past the image. */
    put64(b + 32, f.size - 8U);
    check(zeroos_dyn_parse(b, f.size, &info, 0, 0, 0) != 0,
          "malformed: phdr table past end");
    put64(b + 32, 64U);

    /* PT_LOAD with filesz > memsz. */
    put64(f.phdr + 40, 0x10);
    check(zeroos_dyn_parse(b, f.size, &info, 0, 0, 0) != 0,
          "malformed: filesz > memsz");
    put64(f.phdr + 40, 0x1000);

    /* W^X violation: a segment both writable and executable. */
    put32(f.phdr + 4, ZEROOS_PF_R | ZEROOS_PF_W | ZEROOS_PF_X);
    check(zeroos_dyn_parse(b, f.size, &info, 0, 0, 0) != 0,
          "malformed: W+X segment");
    put32(f.phdr + 4, ZEROOS_PF_R | ZEROOS_PF_X);

    /* DT_DYNAMIC table without a DT_NULL terminator is rejected: the table
     * spans the whole 0x400 bytes with no terminator. */
    struct fixture g;
    fixture_build(&g, 1, ZEROOS_DYN_INTERP_PATH);
    for (uint64_t i = 0; i < 0x400 / 16U; ++i)
        put64(g.dyn + i * 16U, (uint64_t)ZEROOS_DT_SONAME);
    check(zeroos_dyn_parse(g.bytes, g.size, &info, 0, 0, 0) != 0,
          "malformed: unterminated dynamic table");

    /* Segment array smaller than the real count is refused rather than
     * silently truncated. */
    fixture_build(&f, 1, ZEROOS_DYN_INTERP_PATH);
    fixture_dt(&f, ZEROOS_DT_NULL, 0);
    struct zeroos_dyn_segment one[1];
    check(zeroos_dyn_parse(f.bytes, f.size, &info, one, 1U, 0) != 0,
          "malformed: segment array too small");
    /* capacity is only enforced when the caller asks for the segment list */
    check(zeroos_dyn_parse(f.bytes, f.size, &info, 0, 1U, 0) == 0,
          "parse: segment capacity ignored without output array");
}

static void test_symbols(void) {
    struct fixture f;
    struct zeroos_dyn_info info;
    uint64_t value = 0;
    fixture_build(&f, 1, ZEROOS_DYN_INTERP_PATH);
    fixture_dt(&f, ZEROOS_DT_STRTAB, 0x1280);
    fixture_dt(&f, ZEROOS_DT_STRSZ, 0x40);
    fixture_dt(&f, ZEROOS_DT_SYMTAB, 0x1380);
    fixture_dt(&f, ZEROOS_DT_SYMENT, 24U);
    fixture_dt(&f, ZEROOS_DT_HASH, 0x1680);
    fixture_dt(&f, ZEROOS_DT_NULL, 0);
    check(zeroos_dyn_parse(f.bytes, f.size, &info, 0, 0, 0) == 0,
          "symbols: parse");

    /* "target" is reachable from bucket[0] of the hash table. */
    put32(f.hash + 8 + (3U * 4U), 0U);
    check(zeroos_dyn_lookup_symbol(f.bytes, &info, "target", &value) == 0 &&
          value == 0x1000, "symbols: sysv hash hit");
    check(zeroos_dyn_lookup_symbol(f.bytes, &info, "helper", &value) ==
          -ZEROOS_DYN_ENOSYM, "symbols: undefined symbol not matched");
    check(zeroos_dyn_lookup_symbol(f.bytes, &info, "absent", &value) ==
          -ZEROOS_DYN_ENOSYM, "symbols: absent symbol");

    /* Direct symbol read: index 1 defined, index 2 undefined/weak. */
    uint64_t sym_value = 0;
    uint8_t bind = 0, defined = 0;
    const char *name = 0;
    check(zeroos_dyn_symbol(f.bytes, &info, 1, &sym_value, &bind, &defined,
                            &name) == 0 &&
          sym_value == 0x1000 && bind == ZEROOS_STB_GLOBAL && defined &&
          strcmp(name, "target") == 0, "symbols: defined sym read");
    check(zeroos_dyn_symbol(f.bytes, &info, 2, &sym_value, &bind, &defined,
                            &name) == 0 &&
          !defined && bind == ZEROOS_STB_WEAK &&
          strcmp(name, "helper") == 0, "symbols: undefined weak read");
}

static void test_gnu_hash_lookup(void) {
    struct fixture f;
    struct zeroos_dyn_info info;
    uint64_t value = 0;
    fixture_build(&f, 1, ZEROOS_DYN_INTERP_PATH);
    fixture_dt(&f, ZEROOS_DT_STRTAB, 0x1280);
    fixture_dt(&f, ZEROOS_DT_STRSZ, 0x40);
    fixture_dt(&f, ZEROOS_DT_SYMTAB, 0x1380);
    fixture_dt(&f, ZEROOS_DT_SYMENT, 24U);
    fixture_dt(&f, ZEROOS_DT_GNU_HASH, 0x1a00);
    fixture_dt(&f, ZEROOS_DT_NULL, 0);

    /* GNU hash table at file 0xa00: nbuckets=1, symoffset=1,
     * bloom_size=1, bloom_shift=5; bloom word covers every hash (all ones);
     * bucket[0]=1; chains from index 1: [hash("target"), hash("data")]. */
    uint8_t *gh = f.gnu_hash;
    uint32_t h_target = 5381U;
    for (const char *p = "target"; *p; ++p)
        h_target = h_target * 33U + (uint8_t)*p;
    uint32_t h_data = 5381U;
    for (const char *p = "data"; *p; ++p)
        h_data = h_data * 33U + (uint8_t)*p;
    put32(gh, 1U);
    put32(gh + 4, 1U);
    put32(gh + 8, 1U);
    put32(gh + 12, 5U);
    put64(gh + 16, ~0ULL);              /* bloom */
    put32(gh + 24, 1U);                 /* bucket[0] */
    /* chain[0] for symbol 1 (target): hash | 1 (end of chain) */
    put32(gh + 28, h_target | 1U);

    check(zeroos_dyn_parse(f.bytes, f.size, &info, 0, 0, 0) == 0 &&
          info.has_gnu_hash && info.gnu_hash_offset == 0xa00,
          "gnu hash: parse");
    check(zeroos_dyn_lookup_symbol(f.bytes, &info, "target", &value) == 0 &&
          value == 0x1000, "gnu hash: hit");
    check(zeroos_dyn_lookup_symbol(f.bytes, &info, "absent", &value) ==
          -ZEROOS_DYN_ENOSYM, "gnu hash: miss");
    (void)h_data;
}

static void test_reloc_plan(void) {
    struct fixture f;
    struct zeroos_dyn_info info;
    struct zeroos_dyn_reloc plan[8];
    uint32_t count = 0;
    fixture_build(&f, 1, ZEROOS_DYN_INTERP_PATH);
    fixture_dt(&f, ZEROOS_DT_STRTAB, 0x1280);
    fixture_dt(&f, ZEROOS_DT_STRSZ, 0x40);
    fixture_dt(&f, ZEROOS_DT_SYMTAB, 0x1380);
    fixture_dt(&f, ZEROOS_DT_SYMENT, 24U);
    fixture_dt(&f, ZEROOS_DT_RELA, 0x1700);
    fixture_dt(&f, ZEROOS_DT_RELASZ, 3U * 24U);
    fixture_dt(&f, ZEROOS_DT_RELAENT, 24U);
    fixture_dt(&f, ZEROOS_DT_JMPREL, 0x1880);
    fixture_dt(&f, ZEROOS_DT_PLTRELSZ, 24U);
    fixture_dt(&f, ZEROOS_DT_PLTREL, ZEROOS_DT_RELA);
    fixture_dt(&f, ZEROOS_DT_NULL, 0);
    fixture_rel(&f, 0, 0x2000, ZEROOS_R_X86_64_RELATIVE, 0, 0x1234);
    fixture_rel(&f, 1, 0x2008, ZEROOS_R_X86_64_64, 1, 0x10);
    fixture_rel(&f, 2, 0x2010, ZEROOS_R_X86_64_GLOB_DAT, 3, 0);
    fixture_jmp(&f, 0, 0x2018, ZEROOS_R_X86_64_JUMP_SLOT, 2, 0);

    check(zeroos_dyn_parse(f.bytes, f.size, &info, 0, 0, 0) == 0,
          "reloc: parse");
    const uint64_t bias = 0x00007f0000000000ULL;

    /* With an export table defining "helper" (symbol 2 is weak/undefined in
     * the main image, so it resolves through the resolver instead). */
    struct export_table exports[] = {
        { "helper", 0x5000 },
        { 0, 0 }
    };
    struct zeroos_dyn_resolver resolver = { exports, export_lookup };
    int n = zeroos_dyn_plan_relocs(f.bytes, &info, bias, &resolver, plan, 8U,
                                   &count);
    check(n == 4 && count == 4U, "reloc: four entries planned");
    /* 0: RELATIVE -> addend + bias */
    check(plan[0].type == ZEROOS_R_X86_64_RELATIVE &&
          plan[0].address == bias + 0x2000 &&
          plan[0].value == bias + 0x1234, "reloc: RELATIVE");
    /* 1: R_X86_64_64 against local symbol 1 (target @0x1000) + addend 0x10 */
    check(plan[1].type == ZEROOS_R_X86_64_64 &&
          plan[1].address == bias + 0x2008 &&
          plan[1].value == bias + 0x1000 + 0x10, "reloc: R_X86_64_64 local");
    /* 2: GLOB_DAT against local data symbol 3 (@0x2000) */
    check(plan[2].type == ZEROOS_R_X86_64_GLOB_DAT &&
          plan[2].address == bias + 0x2010 &&
          plan[2].value == bias + 0x2000, "reloc: GLOB_DAT local");
    /* 3: JUMP_SLOT against weak undefined "helper" resolved via resolver */
    check(plan[3].type == ZEROOS_R_X86_64_JUMP_SLOT &&
          plan[3].address == bias + 0x2018 &&
          plan[3].value == 0x5000, "reloc: JUMP_SLOT via resolver");

    /* Without a resolver, a weak undefined symbol resolves to zero. */
    n = zeroos_dyn_plan_relocs(f.bytes, &info, bias, 0, plan, 8U, &count);
    check(n == 4 && plan[3].value == 0, "reloc: weak undefined resolves 0");

    /* Strong undefined symbol without resolver fails the plan. */
    f.dynsym[48 + 4] = 0x12U; /* helper: GLOBAL instead of WEAK */
    check(zeroos_dyn_parse(f.bytes, f.size, &info, 0, 0, 0) == 0,
          "reloc: reparse");
    check(zeroos_dyn_plan_relocs(f.bytes, &info, bias, 0, plan, 8U, &count) ==
          -ZEROOS_DYN_ENOSYM, "reloc: unresolved strong symbol fails");
    f.dynsym[48 + 4] = 0x22U;

    /* Unsupported relocation type is refused, not skipped. */
    fixture_rel(&f, 1, 0x2008, 16U /* R_X86_64_TPOFF64 */, 1, 0);
    check(zeroos_dyn_plan_relocs(f.bytes, &info, bias, &resolver, plan, 8U,
                                 &count) == -ZEROOS_DYN_EUNSUP,
          "reloc: unsupported type refused");
    fixture_rel(&f, 1, 0x2008, ZEROOS_R_X86_64_64, 1, 0x10);

    /* Relocation target outside the image's load range is refused. */
    fixture_rel(&f, 0, 0x9000, ZEROOS_R_X86_64_RELATIVE, 0, 0);
    check(zeroos_dyn_plan_relocs(f.bytes, &info, bias, &resolver, plan, 8U,
                                 &count) == -ZEROOS_DYN_EBADELF,
          "reloc: out-of-range offset refused");
    fixture_rel(&f, 0, 0x2000, ZEROOS_R_X86_64_RELATIVE, 0, 0x1234);

    /* Output capacity too small fails rather than truncating the plan. */
    check(zeroos_dyn_plan_relocs(f.bytes, &info, bias, &resolver, plan, 2U,
                                 &count) == -ZEROOS_DYN_ENOMEM,
          "reloc: small capacity refused");

    /* Re-plan into a clean buffer: values are ready for 8-byte stores. */
    memset(plan, 0, sizeof(plan));
    n = zeroos_dyn_plan_relocs(f.bytes, &info, bias, &resolver, plan, 8U,
                               &count);
    check(n == 4 && plan[1].value == bias + 0x1010 &&
          plan[3].value == 0x5000 && plan[0].value == bias + 0x1234,
          "reloc: values ready for 8-byte store");
}

static void test_layout(void) {
    uint64_t spans[3] = { 0x2000, 0x1800, 0x1001 };
    uint64_t mins[3] = { 0x1000, 0x2000, 0x0 };
    uint64_t biases[3] = { 0, 0, 0 };
    int error = 0;
    check(zeroos_dyn_plan_layout(spans, mins, 3U, biases, &error) == 0 &&
          error == 0, "layout: three objects fit");
    check(biases[0] == ZEROOS_DYN_LOAD_BASE - 0x1000, "layout: object 0 bias");
    check(biases[1] == ZEROOS_DYN_LOAD_BASE + 0x2000 - 0x2000,
          "layout: object 1 bias");
    /* 0x1001 span rounds up to 0x2000 */
    check(biases[2] == ZEROOS_DYN_LOAD_BASE + 0x4000 - 0x0,
          "layout: object 2 bias (page rounded)");

    /* A span that would cross the limit is refused. */
    uint64_t big[2] = { ZEROOS_DYN_LIMIT - ZEROOS_DYN_LOAD_BASE, 0x2000 };
    uint64_t good_mins[2] = { 0, 0 };
    check(zeroos_dyn_plan_layout(big, good_mins, 2U, biases, &error) ==
          -ZEROOS_DYN_ENOMEM && error == ZEROOS_DYN_ENOMEM,
          "layout: overflow past limit refused");
    check(zeroos_dyn_plan_layout(0, mins, 1U, biases, &error) ==
          -ZEROOS_DYN_EINVAL, "layout: NULL spans");
    check(zeroos_dyn_plan_layout(spans, mins, 0U, biases, &error) ==
          -ZEROOS_DYN_EINVAL, "layout: zero count");
    /* load_min above the load base cannot be biased downwards. */
    uint64_t bad_mins[1] = { ZEROOS_DYN_LOAD_BASE + 1U };
    check(zeroos_dyn_plan_layout(spans, bad_mins, 1U, biases, &error) ==
          -ZEROOS_DYN_EINVAL, "layout: load_min above base refused");
}

static void test_embedded_self_test(void) {
    check(zeroos_elf_dynamic_self_test() == 0,
          "embedded dynamic-core self-test passes");
}

int main(void) {
    test_embedded_self_test();
    test_parse_fields();
    test_interp_policy();
    test_malformed_rejected();
    test_symbols();
    test_gnu_hash_lookup();
    test_reloc_plan();
    test_layout();
    printf("elf-dynamic-test: checks=%d PASS\n", checks);
    return 0;
}
