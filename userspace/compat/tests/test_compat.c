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

static void test_pe(void) {
    static uint8_t img[1024];
    struct zpe_info info;
    int rc;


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
}

/* Loader stage 2: section table extraction, import directory parsing,
 * image mapping with W^X enforcement and buffer bounds. */
static void test_pe_loader(void) {
    static uint8_t img[1024];
    static uint8_t mem[0x1000];
    struct zpe_section secs[4];
    struct zpe_import imports[4];
    struct zpe_info info;
    uint32_t n = 0;

    /* Same skeleton as test_pe, but with file-backed raw data and an
     * import directory describing USER32.dll!MessageBoxA. */
    MK_BASE();
    img[0x198] = 0x00; img[0x199] = 0x02;   /* raw_size  = 0x200 */
    img[0x19c] = 0x00; img[0x19d] = 0x02;   /* raw_ptr   = 0x200 */
    img[0x1ac] = 0x00; img[0x1ad] = 0x00;
    img[0x1ae] = 0x00; img[0x1af] = 0x60;   /* MEM_READ|MEM_EXECUTE */
    img[0x104] = 0x02;                      /* NumberOfRvaAndSizes = 2 */
    img[0x110] = 0x00; img[0x111] = 0x02;   /* import dir RVA = 0x200 */
    img[0x114] = 40;                        /* import dir size = 2 descs */
    /* descriptor 0 @0x200: OFT=0x230, Name=0x240, FT=0x250.
     * Descriptors occupy 0x200..0x227, so the INT must start after. */
    img[0x200] = 0x30; img[0x201] = 0x02;
    img[0x20c] = 0x40; img[0x20d] = 0x02;
    img[0x210] = 0x50; img[0x211] = 0x02;
    /* INT @0x230: hint-name RVA 0x260, then terminator */
    img[0x230] = 0x60; img[0x231] = 0x02;
    /* DLL name @0x240 */
    memcpy(img + 0x240, "USER32.dll", 11);
    /* hint/name @0x260: hint 0 + symbol */
    img[0x262] = 'M'; img[0x263] = 'e'; img[0x264] = 's';
    img[0x265] = 's'; img[0x266] = 'a'; img[0x267] = 'g';
    img[0x268] = 'e'; img[0x269] = 'B'; img[0x26a] = 'o';
    img[0x26b] = 'x'; img[0x26c] = 'A'; img[0x26d] = 0;
    /* payload marker at raw start */
    img[0x200 + 0x80] = 0xAB; /* note: overlaps descriptor area? no -
                                * descriptors occupy 0x200..0x227, this
                                * byte is inside INT? 0x280 — free. */
    img[0x280] = 0xAB;

    CHECK(zpe_validate(img, sizeof(img), &info) == ZPE_OK);

    CHECK(zpe_parse_sections(img, sizeof(img), secs, 4, &n) == ZPE_OK);
    CHECK(n == 1);
    CHECK(strcmp(secs[0].name, "") == 0); /* COFF name empty in skeleton */
    CHECK(secs[0].virtual_address == 0x200);
    CHECK(secs[0].raw_size == 0x200);
    CHECK(secs[0].permissions == (ZPE_SEC_EXEC | ZPE_SEC_READ));
    /* Too-small output is refused, never silently truncated. */
    CHECK(zpe_parse_sections(img, sizeof(img), secs, 0, &n) == ZPE_TRUNCATED);

    CHECK(zpe_parse_imports(img, sizeof(img), imports, 4, &n) == ZPE_OK);
    CHECK(n == 1);
    CHECK(strcmp(imports[0].dll, "USER32.dll") == 0);
    CHECK(imports[0].first_thunk_rva == 0x250);
    CHECK(imports[0].name_count == 1);
    CHECK(imports[0].ordinal_count == 0);
    CHECK(zpe_parse_imports(img, sizeof(img), imports, 0, &n) == ZPE_TRUNCATED);

    /* Map: headers + section raw bytes land at their RVAs. */
    memset(mem, 0xCC, sizeof(mem));
    CHECK(zpe_map_image(img, sizeof(img), mem, sizeof(mem), &info) == ZPE_OK);
    CHECK(mem[0] == 'M' && mem[1] == 'Z');
    CHECK(mem[0x280] == 0xAB);           /* section data at RVA 0x200+0x80 */
    CHECK(mem[0x400] == 0x00);           /* zero-fill beyond raw data */

    /* Buffer too small: refuse, never write past the cap. */
    CHECK(zpe_map_image(img, sizeof(img), mem, 0x100, &info) == ZPE_NOSPACE);

    /* W+X section: the loader refuses a writable executable mapping. */
    img[0x1ac] = 0x00; img[0x1ad] = 0x00;
    img[0x1ae] = 0x00; img[0x1af] = 0xA0; /* MEM_EXECUTE|MEM_WRITE */
    CHECK(zpe_map_image(img, sizeof(img), mem, sizeof(mem), &info) ==
          ZPE_WX_VIOLATION);
    CHECK(zpe_parse_sections(img, sizeof(img), secs, 4, &n) == ZPE_OK);
    CHECK(secs[0].permissions == (ZPE_SEC_EXEC | ZPE_SEC_WRITE));
    CHECK(zpe_section_permissions(0xE0000020u) ==
          (ZPE_SEC_EXEC | ZPE_SEC_READ | ZPE_SEC_CODE | ZPE_SEC_WRITE));

    /* Broken import directory: both descriptor slots are occupied and
     * neither is the all-zero terminator, so the walk falls off the
     * declared size instead of accepting a truncated table. */
    MK_BASE();
    img[0x198] = 0x00; img[0x199] = 0x02;
    img[0x19c] = 0x00; img[0x19d] = 0x02;
    img[0x104] = 0x02;
    img[0x110] = 0x00; img[0x111] = 0x02;
    img[0x114] = 40;                     /* exactly two descriptors */
    memcpy(img + 0x240, "X.dll", 6);
    img[0x230] = 0x60; img[0x231] = 0x02; /* INT terminator entry */
    img[0x200] = 0x30; img[0x201] = 0x02; /* desc0 OFT=0x230 */
    img[0x20c] = 0x40; img[0x20d] = 0x02; /* desc0 Name=0x240 */
    img[0x214] = 0x30; img[0x215] = 0x02; /* desc1 OFT=0x230 */
    img[0x220] = 0x40; img[0x221] = 0x02; /* desc1 Name=0x240 */
    CHECK(zpe_parse_imports(img, sizeof(img), imports, 4, &n) == ZPE_TRUNCATED);

    /* Import thunk RVA outside any section: truncated, not trusted. */
    MK_BASE();
    img[0x198] = 0x00; img[0x199] = 0x02;
    img[0x19c] = 0x00; img[0x19d] = 0x02;
    img[0x104] = 0x02;
    img[0x110] = 0x00; img[0x111] = 0x02;
    img[0x114] = 40;
    memcpy(img + 0x240, "X.dll", 6);
    img[0x200] = 0x00; img[0x201] = 0xF0; /* OFT = 0xF000 (unmapped) */
    img[0x20c] = 0x40; img[0x20d] = 0x02; /* Name = 0x240 */
    CHECK(zpe_parse_imports(img, sizeof(img), imports, 4, &n) == ZPE_TRUNCATED);

    /* An empty module name is malformed, not a valid import. */
    MK_BASE();
    img[0x198] = 0x00; img[0x199] = 0x02;
    img[0x19c] = 0x00; img[0x19d] = 0x02;
    img[0x104] = 0x02;
    img[0x110] = 0x00; img[0x111] = 0x02;
    img[0x114] = 40;
    img[0x200] = 0x30; img[0x201] = 0x02;
    img[0x20c] = 0x40; img[0x20d] = 0x02; /* Name -> zeroed bytes */
    CHECK(zpe_parse_imports(img, sizeof(img), imports, 4, &n) == ZPE_TRUNCATED);
}

/* Win32 API translation boundary: supported calls dispatch to the real
 * translators, unsupported calls fail with a named diagnostic. */
static void test_api_boundary(void) {
    struct zcompat c;
    char out[128];
    const char *diag = (const char *)1;
    uint32_t ref = 0;

    zcompat_init(&c);
    zcompat_add_drive(&c, 'C', "/data/windows-c");
    zcompat_add_hive(&c, "HKLM", "/settings/system", 0);

    /* CreateFileW -> path translation. */
    CHECK(zcompat_api_call(&c, ZCOMPAT_API_CREATEFILEW, "C:\\docs\\a.txt",
                           out, sizeof(out), &diag) == ZCOMPAT_OK);
    CHECK(strcmp(out, "/data/windows-c/docs/a.txt") == 0);
    CHECK(diag == 0);
    CHECK(c.api_stats.dispatched == 1);

    /* Unknown drive fails with its own code and an API diagnostic. */
    CHECK(zcompat_api_call(&c, ZCOMPAT_API_CREATEFILEW, "Z:\\x",
                           out, sizeof(out), &diag) == ZCOMPAT_NOTFOUND);
    CHECK(diag != 0 && strstr(diag, "CreateFileW") != 0);
    CHECK(c.api_stats.failed == 1);

    /* RegOpenKeyW -> registry translation; unknown hive is unsupported. */
    CHECK(zcompat_api_call(&c, ZCOMPAT_API_REGOPENKEYW,
                           "HKLM\\Software\\ZeroOS", out, sizeof(out),
                           &diag) == ZCOMPAT_OK);
    CHECK(strncmp(out, "/settings/system/", 17) == 0);
    CHECK(zcompat_api_call(&c, ZCOMPAT_API_REGOPENKEYW, "HKCU\\Software\\X",
                           out, sizeof(out), &diag) == ZCOMPAT_UNSUPPORTED);
    CHECK(c.api_stats.failed == 2);

    /* LoadLibraryW/FreeLibrary -> DLL bookkeeping with a handle. */
    memset(out, 0, sizeof(out));
    CHECK(zcompat_api_call(&c, ZCOMPAT_API_LOADLIBRARYW, "user32.dll",
                           out, sizeof(out), &diag) == ZCOMPAT_OK);
    CHECK(out[0] == '1' && out[1] == 0); /* first DLL handle = 1 */
    CHECK(zcompat_dll_refcount(&c, "USER32.DLL", &ref) == ZCOMPAT_OK);
    CHECK(ref == 1);
    CHECK(zcompat_api_call(&c, ZCOMPAT_API_FREELIBRARY, "user32.dll",
                           out, sizeof(out), &diag) == ZCOMPAT_OK);
    CHECK(zcompat_dll_refcount(&c, "user32.dll", &ref) == ZCOMPAT_NOTFOUND);

    /* Unsupported API: named diagnostic, per-API counter, never emulated. */
    diag = 0;
    CHECK(zcompat_api_call(&c, ZCOMPAT_API_MESSAGEBOXW, "hi", out,
                           sizeof(out), &diag) == ZCOMPAT_UNSUPPORTED);
    CHECK(diag != 0 && strstr(diag, "MessageBoxW") != 0);
    CHECK(zcompat_api_call(&c, ZCOMPAT_API_WSASTARTUP, 0, out, sizeof(out),
                           &diag) == ZCOMPAT_UNSUPPORTED);
    CHECK(diag != 0 && strstr(diag, "WSAStartup") != 0);
    CHECK(c.api_stats.unsupported == 2);
    CHECK(c.api_stats.unsupported_by_api[ZCOMPAT_API_MESSAGEBOXW] == 1);
    CHECK(c.api_stats.unsupported_by_api[ZCOMPAT_API_WSASTARTUP] == 1);
    CHECK(c.api_stats.calls == 8);

    /* Out-of-range API is a hard failure with a diagnostic. */
    CHECK(zcompat_api_call(&c, (enum zcompat_api)99, 0, out, sizeof(out),
                           &diag) == ZCOMPAT_BADARG);
    CHECK(zcompat_api_call(0, ZCOMPAT_API_CREATEFILEW, "C:\\x", out,
                           sizeof(out), &diag) == ZCOMPAT_BADARG);
    CHECK(strcmp(zcompat_api_name(ZCOMPAT_API_CREATEFILEW),
                 "CreateFileW") == 0);
    CHECK(zcompat_api_name((enum zcompat_api)99) != 0);
}

extern void test_android_suite(int *p_checks, int *p_failures);

int main(void) {
    RUN(test_lifecycle);
    RUN(test_capacity);
    RUN(test_paths);
    RUN(test_registry);
    RUN(test_dlls);
    RUN(test_pe);
    RUN(test_pe_loader);
    RUN(test_api_boundary);
    test_android_suite(&checks, &failures);
    printf("checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
