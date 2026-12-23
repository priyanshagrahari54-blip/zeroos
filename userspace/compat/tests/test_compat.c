/* Windows compatibility core tests — standalone binary, exit-code gated
 * from `make compat-check`.  Mirrors the desktop harness counters. */
#include <stdio.h>
#include <string.h>
#include <zeroos/compat/compat.h>
#include <zeroos/compat/pe.h>

static int checks, failures;
static const char *current = "";

#define CHECK(expr)                                                          \
    do {                                                                     \
        ++checks;                                                            \
        if (!(expr)) {                                                       \
            ++failures;                                                      \
            fprintf(stderr, "FAIL %s:%d [%s] %s\n", __FILE__, __LINE__,      \
                    current, #expr);                                         \
        }                                                                    \
    } while (0)
#define MK_TWO_SECTIONS() do {                                              \
        MK_BASE();                                                          \
        img[0x86]=2;                                                        \
        img[0x1b8]=0x00; img[0x1b9]=0x01;                                   \
        img[0x1bc]=0x00; img[0x1bd]=0x03;                                   \
    } while (0)

#define RUN(fn)                                                              \
    do {                                                                     \
        current = #fn;                                                       \
        fn();                                                                \
    } while (0)

static void test_lifecycle(void) {
    struct zcompat c;
    enum zcompat_app_state st;

    zcompat_init(&c);
    CHECK(zcompat_install(&c, "NoteApp", 12) == ZCOMPAT_OK);
    CHECK(zcompat_install(&c, "NoteApp", 12) == ZCOMPAT_BADSTATE);
    CHECK(zcompat_state(&c, "NoteApp", &st) == ZCOMPAT_OK);
    CHECK(st == ZCOMPAT_APP_INSTALLED);

    /* INSTALLED != RUNNING: starting is a distinct, explicit move. */
    CHECK(zcompat_start(&c, "NoteApp", 4096) == ZCOMPAT_OK);
    CHECK(zcompat_state(&c, "NoteApp", &st) == ZCOMPAT_OK);
    CHECK(st == ZCOMPAT_APP_RUNNING);
    CHECK(zcompat_start(&c, "NoteApp", 1) == ZCOMPAT_BADSTATE);
    CHECK(zcompat_stop(&c, "Mystery") == ZCOMPAT_NOTFOUND);

    /* Stop releases ALL residency: dormant when unused. */
    CHECK(zcompat_stop(&c, "NoteApp") == ZCOMPAT_OK);
    CHECK(zcompat_stop(&c, "NoteApp") == ZCOMPAT_BADSTATE);
    for (uint32_t i = 0; i < ZCOMPAT_MAX_APPS; ++i)
        if (c.apps[i].used)
            CHECK(c.apps[i].resident_bytes == 0);

    /* Crash only from RUNNING; recovery is an explicit start. */
    CHECK(zcompat_start(&c, "NoteApp", 2048) == ZCOMPAT_OK);
    CHECK(zcompat_crash(&c, "NoteApp") == ZCOMPAT_OK);
    CHECK(zcompat_state(&c, "NoteApp", &st) == ZCOMPAT_OK);
    CHECK(st == ZCOMPAT_APP_STOPPED);
    for (uint32_t i = 0; i < ZCOMPAT_MAX_APPS; ++i)
        if (c.apps[i].used)
            CHECK(c.apps[i].resident_bytes == 0);
    CHECK(zcompat_crash(&c, "NoteApp") == ZCOMPAT_BADSTATE);
    CHECK(zcompat_start(&c, "NoteApp", 1024) == ZCOMPAT_OK);

    /* Uninstall refuses while running. */
    CHECK(zcompat_uninstall(&c, "NoteApp") == ZCOMPAT_BADSTATE);
    CHECK(zcompat_stop(&c, "NoteApp") == ZCOMPAT_OK);
    CHECK(zcompat_uninstall(&c, "NoteApp") == ZCOMPAT_OK);
    CHECK(zcompat_state(&c, "NoteApp", &st) == ZCOMPAT_NOTFOUND);
    CHECK(zcompat_install(&c, "", 1) == ZCOMPAT_BADARG);
}

static void test_capacity(void) {
    struct zcompat c;
    char name[16];

    zcompat_init(&c);
    for (uint32_t i = 0; i < ZCOMPAT_MAX_APPS; ++i) {
        name[0] = 'A';
        name[1] = (char)('0' + i);
        name[2] = 0;
        CHECK(zcompat_install(&c, name, 1) == ZCOMPAT_OK);
    }
    CHECK(zcompat_install(&c, "overflow", 1) == ZCOMPAT_NOSPACE);
}

static void test_paths(void) {
    struct zcompat c;
    char out[ZCOMPAT_PATH];

    zcompat_init(&c);
    CHECK(zcompat_add_drive(&c, 'C', "/data/win-c") == ZCOMPAT_OK);
    CHECK(zcompat_add_drive(&c, 'c', "/data/other") == ZCOMPAT_BADSTATE);
    CHECK(zcompat_add_drive(&c, 'D', "relative/path") == ZCOMPAT_BADARG);

    CHECK(zcompat_translate_path(&c, "C:\\Users\\a\\x.txt", out,
                                 sizeof(out)) == ZCOMPAT_OK);
    CHECK(strcmp(out, "/data/win-c/Users/a/x.txt") == 0);
    CHECK(zcompat_translate_path(&c, "c:/docs/y.txt", out,
                                 sizeof(out)) == ZCOMPAT_OK);
    CHECK(strcmp(out, "/data/win-c/docs/y.txt") == 0);

    /* Explicit diagnostics: UNC, unknown drive, NTFS stream. */
    CHECK(zcompat_translate_path(&c, "\\\\srv\\share\\f", out,
                                 sizeof(out)) == ZCOMPAT_UNSUPPORTED);
    CHECK(zcompat_translate_path(&c, "Z:\\f", out, sizeof(out)) ==
          ZCOMPAT_NOTFOUND);
    CHECK(zcompat_translate_path(&c, "C:\\a.txt:stream", out,
                                 sizeof(out)) == ZCOMPAT_UNSUPPORTED);
    CHECK(zcompat_translate_path(&c, "C:", out, sizeof(out)) ==
          ZCOMPAT_BADARG);
    CHECK(c.stats.path_rejected == 4);
    CHECK(c.stats.path_translated == 2);
}

static void test_registry(void) {
    struct zcompat c;
    char out[ZCOMPAT_PATH];
    int writable = 0;
    static const char sz[] = "value";
    static const uint8_t bin[3] = {1, 2, 3};

    zcompat_init(&c);
    CHECK(zcompat_add_hive(&c, "HKLM", "/system/windows/hklm", 0) ==
          ZCOMPAT_OK);
    CHECK(zcompat_add_hive(&c, "HKCU", "/system/windows/hkcu", 1) ==
          ZCOMPAT_OK);
    CHECK(zcompat_add_hive(&c, "HKLM", "/dup", 1) == ZCOMPAT_BADSTATE);

    CHECK(zcompat_reg_resolve(&c, "HKLM\\Software\\Vendor\\App", out,
                              sizeof(out), &writable) == ZCOMPAT_OK);
    CHECK(strcmp(out, "/system/windows/hklm/Software/Vendor/App") == 0);
    CHECK(writable == 0);
    CHECK(zcompat_reg_resolve(&c, "HKCU\\Env", out, sizeof(out),
                              &writable) == ZCOMPAT_OK);
    CHECK(writable == 1);
    /* Unknown hive: explicit unsupported, never silently emulated. */
    CHECK(zcompat_reg_resolve(&c, "HKXX\\Ghost", out, sizeof(out),
                              &writable) == ZCOMPAT_UNSUPPORTED);
    CHECK(c.stats.reg_rejected == 1);

    CHECK(zcompat_reg_validate_value("k", ZCOMPAT_REG_SZ, sz,
                                     sizeof(sz)) == ZCOMPAT_OK);
    CHECK(zcompat_reg_validate_value("k", ZCOMPAT_REG_SZ, "abc", 3) ==
          ZCOMPAT_ERR);
    CHECK(zcompat_reg_validate_value("k", ZCOMPAT_REG_DWORD, bin, 3) ==
          ZCOMPAT_ERR);
    CHECK(zcompat_reg_validate_value("k", ZCOMPAT_REG_DWORD, bin, 4) ==
          ZCOMPAT_OK);
    CHECK(zcompat_reg_validate_value("k", ZCOMPAT_REG_BINARY, bin, 3) ==
          ZCOMPAT_OK);
    CHECK(zcompat_reg_validate_value("k", (enum zcompat_reg_type)99, bin,
                                     3) == ZCOMPAT_UNSUPPORTED);
    CHECK(zcompat_reg_validate_value("", ZCOMPAT_REG_DWORD, bin, 4) ==
          ZCOMPAT_BADARG);
}

static void test_dlls(void) {
    struct zcompat c;
    uint32_t h1 = 0, h2 = 0, rc = 0;

    zcompat_init(&c);
    CHECK(zcompat_dll_load(&c, "USER32.dll", &h1) == ZCOMPAT_OK);
    CHECK(h1 != 0);
    CHECK(zcompat_dll_load(&c, "user32.DLL", &h2) == ZCOMPAT_OK);
    CHECK(h1 == h2); /* case-insensitive singleton */
    CHECK(zcompat_dll_refcount(&c, "User32.dll", &rc) == ZCOMPAT_OK);
    CHECK(rc == 2);
    CHECK(zcompat_dll_unload(&c, "user32.dll") == ZCOMPAT_OK);
    CHECK(zcompat_dll_refcount(&c, "USER32.dll", &rc) == ZCOMPAT_OK);
    CHECK(rc == 1);
    CHECK(zcompat_dll_unload(&c, "USER32.dll") == ZCOMPAT_OK);
    CHECK(zcompat_dll_refcount(&c, "USER32.dll", &rc) == ZCOMPAT_NOTFOUND);
    CHECK(zcompat_dll_unload(&c, "USER32.dll") == ZCOMPAT_NOTFOUND);
    CHECK(c.stats.dll_missing == 1);
    CHECK(zcompat_dll_load(&c, "", &h1) == ZCOMPAT_BADARG);
    CHECK(zcompat_dll_load(&c, "ok.dll", 0) == ZCOMPAT_BADARG);
}


static void test_pe(void) {
    static uint8_t img[1024];
    struct zpe_info info;
    int rc;

    /* minimal valid x86-64 PE32+ skeleton */
#define MK_BASE() do {                                                      \
        memset(img, 0, sizeof(img));                                        \
        img[0]='M'; img[1]='Z';                                             \
        img[0x3c]=0x80;                                                     \
        img[0x80]='P'; img[0x81]='E';                                       \
        img[0x84]=0x64; img[0x85]=0x86;                                     \
        img[0x86]=1;                                                        \
        img[0x94]=0xf0; img[0x95]=0;                                        \
        img[0x98]=0x0b; img[0x99]=0x02;                                     \
        img[0xA8]=0x10;                                                     \
        img[0xD0]=0x00; img[0xD1]=0x10;                                     \
        img[0xD4]=0x00; img[0xD5]=0x02;                                     \
        img[0x190]=0x00; img[0x191]=0x01;                                   \
        img[0x194]=0x00; img[0x195]=0x02;                                   \
    } while (0)

    MK_BASE();
    rc = zpe_validate(img, sizeof(img), &info);
    CHECK(rc == ZPE_OK);
    CHECK(info.image_size == 0x1000);
    CHECK(info.section_count == 1);
    CHECK(info.entry_rva == 0x10);
    CHECK(info.file_size == sizeof(img));
    CHECK(zpe_result_str(ZPE_OK) != NULL);
    CHECK(zpe_result_str(ZPE_BAD_MAGIC) != NULL);
    CHECK(zpe_result_str(-99) != NULL);

    CHECK(zpe_validate(NULL, 512, &info) == ZPE_BADARG);
    CHECK(zpe_validate(img, 10, &info) == ZPE_TRUNCATED);

    MK_BASE(); img[1]='X';
    CHECK(zpe_validate(img, 512, &info) == ZPE_BAD_MAGIC);

    MK_BASE(); img[0x3c]=0x00; img[0x3d]=0x10; /* e_lfanew > file */
    CHECK(zpe_validate(img, 512, &info) == ZPE_BAD_LAYOUT);
    MK_BASE(); img[0x3c]=0x10;                 /* e_lfanew < 64 */
    CHECK(zpe_validate(img, 512, &info) == ZPE_BAD_LAYOUT);

    MK_BASE(); img[0x81]='X';                   /* PE signature */
    CHECK(zpe_validate(img, 512, &info) == ZPE_BAD_MAGIC);

    MK_BASE(); img[0x84]=0x4c; img[0x85]=0x01;  /* i386 machine */
    CHECK(zpe_validate(img, 512, &info) == ZPE_UNSUPPORTED_MACHINE);

    MK_BASE(); img[0x98]=0x0b; img[0x99]=0x01;  /* PE32 not PE32+ */
    CHECK(zpe_validate(img, 512, &info) == ZPE_UNSUPPORTED_FORMAT);

    /* Declared optional header does not contain SizeOfImage/Headers. */
    MK_BASE(); img[0x94]=24; img[0x95]=0;
    CHECK(zpe_validate(img, 512, &info) == ZPE_TRUNCATED);

    MK_BASE(); img[0x86]=40;                    /* section table overrun */
    CHECK(zpe_validate(img, 512, &info) == ZPE_TRUNCATED);

    MK_BASE(); img[0x86]=0;                     /* zero sections */
    CHECK(zpe_validate(img, 512, &info) == ZPE_BAD_LAYOUT);

    MK_BASE(); img[0xA8]=0x00; img[0xA9]=0x20;  /* entry > image size */
    CHECK(zpe_validate(img, 512, &info) == ZPE_BAD_LAYOUT);

    MK_BASE(); img[0xD4]=0x00; img[0xD5]=0x10;  /* headers > file */
    CHECK(zpe_validate(img, 512, &info) == ZPE_BAD_LAYOUT);

    MK_BASE(); img[0x94]=0xff; img[0x95]=0xff;  /* opt hdr beyond file */
    CHECK(zpe_validate(img, 512, &info) == ZPE_TRUNCATED);

    MK_BASE(); img[0x194]=0x00; img[0x195]=0x10; /* section VA outside image */
    CHECK(zpe_validate(img,512,&info)==ZPE_BAD_LAYOUT);

    MK_BASE(); img[0x198]=0x01; img[0x19c]=0x00; img[0x19d]=0x04;
    /* raw range exceeds file */
    CHECK(zpe_validate(img,512,&info)==ZPE_BAD_LAYOUT);

    MK_BASE(); img[0x194]=0x00; img[0x195]=0x01; /* overlaps headers */
    CHECK(zpe_validate(img,512,&info)==ZPE_BAD_LAYOUT);

    MK_BASE(); img[0xD4]=0x00; img[0xD5]=0x01; /* table not in headers */
    CHECK(zpe_validate(img,512,&info)==ZPE_BAD_LAYOUT);

    MK_TWO_SECTIONS();
    CHECK(zpe_validate(img,sizeof(img),&info)==ZPE_OK);
    MK_TWO_SECTIONS();
    img[0x1bc]=0x80; img[0x1bd]=0x02; /* virtual ranges overlap */
    CHECK(zpe_validate(img,sizeof(img),&info)==ZPE_BAD_LAYOUT);
    MK_TWO_SECTIONS();
    img[0x198]=0x20; img[0x19c]=0x00; img[0x19d]=0x02;
    img[0x1c0]=0x20; img[0x1c4]=0x10; img[0x1c5]=0x02;
    CHECK(zpe_validate(img,sizeof(img),&info)==ZPE_BAD_LAYOUT);
#undef MK_BASE
#undef MK_TWO_SECTIONS
}

extern void test_android_suite(int *p_checks, int *p_failures);

/* --- Stage 8: PE import parsing + binding ------------------------------ */
static void imp_put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static void imp_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void imp_put64(uint8_t *p, uint64_t v) {
    imp_put32(p, (uint32_t)v); imp_put32(p + 4, (uint32_t)(v >> 32));
}

static uint8_t imp_img[1024];

/* One section VA 0x1000 / raw off 0x200 (VirtualSize 0x400, raw 0x200).
 * Import dir RVA 0x1000 (off 0x200): desc0 KERNEL32.dll via OFT 0x1080
 * (CreateFileA by name, ordinal 42), desc1 MISSING.dll via OFT 0x1090
 * (MissingFunc), then the null terminator.  FT arrays mirror OFT. */
static void build_import_image(void) {
    memset(imp_img, 0, sizeof(imp_img));
    imp_img[0] = 'M'; imp_img[1] = 'Z';
    imp_put32(imp_img + 0x3c, 0x80);
    imp_img[0x80] = 'P'; imp_img[0x81] = 'E';
    imp_put16(imp_img + 0x84, 0x8664);   /* machine x86-64 */
    imp_put16(imp_img + 0x86, 1);        /* one section */
    imp_put16(imp_img + 0x94, 0xf0);     /* optional header size */
    imp_put16(imp_img + 0x98, 0x20b);    /* PE32+ */
    imp_put32(imp_img + 0xA8, 0x10);     /* entry point */
    imp_put32(imp_img + 0xD0, 0x2000);   /* SizeOfImage */
    imp_put32(imp_img + 0xD4, 0x200);    /* SizeOfHeaders */
    imp_put32(imp_img + 0x98 + 108, 16); /* NumberOfRvaAndSizes */
    imp_put32(imp_img + 0x98 + 120, 0x1000); /* import directory RVA */
    imp_put32(imp_img + 0x98 + 124, 60);     /* import directory size */
    imp_put32(imp_img + 0x190, 0x400);   /* section VirtualSize */
    imp_put32(imp_img + 0x194, 0x1000);  /* section VirtualAddress */
    imp_put32(imp_img + 0x198, 0x200);   /* SizeOfRawData */
    imp_put32(imp_img + 0x19C, 0x200);   /* PointerToRawData */
    imp_put32(imp_img + 0x200, 0x1080);  /* desc0 OriginalFirstThunk */
    imp_put32(imp_img + 0x20C, 0x1040);  /* desc0 Name */
    imp_put32(imp_img + 0x210, 0x10A8);  /* desc0 FirstThunk */
    imp_put32(imp_img + 0x214, 0x1098);  /* desc1 OFT */
    imp_put32(imp_img + 0x220, 0x1058);  /* desc1 Name */
    imp_put32(imp_img + 0x224, 0x10C0);  /* desc1 FT */
    memcpy(imp_img + 0x240, "KERNEL32.dll", 13);
    memcpy(imp_img + 0x258, "MISSING.dll", 12);
    /* Thunk arrays (each NUL-terminated, none overlapping):
     * OFT0 0x280 [hnA, ord42, 0] | OFT1 0x298 [hnB, 0]
     * FT0  0x2A8  [hnA, ord42, 0] | FT1  0x2C0  [hnB, 0] */
    imp_put64(imp_img + 0x280, 0x1100);                /* OFT0: hint/name A */
    imp_put64(imp_img + 0x288, 0x800000000000002AULL); /* OFT0: ordinal 42 */
    imp_put64(imp_img + 0x298, 0x1120);                /* OFT1: hint/name B */
    imp_put64(imp_img + 0x2A8, 0x1100);                /* FT0 mirrors OFT0 */
    imp_put64(imp_img + 0x2B0, 0x800000000000002AULL);
    imp_put64(imp_img + 0x2C0, 0x1120);                /* FT1 mirrors OFT1 */
    imp_put16(imp_img + 0x300, 0);
    memcpy(imp_img + 0x302, "CreateFileA", 12);
    imp_put16(imp_img + 0x320, 3);
    memcpy(imp_img + 0x322, "MissingFunc", 12);
}

static int resolve_all(void *ctx, const char *name) {
    int *calls = ctx;
    (*calls)++;
    (void)name;
    return 1;
}

static int resolve_kernel_only(void *ctx, const char *name) {
    int *calls = ctx;
    (*calls)++;
    return strcmp(name, "KERNEL32.dll") == 0;
}

static void test_pe_imports(void) {
    struct zpe_import_dll imps[ZPE_MAX_IMPORT_DLLS];
    struct zpe_import_report rep;
    struct zcompat c;
    uint32_t n = 99, handle = 0, rc_count = 0, i;
    int calls = 0;

    build_import_image();
    CHECK(zpe_parse_imports(imp_img, sizeof(imp_img), imps,
                            ZPE_MAX_IMPORT_DLLS, &n) == ZPE_OK);
    CHECK(n == 2);
    CHECK(strcmp(imps[0].name, "KERNEL32.dll") == 0);
    CHECK(imps[0].count == 2);
    CHECK(strcmp(imps[0].syms[0].name, "CreateFileA") == 0);
    CHECK(!imps[0].syms[0].by_ordinal);
    CHECK(imps[0].syms[1].by_ordinal && imps[0].syms[1].ordinal == 42);
    CHECK(strcmp(imps[1].name, "MISSING.dll") == 0);
    CHECK(imps[1].count == 1);
    CHECK(strcmp(imps[1].syms[0].name, "MissingFunc") == 0);
    CHECK(zpe_result_str(ZPE_NOTFOUND) != NULL);
    CHECK(zpe_result_str(ZPE_NOSPACE) != NULL);

    /* Binder against the registry: MISSING.dll absent -> refused,
     * report complete, and the KERNEL32 pin is unwound. */
    zcompat_init(&c);
    CHECK(zcompat_dll_load(&c, "kernel32.DLL", &handle) == ZCOMPAT_OK);
    CHECK(zcompat_bind_imports(&c, imps, n, &rep) == ZCOMPAT_NOTFOUND);
    CHECK(rep.dlls == 2 && rep.dlls_loaded == 1 && rep.missing_dlls == 1);
    CHECK(rep.symbols == 3 && rep.symbols_bound == 2);
    CHECK(rep.first_missing == 1);
    CHECK(zcompat_dll_refcount(&c, "KERNEL32.dll", &rc_count) == ZCOMPAT_OK);
    CHECK(rc_count == 1); /* refused bind leaves no pin behind */
    CHECK(c.stats.import_refused == 1 && c.stats.import_binds == 0);
    CHECK(c.stats.dll_missing == 1);

    CHECK(zcompat_dll_load(&c, "MISSING.dll", &handle) == ZCOMPAT_OK);
    CHECK(zcompat_bind_imports(&c, imps, n, &rep) == ZCOMPAT_OK);
    CHECK(rep.dlls_loaded == 2 && rep.missing_dlls == 0);
    CHECK(rep.symbols_bound == 3);
    CHECK(rep.first_missing == ZPE_NO_MISSING);
    CHECK(zcompat_dll_refcount(&c, "KERNEL32.dll", &rc_count) == ZCOMPAT_OK);
    CHECK(rc_count == 2); /* load pin + bind pin */
    CHECK(zcompat_dll_refcount(&c, "MISSING.dll", &rc_count) == ZCOMPAT_OK);
    CHECK(rc_count == 2);
    CHECK(c.stats.import_binds == 1);

    /* Generic binder contract: ctx plumbing + per-DLL answers. */
    calls = 0;
    CHECK(zpe_bind_imports(imps, n, resolve_kernel_only, &calls, &rep) ==
          ZPE_NOTFOUND);
    CHECK(calls == 2 && rep.first_missing == 1 && rep.symbols_bound == 2);
    calls = 0;
    CHECK(zpe_bind_imports(imps, n, resolve_all, &calls, &rep) == ZPE_OK);
    CHECK(calls == 2 && rep.symbols_bound == 3);
    CHECK(zpe_bind_imports(NULL, 1, resolve_all, &calls, &rep) == ZPE_BADARG);
    CHECK(zpe_bind_imports(imps, n, NULL, &calls, &rep) == ZPE_BADARG);
    CHECK(zpe_bind_imports(imps, n, resolve_all, &calls, NULL) == ZPE_BADARG);
    CHECK(zcompat_bind_imports(&c, NULL, 1, &rep) == ZCOMPAT_BADARG);
    CHECK(zcompat_bind_imports(&c, imps, 1, NULL) == ZCOMPAT_BADARG);
    CHECK(zcompat_bind_imports(&c, imps, ZPE_MAX_IMPORT_DLLS + 1, &rep) ==
          ZCOMPAT_NOSPACE);
    CHECK(zcompat_bind_imports(&c, imps, 0, &rep) == ZCOMPAT_OK);
    CHECK(rep.dlls == 0 && rep.symbols == 0);

    /* Malformed tables fail explicitly, never partially. */
    build_import_image();
    imp_put32(imp_img + 0x98 + 120, 0x9000); /* import RVA unmapped */
    CHECK(zpe_parse_imports(imp_img, sizeof(imp_img), imps, 8, &n) ==
          ZPE_BAD_LAYOUT);
    build_import_image();
    imp_put32(imp_img + 0x200, 0x9000); /* OFT RVA unmapped */
    CHECK(zpe_parse_imports(imp_img, sizeof(imp_img), imps, 8, &n) ==
          ZPE_BAD_LAYOUT);
    build_import_image();
    imp_put32(imp_img + 0x20C, 0x9000); /* Name RVA unmapped */
    CHECK(zpe_parse_imports(imp_img, sizeof(imp_img), imps, 8, &n) ==
          ZPE_BAD_LAYOUT);
    build_import_image();
    imp_put32(imp_img + 0x20C, 0x11FC); /* name runs into EOF, no NUL */
    imp_img[0x3FC] = 'A'; imp_img[0x3FD] = 'B';
    imp_img[0x3FE] = 'C'; imp_img[0x3FF] = 'D';
    CHECK(zpe_parse_imports(imp_img, sizeof(imp_img), imps, 8, &n) ==
          ZPE_TRUNCATED);
    build_import_image();
    imp_put32(imp_img + 0x98 + 120, 0); /* no import directory */
    n = 99;
    CHECK(zpe_parse_imports(imp_img, sizeof(imp_img), imps, 8, &n) == ZPE_OK);
    CHECK(n == 0);
    build_import_image(); /* caller storage too small for 2 descriptors */
    CHECK(zpe_parse_imports(imp_img, sizeof(imp_img), imps, 1, &n) ==
          ZPE_NOSPACE);
    build_import_image();
    imp_put32(imp_img + 0x214, 0); /* desc1 OFT zero -> FT fallback */
    CHECK(zpe_parse_imports(imp_img, sizeof(imp_img), imps, 8, &n) == ZPE_OK);
    CHECK(n == 2 && imps[1].count == 1);
    CHECK(strcmp(imps[1].syms[0].name, "MissingFunc") == 0);
    build_import_image(); /* 17 thunks exceed the per-DLL bound */
    imp_put16(imp_img + 0x340, 0);
    memcpy(imp_img + 0x342, "OverflowSym", 12);
    for (i = 0; i < 17; ++i)
        imp_put64(imp_img + 0x280 + i * 8, 0x1140);
    CHECK(zpe_parse_imports(imp_img, sizeof(imp_img), imps, 8, &n) ==
          ZPE_NOSPACE);
    CHECK(zpe_parse_imports(NULL, 512, imps, 8, &n) == ZPE_BADARG);
    build_import_image();
    imp_put16(imp_img + 0x84, 0x014c); /* i386: validator refuses first */
    CHECK(zpe_parse_imports(imp_img, sizeof(imp_img), imps, 8, &n) ==
          ZPE_UNSUPPORTED_MACHINE);
}

/* --- Stage 8: Win32 thread semantics model ------------------------------- */
static void test_threads(void) {
    struct zcompat c;
    uint32_t t1 = 0, t2 = 0, t3 = 0, prev = 99, state = 0, sc = 0;
    uint32_t code = 0, i, created0, susp0, res0, exited0, term0;

    zcompat_init(&c);
    CHECK(zcompat_install(&c, "Game", 20) == ZCOMPAT_OK);
    /* INSTALLED != RUNNING: threads need a running app. */
    CHECK(zcompat_thread_create(&c, "Game", &t1) == ZCOMPAT_BADSTATE);
    CHECK(zcompat_thread_create(&c, "Nope", &t1) == ZCOMPAT_NOTFOUND);
    CHECK(zcompat_thread_create(NULL, "Game", &t1) == ZCOMPAT_BADARG);
    CHECK(zcompat_start(&c, "Game", 4096) == ZCOMPAT_OK);

    created0 = c.stats.threads_created;
    CHECK(zcompat_thread_create(&c, "Game", &t1) == ZCOMPAT_OK && t1 != 0);
    CHECK(zcompat_thread_create(&c, "Game", &t2) == ZCOMPAT_OK);
    CHECK(t2 == t1 + 1);
    CHECK(c.stats.threads_created == created0 + 2);
    CHECK(zcompat_thread_query(&c, t1, &state, &sc, &code) == ZCOMPAT_OK);
    CHECK(state == ZCOMPAT_THREAD_RUNNING && sc == 0);
    CHECK(zcompat_thread_wait(&c, t1, &code) == 0); /* still running */

    /* Counted suspend/resume with Win32 previous-count semantics. */
    susp0 = c.stats.thread_suspends;
    res0 = c.stats.thread_resumes;
    CHECK(zcompat_thread_suspend(&c, t1, &prev) == ZCOMPAT_OK && prev == 0);
    CHECK(zcompat_thread_suspend(&c, t1, &prev) == ZCOMPAT_OK && prev == 1);
    CHECK(zcompat_thread_query(&c, t1, &state, &sc, NULL) == ZCOMPAT_OK);
    CHECK(state == ZCOMPAT_THREAD_SUSPENDED && sc == 2);
    CHECK(zcompat_thread_resume(&c, t1, &prev) == ZCOMPAT_OK && prev == 2);
    CHECK(zcompat_thread_query(&c, t1, &state, &sc, NULL) == ZCOMPAT_OK);
    CHECK(state == ZCOMPAT_THREAD_SUSPENDED && sc == 1);
    CHECK(zcompat_thread_resume(&c, t1, NULL) == ZCOMPAT_OK);
    CHECK(zcompat_thread_query(&c, t1, &state, &sc, NULL) == ZCOMPAT_OK);
    CHECK(state == ZCOMPAT_THREAD_RUNNING && sc == 0);
    CHECK(zcompat_thread_resume(&c, t1, &prev) == ZCOMPAT_BADSTATE);
    CHECK(c.stats.thread_suspends == susp0 + 2);
    CHECK(c.stats.thread_resumes == res0 + 2);

    /* Suspend-count ceiling (Win32: 127). */
    for (i = 0; i < ZCOMPAT_MAX_SUSPEND; ++i)
        CHECK(zcompat_thread_suspend(&c, t2, NULL) == ZCOMPAT_OK);
    CHECK(zcompat_thread_suspend(&c, t2, NULL) == ZCOMPAT_BADSTATE);
    for (i = 0; i < ZCOMPAT_MAX_SUSPEND; ++i)
        CHECK(zcompat_thread_resume(&c, t2, NULL) == ZCOMPAT_OK);

    CHECK(zcompat_thread_suspend(&c, 9999, NULL) == ZCOMPAT_NOTFOUND);
    CHECK(zcompat_thread_query(&c, 9999, NULL, NULL, NULL) ==
          ZCOMPAT_NOTFOUND);
    CHECK(zcompat_thread_wait(&c, 9999, NULL) == ZCOMPAT_NOTFOUND);

    /* Voluntary exit records the code and is terminal. */
    exited0 = c.stats.threads_exited;
    term0 = c.stats.threads_terminated;
    CHECK(zcompat_thread_exit(&c, t1, 7) == ZCOMPAT_OK);
    CHECK(c.stats.threads_exited == exited0 + 1);
    CHECK(zcompat_thread_query(&c, t1, &state, NULL, &code) == ZCOMPAT_OK);
    CHECK(state == ZCOMPAT_THREAD_EXITED && code == 7);
    CHECK(zcompat_thread_suspend(&c, t1, NULL) == ZCOMPAT_BADSTATE);
    CHECK(zcompat_thread_resume(&c, t1, NULL) == ZCOMPAT_BADSTATE);
    CHECK(zcompat_thread_exit(&c, t1, 9) == ZCOMPAT_BADSTATE);
    CHECK(zcompat_thread_terminate(&c, t1, 9) == ZCOMPAT_BADSTATE);
    CHECK(zcompat_thread_wait(&c, t1, &code) == 1 && code == 7); /* reaped */
    CHECK(zcompat_thread_wait(&c, t1, NULL) == ZCOMPAT_NOTFOUND);
    CHECK(zcompat_thread_query(&c, t1, NULL, NULL, NULL) == ZCOMPAT_NOTFOUND);

    /* TerminateThread records its own exit code. */
    CHECK(zcompat_thread_terminate(&c, t2, 3) == ZCOMPAT_OK);
    CHECK(c.stats.threads_terminated == term0 + 1);
    CHECK(zcompat_thread_wait(&c, t2, &code) == 1 && code == 3);

    /* Stop terminates live threads with the process exit code. */
    CHECK(zcompat_thread_create(&c, "Game", &t3) == ZCOMPAT_OK);
    CHECK(zcompat_thread_suspend(&c, t3, NULL) == ZCOMPAT_OK);
    term0 = c.stats.threads_terminated;
    CHECK(zcompat_stop(&c, "Game") == ZCOMPAT_OK);
    CHECK(c.stats.threads_terminated == term0 + 1);
    CHECK(zcompat_thread_query(&c, t3, &state, &sc, &code) == ZCOMPAT_OK);
    CHECK(state == ZCOMPAT_THREAD_EXITED);
    CHECK(code == ZCOMPAT_PROCESS_EXIT_CODE && sc == 0);
    CHECK(zcompat_thread_create(&c, "Game", &t1) == ZCOMPAT_BADSTATE);
    CHECK(zcompat_thread_wait(&c, t3, &code) == 1);
    CHECK(code == ZCOMPAT_PROCESS_EXIT_CODE);

    /* Crash kills the app's threads too. */
    CHECK(zcompat_start(&c, "Game", 1024) == ZCOMPAT_OK);
    CHECK(zcompat_thread_create(&c, "Game", &t3) == ZCOMPAT_OK);
    CHECK(zcompat_crash(&c, "Game") == ZCOMPAT_OK);
    CHECK(zcompat_thread_wait(&c, t3, &code) == 1);
    CHECK(code == ZCOMPAT_PROCESS_EXIT_CODE);

    /* Bounded table; uninstall reaps lingering handles. */
    CHECK(zcompat_start(&c, "Game", 1024) == ZCOMPAT_OK);
    {
        uint32_t tids[ZCOMPAT_MAX_THREADS];
        for (i = 0; i < ZCOMPAT_MAX_THREADS; ++i)
            CHECK(zcompat_thread_create(&c, "Game", &tids[i]) == ZCOMPAT_OK);
        CHECK(zcompat_thread_create(&c, "Game", &t1) == ZCOMPAT_NOSPACE);
        CHECK(zcompat_thread_exit(&c, tids[0], 5) == ZCOMPAT_OK);
        CHECK(zcompat_stop(&c, "Game") == ZCOMPAT_OK);
        /* Exited-but-unwaited handles survive stop, not uninstall. */
        CHECK(zcompat_thread_query(&c, tids[0], NULL, NULL, &code) ==
              ZCOMPAT_OK);
        CHECK(code == 5);
        CHECK(zcompat_uninstall(&c, "Game") == ZCOMPAT_OK);
        CHECK(zcompat_thread_query(&c, tids[0], NULL, NULL, NULL) ==
              ZCOMPAT_NOTFOUND);
        CHECK(zcompat_thread_wait(&c, tids[1], NULL) == ZCOMPAT_NOTFOUND);
    }
}

int main(void) {
    RUN(test_lifecycle);
    RUN(test_capacity);
    RUN(test_paths);
    RUN(test_registry);
    RUN(test_dlls);
    RUN(test_pe);
    RUN(test_pe_imports);
    RUN(test_threads);
    test_android_suite(&checks, &failures);
    printf("checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
