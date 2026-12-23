/* Windows compatibility core tests — standalone binary, exit-code gated
 * from `make compat-check`.  Mirrors the desktop harness counters. */
#include <stdio.h>
#include <string.h>
#include <zeroos/compat/compat.h>
#include <zeroos/compat/pe.h>
#include <zeroos/compat/arm64.h>
#include <zeroos/compat/msi.h>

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

static void test_arm64_reference_interpreter(void) {
    static const uint32_t arithmetic[] = {
        0xd2824680U, /* MOVZ X0,#0x1234 */
        0xf2aacf00U, /* MOVK X0,#0x5678,LSL #16 */
        0x91000400U, /* ADD X0,X0,#1 */
        0xd1001401U, /* SUB X1,X0,#5 */
        0xd65f03c0U  /* RET X30 */
    };
    static const uint32_t branch[] = {
        0x14000002U, /* B +8 */
        0xd503201fU,
        0x94000002U, /* BL +8 */
        0xd65f03c0U
    };
    static const uint32_t w32[] = {
        0x529fffe0U, /* MOVZ W0,#0xffff */
        0x11000400U, /* ADD W0,W0,#1 */
        0xd65f03c0U
    };
    static const uint32_t sp_add[] = { 0x910043ffU }; /* ADD SP,SP,#16 */
    static const uint32_t bad[] = { 0xf9400020U }; /* LDR: not implemented */
    static const uint32_t loop[] = { 0x14000000U }; /* B to self */
    static const uint32_t negative_branch[] = { 0x17ffffffU }; /* B -4 */
    static const uint32_t bad_w_shift[] = { 0x52c00000U }; /* MOVZ W0,LSL #32 */
    static const uint32_t flag_add[] = { 0xb1000400U }; /* ADDS X0,X0,#1 */
    struct zarm64_state state;
    uint32_t steps=0;

    memset(&state,0,sizeof(state));
    state.x[30]=0xfeedU;
    CHECK(zarm64_run(arithmetic,5,&state,8,&steps)==ZARM64_OK);
    CHECK(steps==5);
    CHECK(state.x[0]==0x56781235ULL);
    CHECK(state.x[1]==0x56781230ULL);
    CHECK(state.pc==0xfeedU);

    memset(&state,0,sizeof(state));
    CHECK(zarm64_step(branch,4,&state)==ZARM64_OK);
    CHECK(state.pc==8);
    state.pc=8;
    CHECK(zarm64_step(branch,4,&state)==ZARM64_OK);
    CHECK(state.x[30]==12);
    CHECK(state.pc==16);

    memset(&state,0,sizeof(state));
    CHECK(zarm64_run(w32,3,&state,4,&steps)==ZARM64_OK);
    CHECK(state.x[0]==0x10000ULL);
    CHECK(steps==3);

    memset(&state,0,sizeof(state));
    state.sp=100;
    CHECK(zarm64_step(sp_add,1,&state)==ZARM64_OK);
    CHECK(state.sp==116);

    memset(&state,0,sizeof(state));
    CHECK(zarm64_step(bad,1,&state)==ZARM64_UNSUPPORTED);
    CHECK(zarm64_step(bad_w_shift,1,&state)==ZARM64_UNSUPPORTED);
    CHECK(zarm64_step(flag_add,1,&state)==ZARM64_UNSUPPORTED);
    state.x[30]=0x1234;
    CHECK(zarm64_step(negative_branch,1,&state)==ZARM64_PC_RANGE);
    CHECK(state.pc==0 && state.x[30]==0x1234);
    CHECK(zarm64_step(loop,1,&state)==ZARM64_OK);
    CHECK(zarm64_run(loop,1,&state,3,&steps)==ZARM64_STEP_LIMIT);
    CHECK(steps==3);

    memset(&state,0,sizeof(state));
    state.pc=2;
    CHECK(zarm64_step(loop,1,&state)==ZARM64_PC_RANGE);
    state.pc=4;
    CHECK(zarm64_step(loop,1,&state)==ZARM64_PC_RANGE);
    CHECK(zarm64_step(NULL,1,&state)==ZARM64_BADARG);
}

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

static void test_resource_budgets(void) {
    struct zcompat c;
    const uint32_t mib=1024U*1024U;
    zcompat_init(&c);
    CHECK(zcompat_install(&c,"WinA",1)==ZCOMPAT_OK);
    CHECK(zcompat_install(&c,"WinB",1)==ZCOMPAT_OK);
    CHECK(zcompat_set_memory_budget(&c,4U*mib)==ZCOMPAT_OK);
    CHECK(zcompat_set_app_memory_limit(&c,"WinA",2U*mib)==ZCOMPAT_OK);
    CHECK(zcompat_start(&c,"WinA",3U*mib)==ZCOMPAT_NOSPACE);
    CHECK(c.apps[0].state==ZCOMPAT_APP_INSTALLED);
    CHECK(c.total_resident_bytes==0);

    CHECK(zcompat_set_app_memory_limit(&c,"WinA",4U*mib)==ZCOMPAT_OK);
    CHECK(zcompat_start(&c,"WinA",3U*mib)==ZCOMPAT_OK);
    CHECK(c.total_resident_bytes==3U*mib);
    CHECK(zcompat_set_memory_budget(&c,2U*mib)==ZCOMPAT_NOSPACE);
    CHECK(c.memory_budget_bytes==4U*mib);
    CHECK(zcompat_set_app_memory_limit(&c,"WinA",2U*mib)==ZCOMPAT_NOSPACE);

    CHECK(zcompat_start(&c,"WinB",mib)==ZCOMPAT_OK);
    CHECK(c.total_resident_bytes==4U*mib);
    CHECK(zcompat_stop(&c,"WinB")==ZCOMPAT_OK);
    CHECK(c.total_resident_bytes==3U*mib);
    CHECK(zcompat_stop(&c,"WinA")==ZCOMPAT_OK);
    CHECK(c.total_resident_bytes==0);

    CHECK(zcompat_set_app_memory_limit(&c,"WinB",1U*mib)==ZCOMPAT_OK);
    CHECK(zcompat_start(&c,"WinB",2U*mib)==ZCOMPAT_NOSPACE);
    CHECK(zcompat_reset_app_settings(&c,"WinB")==ZCOMPAT_OK);
    CHECK(c.apps[1].memory_limit_bytes==0);
    CHECK(zcompat_set_memory_budget(&c,0)==ZCOMPAT_OK);
    CHECK(zcompat_start(&c,"WinB",UINT32_MAX)==ZCOMPAT_OK);
    CHECK(c.total_resident_bytes==UINT32_MAX);
    CHECK(zcompat_start(&c,"WinA",1)==ZCOMPAT_NOSPACE);
    CHECK(c.total_resident_bytes==UINT32_MAX);
    CHECK(zcompat_crash(&c,"WinB")==ZCOMPAT_OK);
    CHECK(c.total_resident_bytes==0);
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
    CHECK(zcompat_translate_path(&c,"C:\\",out,sizeof(out))==ZCOMPAT_OK);
    CHECK(strcmp(out,"/data/win-c")==0);

    /* Explicit diagnostics: UNC, unknown drive, NTFS stream. */
    CHECK(zcompat_translate_path(&c, "\\\\srv\\share\\f", out,
                                 sizeof(out)) == ZCOMPAT_UNSUPPORTED);
    CHECK(zcompat_translate_path(&c, "Z:\\f", out, sizeof(out)) ==
          ZCOMPAT_NOTFOUND);
    CHECK(zcompat_translate_path(&c, "C:\\a.txt:stream", out,
                                 sizeof(out)) == ZCOMPAT_UNSUPPORTED);
    CHECK(zcompat_translate_path(&c, "C:", out, sizeof(out)) ==
          ZCOMPAT_BADARG);
    CHECK(zcompat_translate_path(&c, "C:\\..\\escape", out,
                                 sizeof(out)) == ZCOMPAT_UNSUPPORTED);
    CHECK(zcompat_translate_path(&c, "C:\\safe\\..\\escape", out,
                                 sizeof(out)) == ZCOMPAT_UNSUPPORTED);
    CHECK(zcompat_translate_path(&c, "C:relative", out,
                                 sizeof(out)) == ZCOMPAT_BADARG);
    CHECK(zcompat_add_drive(&c,'E',"/data/../escape")==ZCOMPAT_BADARG);
    {
        char long_path[ZCOMPAT_WIN_PATH_MAX+2U];
        long_path[0]='C'; long_path[1]=':'; long_path[2]='\\';
        for (uint32_t i=3; i<sizeof(long_path)-1U; ++i)
            long_path[i]='x';
        long_path[sizeof(long_path)-1U]=0;
        CHECK(zcompat_translate_path(&c,long_path,out,sizeof(out))==
              ZCOMPAT_BADARG);
    }
    CHECK(c.stats.path_rejected == 8);
    CHECK(c.stats.path_translated == 3);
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
    CHECK(zcompat_add_hive(&c,"HKXX","/system/../outside",1)==
          ZCOMPAT_BADARG);
    CHECK(zcompat_add_hive(&c,"HKCR","/",0)==ZCOMPAT_OK);

    CHECK(zcompat_reg_resolve(&c,"HKCR\\Settings",out,sizeof(out),
                              &writable)==ZCOMPAT_OK);
    CHECK(strcmp(out,"/Settings")==0);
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
    CHECK(zcompat_reg_resolve(&c,"HKCU\\..\\HKLM\\Secret",out,
                              sizeof(out),&writable)==ZCOMPAT_UNSUPPORTED);
    CHECK(zcompat_reg_resolve(&c,"HKCU\\Settings\\..\\Secret",out,
                              sizeof(out),&writable)==ZCOMPAT_UNSUPPORTED);
    CHECK(zcompat_reg_resolve(&c,"HKCU\\Settings//Secret",out,
                              sizeof(out),&writable)==ZCOMPAT_UNSUPPORTED);
    CHECK(c.stats.reg_rejected == 4);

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


static void pe_put16(uint8_t *p, uint16_t value) {
    p[0]=(uint8_t)value;
    p[1]=(uint8_t)(value>>8);
}
static void pe_put32(uint8_t *p, uint32_t value) {
    for (uint32_t i=0; i<4U; ++i)
        p[i]=(uint8_t)(value>>(i*8U));
}
static void pe_put64(uint8_t *p, uint64_t value) {
    for (uint32_t i=0; i<8U; ++i)
        p[i]=(uint8_t)(value>>(i*8U));
}
static uint64_t pe_get64(const uint8_t *p) {
    uint64_t value=0;
    for (uint32_t i=0; i<8U; ++i)
        value|=(uint64_t)p[i]<<(i*8U);
    return value;
}

static void make_pe_import_fixture(uint8_t image[1024]) {
    memset(image,0,sizeof(uint8_t)*1024U);
    image[0]='M'; image[1]='Z';
    pe_put32(image+0x3cU,0x80U);
    image[0x80U]='P'; image[0x81U]='E';
    image[0x84U]=0x64U; image[0x85U]=0x86U;
    image[0x86U]=1U;
    image[0x94U]=0xf0U;
    image[0x98U]=0x0bU; image[0x99U]=0x02U;
    pe_put32(image+0xa8U,0x10U); /* entry RVA */
    pe_put32(image+0xb0U,0x1000U); /* image base low */
    pe_put32(image+0xd0U,0x1000U); /* SizeOfImage */
    pe_put32(image+0xd4U,0x200U); /* SizeOfHeaders */
    pe_put32(image+0x104U,16U); /* number of directories */
    pe_put32(image+0x110U,0x220U); /* import directory RVA */
    pe_put32(image+0x114U,40U); /* descriptor plus null descriptor */
    pe_put32(image+0x190U,0x100U); /* section virtual size */
    pe_put32(image+0x194U,0x200U); /* section RVA */
    pe_put32(image+0x198U,0x100U); /* section raw size */
    pe_put32(image+0x19cU,0x200U); /* raw file offset */
    pe_put32(image+0x220U,0x270U); /* original thunk table */
    pe_put32(image+0x22cU,0x250U); /* module name RVA */
    pe_put32(image+0x230U,0x280U); /* IAT RVA */
    memcpy(image+0x250U,"KERNEL32.dll",13U);
    pe_put64(image+0x270U,0x290U); /* hint/name RVA */
    pe_put16(image+0x290U,0U); /* hint */
    memcpy(image+0x292U,"ExitProcess",12U);
}

static void make_pe_export_fixture(uint8_t file[1024]) {
    memset(file,0,sizeof(uint8_t)*1024U);
    file[0]='M'; file[1]='Z';
    pe_put32(file+0x3cU,0x80U);
    file[0x80U]='P'; file[0x81U]='E';
    file[0x84U]=0x64U; file[0x85U]=0x86U;
    file[0x86U]=1U;
    file[0x94U]=0xf0U;
    file[0x98U]=0x0bU; file[0x99U]=0x02U;
    pe_put32(file+0xa8U,0x10U);
    pe_put32(file+0xd0U,0x1000U);
    pe_put32(file+0xd4U,0x200U);
    pe_put32(file+0x104U,16U);
    pe_put32(file+0x108U,0x220U); /* export directory RVA */
    pe_put32(file+0x10cU,0x100U);
    pe_put32(file+0x190U,0x200U);
    pe_put32(file+0x194U,0x200U);
    pe_put32(file+0x198U,0x200U);
    pe_put32(file+0x19cU,0x200U);
    memcpy(file+0x250U,"demo.dll",9U);
    memcpy(file+0x300U,"KERNELBASE.FuncB",17U);
    pe_put32(file+0x220U+12U,0x250U); /* module name RVA */
    pe_put32(file+0x220U+16U,1U); /* ordinal base */
    pe_put32(file+0x220U+20U,2U); /* functions */
    pe_put32(file+0x220U+24U,1U); /* names */
    pe_put32(file+0x220U+28U,0x270U);
    pe_put32(file+0x220U+32U,0x278U);
    pe_put32(file+0x220U+36U,0x27cU);
    pe_put32(file+0x270U,0x350U);
    pe_put32(file+0x274U,0x300U); /* forwarded export */
    pe_put32(file+0x278U,0x290U);
    pe_put16(file+0x27cU,0U);
    memcpy(file+0x290U,"FuncA",6U);
}

static void test_pe_import_binding(void) {
    uint8_t main_file[1024], main_image[4096];
    uint8_t dll_file[1024], dll_image[4096];
    struct zpe_loaded_module module;
    struct zpe_iat_patch patches[2];
    uint32_t count=0xa5a5a5a5U;
    const uint64_t base=0x7f1000000000ULL;

    make_pe_import_fixture(main_file);
    memcpy(main_file+0x292U,"FuncA",6U);
    make_pe_export_fixture(dll_file);
    CHECK(zpe_map_image(main_file,sizeof(main_file),main_image,
                        sizeof(main_image))==ZPE_OK);
    CHECK(zpe_map_image(dll_file,sizeof(dll_file),dll_image,
                        sizeof(dll_image))==ZPE_OK);
    module.name="kernel32.DLL"; /* Windows DLL matching is case-insensitive */
    module.image=dll_image;
    module.image_size=0x1000U;
    module.load_base=base;
    CHECK(zpe_bind_mapped_imports(main_image,sizeof(main_image),&module,1U,
                                  patches,2U,&count)==ZPE_OK);
    CHECK(count==1U && patches[0].iat_slot_rva==0x280U);
    CHECK(pe_get64(main_image+0x280U)==base+0x350U);

    make_pe_import_fixture(main_file);
    memcpy(main_file+0x292U,"FuncA",6U);
    CHECK(zpe_map_image(main_file,sizeof(main_file),main_image,
                        sizeof(main_image))==ZPE_OK);
    count=0xa5a5a5a5U;
    CHECK(zpe_bind_mapped_imports(main_image,sizeof(main_image),&module,1U,
                                  NULL,0U,&count)==ZPE_IMPORT_WORKSPACE);
    CHECK(count==0xa5a5a5a5U && pe_get64(main_image+0x280U)==0U);

    module.name="other.dll";
    CHECK(zpe_bind_mapped_imports(main_image,sizeof(main_image),&module,1U,
                                  patches,2U,&count)==ZPE_IMPORT_DLL_MISSING);
    CHECK(pe_get64(main_image+0x280U)==0U);
    module.name="KERNEL32.dll";

    make_pe_import_fixture(main_file);
    pe_put64(main_file+0x270U,0x8000000000000002ULL);
    CHECK(zpe_map_image(main_file,sizeof(main_file),main_image,
                        sizeof(main_image))==ZPE_OK);
    CHECK(zpe_bind_mapped_imports(main_image,sizeof(main_image),&module,1U,
                                  patches,2U,&count)==
          ZPE_FORWARDER_UNSUPPORTED);
    CHECK(pe_get64(main_image+0x280U)==0U); /* no partial IAT writes */

    CHECK(zpe_bind_mapped_imports(NULL,sizeof(main_image),&module,1U,
                                  patches,2U,&count)==ZPE_BADARG);
    CHECK(zpe_bind_mapped_imports(main_image,sizeof(main_image),NULL,1U,
                                  patches,2U,&count)==ZPE_BADARG);
}

static void test_pe_export_resolution(void) {
    uint8_t file[1024];
    uint8_t mapped[4096];
    uint32_t rva=0xdeadbeefU;
    make_pe_export_fixture(file);
    CHECK(zpe_map_image(file,sizeof(file),mapped,sizeof(mapped))==ZPE_OK);
    CHECK(zpe_resolve_export(mapped,sizeof(mapped),"FuncA",5U,0U,0,&rva)==
          ZPE_OK);
    CHECK(rva==0x350U);
    CHECK(zpe_resolve_export(mapped,sizeof(mapped),NULL,0U,1U,1,&rva)==
          ZPE_OK);
    CHECK(rva==0x350U);
    CHECK(zpe_resolve_export(mapped,sizeof(mapped),NULL,0U,2U,1,&rva)==
          ZPE_FORWARDER_UNSUPPORTED);
    rva=0xdeadbeefU;
    CHECK(zpe_resolve_export(mapped,sizeof(mapped),"Missing",7U,0U,0,&rva)==
          ZPE_EXPORT_NOT_FOUND);
    CHECK(rva==0xdeadbeefU);
    CHECK(zpe_resolve_export(mapped,sizeof(mapped),NULL,0U,0U,0,&rva)==
          ZPE_BADARG);
    make_pe_export_fixture(file);
    pe_put16(file+0x27cU,3U); /* ordinal index outside EAT */
    CHECK(zpe_map_image(file,sizeof(file),mapped,sizeof(mapped))==ZPE_OK);
    CHECK(zpe_resolve_export(mapped,sizeof(mapped),"FuncA",5U,0U,0,&rva)==
          ZPE_BAD_LAYOUT);
}

static void test_pe_import_inspection(void) {
    uint8_t image[1024];
    struct zpe_import_record records[2];
    uint32_t count=0xdeadbeefU;
    make_pe_import_fixture(image);
    CHECK(zpe_inspect_imports(image,sizeof(image),records,2U,&count)==ZPE_OK);
    CHECK(count==1U);
    CHECK(records[0].module_name_rva==0x250U);
    CHECK(records[0].name_rva==0x290U && records[0].by_ordinal==0U);

    make_pe_import_fixture(image);
    pe_put64(image+0x270U,0x8000000000000007ULL);
    CHECK(zpe_inspect_imports(image,sizeof(image),records,2U,&count)==ZPE_OK);
    CHECK(count==1U && records[0].by_ordinal==1U &&
          records[0].ordinal==7U && records[0].name_rva==0U);

    make_pe_import_fixture(image);
    records[0].ordinal=0xa55aU;
    count=0xdeadbeefU;
    CHECK(zpe_inspect_imports(image,sizeof(image),records,0U,&count)==
          ZPE_IMPORT_WORKSPACE);
    CHECK(records[0].ordinal==0xa55aU && count==0xdeadbeefU);

    make_pe_import_fixture(image);
    pe_put64(image+0x270U,0xffffffffULL); /* invalid hint/name RVA */
    CHECK(zpe_inspect_imports(image,sizeof(image),records,2U,&count)==
          ZPE_BAD_LAYOUT);
    CHECK(count==0xdeadbeefU);

    make_pe_import_fixture(image);
    pe_put32(image+0x114U,20U); /* no all-zero descriptor terminator */
    CHECK(zpe_inspect_imports(image,sizeof(image),records,2U,&count)==
          ZPE_BAD_LAYOUT);
    CHECK(zpe_inspect_imports(NULL,sizeof(image),records,2U,&count)==
          ZPE_BADARG);
    CHECK(zpe_inspect_imports(image,sizeof(image),records,2U,NULL)==
          ZPE_BADARG);
}

static void test_pe_relocations(void) {
    uint8_t mapped[0x2000];
    const uint64_t preferred=0x140000000ULL;
    const uint64_t actual=0x180000000ULL;
    const uint64_t initial=0x140001234ULL;
    memset(mapped,0,sizeof(mapped));
    pe_put32(mapped+0x1800U,0x1000U);
    pe_put32(mapped+0x1804U,12U);
    pe_put16(mapped+0x1808U,0xa020U); /* DIR64 target RVA 0x1020 */
    pe_put16(mapped+0x180aU,0U);       /* ABSOLUTE padding */
    pe_put64(mapped+0x1020U,initial);
    CHECK(zpe_apply_dir64_relocations(mapped,sizeof(mapped),0x1800U,12U,
                                      preferred,actual)==ZPE_OK);
    CHECK(pe_get64(mapped+0x1020U)==initial+(actual-preferred));

    pe_put64(mapped+0x1020U,initial);
    pe_put16(mapped+0x1808U,0x3020U); /* unsupported HIGHLOW */
    CHECK(zpe_apply_dir64_relocations(mapped,sizeof(mapped),0x1800U,12U,
                                      preferred,actual)==
          ZPE_UNSUPPORTED_RELOC);
    CHECK(pe_get64(mapped+0x1020U)==initial); /* validation is atomic */

    pe_put16(mapped+0x1808U,0xa800U); /* target overlaps relocation block */
    CHECK(zpe_apply_dir64_relocations(mapped,sizeof(mapped),0x1800U,12U,
                                      preferred,actual)==ZPE_BAD_LAYOUT);
    pe_put16(mapped+0x1808U,0xa020U);
    pe_put32(mapped+0x1804U,0x100U); /* block exceeds relocation directory */
    CHECK(zpe_apply_dir64_relocations(mapped,sizeof(mapped),0x1800U,12U,
                                      preferred,actual)==ZPE_BAD_LAYOUT);
    CHECK(pe_get64(mapped+0x1020U)==initial);
    CHECK(zpe_apply_dir64_relocations(mapped,sizeof(mapped),0U,0U,
                                      preferred,preferred)==ZPE_OK);
    CHECK(zpe_apply_dir64_relocations(mapped,sizeof(mapped),0U,0U,
                                      preferred,actual)==ZPE_BAD_LAYOUT);
}

static void make_cfb_v3(uint8_t file[1536]) {
    memset(file,0xff,1536U);
    file[0]=0xd0; file[1]=0xcf; file[2]=0x11; file[3]=0xe0;
    file[4]=0xa1; file[5]=0xb1; file[6]=0x1a; file[7]=0xe1;
    file[24]=0x3e; file[25]=0x00; /* minor version */
    file[26]=0x03; file[27]=0x00; /* major version 3 */
    file[28]=0xfe; file[29]=0xff; /* byte order */
    file[30]=0x09; file[31]=0x00; /* sector shift 512 */
    file[32]=0x06; file[33]=0x00; /* mini sector shift 64 */
    memset(file+34U,0,6U); /* reserved */
    pe_put32(file+40U,0U); /* directory sector count, v3 */
    pe_put32(file+44U,1U); /* FAT sectors */
    pe_put32(file+48U,0U); /* first directory sector */
    pe_put32(file+52U,0U); /* transaction signature */
    pe_put32(file+56U,4096U); /* mini-stream cutoff */
    pe_put32(file+60U,0xfffffffeU); /* no mini FAT */
    pe_put32(file+64U,0U);
    pe_put32(file+68U,0xfffffffeU); /* no DIFAT chain */
    pe_put32(file+72U,0U);
    pe_put32(file+76U,1U); /* FAT sector id */
}

static void cfb_set_dir_name(uint8_t *entry, const char *name, uint8_t type,
                             uint32_t child) {
    uint32_t length=0;
    while (name[length]) {
        entry[length*2U]=(uint8_t)name[length];
        entry[length*2U+1U]=0;
        ++length;
    }
    entry[length*2U]=0;
    entry[length*2U+1U]=0;
    pe_put16(entry+64U,(uint16_t)((length+1U)*2U));
    entry[66U]=type;
    entry[67U]=0U;
    pe_put32(entry+68U,0xffffffffU);
    pe_put32(entry+72U,0xffffffffU);
    pe_put32(entry+76U,child);
    pe_put32(entry+116U,0xfffffffeU);
    pe_put32(entry+120U,0U);
    pe_put32(entry+124U,0U);
}

static void make_cfb_with_msi_core_streams(uint8_t file[2048]) {
    uint8_t *directory0, *directory1, *fat;
    memset(file,0xff,2048U);
    file[0]=0xd0; file[1]=0xcf; file[2]=0x11; file[3]=0xe0;
    file[4]=0xa1; file[5]=0xb1; file[6]=0x1a; file[7]=0xe1;
    file[24]=0x3e; file[25]=0;
    file[26]=3; file[27]=0;
    file[28]=0xfe; file[29]=0xff;
    file[30]=9; file[31]=0;
    file[32]=6; file[33]=0;
    memset(file+34U,0,6U);
    pe_put32(file+40U,0U);
    pe_put32(file+44U,1U);
    pe_put32(file+48U,0U);
    pe_put32(file+52U,0U);
    pe_put32(file+56U,4096U);
    pe_put32(file+60U,0xfffffffeU);
    pe_put32(file+64U,0U);
    pe_put32(file+68U,0xfffffffeU);
    pe_put32(file+72U,0U);
    for (uint32_t i=0; i<109U; ++i)
        pe_put32(file+76U+i*4U,0xffffffffU);
    pe_put32(file+76U,1U);
    directory0=file+512U;
    fat=file+1024U;
    directory1=file+1536U;
    memset(directory0,0,512U);
    memset(directory1,0,512U);
    pe_put32(fat,2U); /* directory sector 0 continues at sector 2 */
    pe_put32(fat+4U,0xfffffffdU); /* FAT sector */
    pe_put32(fat+8U,0xfffffffeU); /* directory chain end */
    cfb_set_dir_name(directory0,"Root Entry",5U,1U);
    cfb_set_dir_name(directory0+128U,"_Tables",2U,0xffffffffU);
    cfb_set_dir_name(directory0+256U,"_Columns",2U,0xffffffffU);
    cfb_set_dir_name(directory0+384U,"_StringPool",2U,0xffffffffU);
    cfb_set_dir_name(directory1,"_StringData",2U,0xffffffffU);
}

static void test_msi_container_header(void) {
    uint8_t file[1536];
    struct zmsi_cfb_info info;
    make_cfb_v3(file);
    CHECK(zmsi_inspect_cfb_header(file,sizeof(file),&info)==ZMSI_OK);
    CHECK(info.major_version==3U && info.sector_size==512U);
    CHECK(info.sector_count==2U && info.fat_sector_count==1U);
    CHECK(info.directory_sector==0U && info.mini_stream_cutoff==4096U);
    CHECK(zmsi_inspect_cfb_header(NULL,sizeof(file),&info)==ZMSI_BADARG);
    CHECK(zmsi_inspect_cfb_header(file,511U,&info)==ZMSI_TRUNCATED);

    make_cfb_v3(file);
    file[0]='X';
    CHECK(zmsi_inspect_cfb_header(file,sizeof(file),&info)==ZMSI_BAD_MAGIC);
    make_cfb_v3(file);
    pe_put32(file+76U,2U); /* sector index beyond file */
    info.major_version=0xa55aU;
    CHECK(zmsi_inspect_cfb_header(file,sizeof(file),&info)==ZMSI_BAD_LAYOUT);
    CHECK(info.major_version==0xa55aU); /* output remains unchanged */
    make_cfb_v3(file);
    pe_put32(file+80U,1U); /* duplicate FAT sector reference */
    CHECK(zmsi_inspect_cfb_header(file,sizeof(file),&info)==ZMSI_BAD_LAYOUT);
    make_cfb_v3(file);
    pe_put32(file+44U,2U); /* missing DIFAT chain/reference */
    CHECK(zmsi_inspect_cfb_header(file,sizeof(file),&info)==ZMSI_BAD_LAYOUT);
    make_cfb_v3(file);
    file[30]=10U; /* invalid v3 sector shift */
    CHECK(zmsi_inspect_cfb_header(file,sizeof(file),&info)==ZMSI_BAD_LAYOUT);
    make_cfb_v3(file);
    CHECK(zmsi_inspect_cfb_header(file,sizeof(file)-1U,&info)==ZMSI_BAD_LAYOUT);
    CHECK(zmsi_result_str(ZMSI_OK)!=NULL);
    CHECK(zmsi_result_str(ZMSI_WORKSPACE_TOO_SMALL)!=NULL);
    CHECK(zmsi_result_str(-99)!=NULL);

    {
        uint8_t database[2048];
        uint32_t fat_ids[1];
        make_cfb_with_msi_core_streams(database);
        CHECK(zmsi_inspect_cfb_directory(database,sizeof(database),fat_ids,1U,
                                          &info)==ZMSI_OK);
        CHECK(info.directory_entry_count==8U);
        CHECK(info.msi_core_stream_mask==0x0fU);
        CHECK(zmsi_inspect_cfb_directory(database,sizeof(database),fat_ids,0U,
                                          &info)==ZMSI_WORKSPACE_TOO_SMALL);
        database[1024U]=0U; /* directory chain self-loop */
        CHECK(zmsi_inspect_cfb_directory(database,sizeof(database),fat_ids,1U,
                                          &info)==ZMSI_BAD_LAYOUT);
        make_cfb_with_msi_core_streams(database);
        database[512U+128U+64U]=3U; /* unsupported directory object type */
        CHECK(zmsi_inspect_cfb_directory(database,sizeof(database),fat_ids,1U,
                                          &info)==ZMSI_BAD_LAYOUT);
    }
}

static void test_pe(void) {
    static uint8_t img[1024];
    static uint8_t mapped[4096];
    struct zpe_info info;
    struct zpe_load_plan plan;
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

    /* PE section mapping plan reports copy/zero-fill metadata only. */
    MK_BASE();
    img[0xb2]=0x40;                         /* preferred base 0x00400000 */
    img[0x190]=0x30; img[0x191]=0;          /* virtual size 0x30 */
    img[0x198]=0x10;                        /* raw size 0x10 */
    img[0x19c]=0x00; img[0x19d]=0x02;       /* raw file offset 0x200 */
    img[0x1ac]=0x20; img[0x1af]=0x60;       /* read + execute + code */
    CHECK(zpe_build_load_plan(img,sizeof(img),&plan)==ZPE_OK);
    CHECK(plan.preferred_image_base==0x400000ULL);
    CHECK(plan.image_size==0x1000 && plan.header_size==0x200);
    CHECK(plan.entry_rva==0x10 && plan.section_count==1);
    CHECK(plan.sections[0].virtual_address==0x200);
    CHECK(plan.sections[0].virtual_size==0x30);
    CHECK(plan.sections[0].raw_offset==0x200);
    CHECK(plan.sections[0].raw_size==0x10);
    CHECK(plan.sections[0].mapped_size==0x30);
    CHECK(plan.sections[0].zero_fill_size==0x20);
    CHECK(plan.sections[0].characteristics==
          (ZPE_SCN_MEM_EXECUTE|ZPE_SCN_MEM_READ|0x20U));

    /* Map validated file bytes into a caller buffer; no process VM rights. */
    memset(img+0x200U,0xa5U,0x10U);
    memset(mapped,0xccU,sizeof(mapped));
    CHECK(zpe_map_image(img,sizeof(img),mapped,sizeof(mapped))==ZPE_OK);
    CHECK(memcmp(mapped,img,0x200U)==0);
    CHECK(mapped[0x200U]==0xa5U && mapped[0x20fU]==0xa5U);
    CHECK(mapped[0x210U]==0U && mapped[0x22fU]==0U);
    memset(mapped,0xccU,sizeof(mapped));
    CHECK(zpe_map_image(img,sizeof(img),mapped,0x0fffU)==ZPE_BAD_LAYOUT);
    CHECK(mapped[0]==0xccU); /* failure leaves destination untouched */
    CHECK(zpe_map_image(img,sizeof(img),img+0x100U,sizeof(mapped))==
          ZPE_BADARG); /* reject aliasing input/output */

    plan.image_size=0xdeadbeefU;
    img[0]='X';
    CHECK(zpe_build_load_plan(img,sizeof(img),&plan)==ZPE_BAD_MAGIC);
    CHECK(plan.image_size==0xdeadbeefU); /* failed build is atomic */
    CHECK(zpe_build_load_plan(NULL,sizeof(img),&plan)==ZPE_BADARG);

    CHECK(zpe_result_str(ZPE_OK) != NULL);
    CHECK(zpe_result_str(ZPE_BAD_MAGIC) != NULL);
    CHECK(zpe_result_str(ZPE_EXPORT_NOT_FOUND)!=NULL);
    CHECK(zpe_result_str(ZPE_FORWARDER_UNSUPPORTED)!=NULL);
    CHECK(zpe_result_str(ZPE_IMPORT_DLL_MISSING)!=NULL);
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

int main(void) {
    RUN(test_arm64_reference_interpreter);
    RUN(test_lifecycle);
    RUN(test_resource_budgets);
    RUN(test_capacity);
    RUN(test_paths);
    RUN(test_registry);
    RUN(test_dlls);
    RUN(test_pe_relocations);
    RUN(test_pe_import_inspection);
    RUN(test_pe_export_resolution);
    RUN(test_pe_import_binding);
    RUN(test_msi_container_header);
    RUN(test_pe);
    test_android_suite(&checks, &failures);
    printf("checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
