/* Windows compatibility core tests — standalone binary, exit-code gated
 * from `make compat-check`.  Mirrors the desktop harness counters. */
#include <stdio.h>
#include <string.h>
#include <zeroos/compat/compat.h>
#include <zeroos/compat/pe.h>
#include <zeroos/compat/arm64.h>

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


static void test_pe(void) {
    static uint8_t img[1024];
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

    plan.image_size=0xdeadbeefU;
    img[0]='X';
    CHECK(zpe_build_load_plan(img,sizeof(img),&plan)==ZPE_BAD_MAGIC);
    CHECK(plan.image_size==0xdeadbeefU); /* failed build is atomic */
    CHECK(zpe_build_load_plan(NULL,sizeof(img),&plan)==ZPE_BADARG);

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

int main(void) {
    RUN(test_arm64_reference_interpreter);
    RUN(test_lifecycle);
    RUN(test_resource_budgets);
    RUN(test_capacity);
    RUN(test_paths);
    RUN(test_registry);
    RUN(test_dlls);
    RUN(test_pe);
    test_android_suite(&checks, &failures);
    printf("checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
