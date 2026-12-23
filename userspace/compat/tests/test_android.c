/* ZEROOS Android Compatibility Tests (Stage 8)
 *
 * Verifies demand-loading, 0-byte dormant footprint, app lifecycle,
 * permission gating, isolated path translation, bridges, and fault isolation.
 */
#include <stdio.h>
#include <string.h>
#include <zeroos/compat/android.h>
#include <zeroos/compat/apk.h>
#include <zeroos/compat/dex.h>

static int checks = 0, failures = 0;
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

#define RUN(fn)                                                              \
    do {                                                                     \
        current = #fn;                                                       \
        fn();                                                                \
    } while (0)

struct apk_fixture_entry {
    const char *name;
    const char *data;
    uint16_t flags;
    uint16_t method;
    uint32_t local_offset;
    uint32_t central_offset;
};

static void zip_put16(uint8_t *p, uint16_t value) {
    p[0]=(uint8_t)value;
    p[1]=(uint8_t)(value>>8);
}

static void zip_put32(uint8_t *p, uint32_t value) {
    p[0]=(uint8_t)value;
    p[1]=(uint8_t)(value>>8);
    p[2]=(uint8_t)(value>>16);
    p[3]=(uint8_t)(value>>24);
}

static uint32_t make_apk_fixture(uint8_t *buffer,
                                struct apk_fixture_entry *entries,
                                uint16_t entry_count) {
    uint32_t position=0, cd_offset, cd_size;
    uint16_t i;

    memset(buffer,0,4096);
    for (i=0; i<entry_count; ++i) {
        uint16_t name_length=(uint16_t)strlen(entries[i].name);
        uint16_t data_length=(uint16_t)strlen(entries[i].data);
        uint8_t *local;
        entries[i].local_offset=position;
        local=buffer+position;
        zip_put32(local,0x04034b50U);
        zip_put16(local+4,20U);
        zip_put16(local+6,entries[i].flags);
        zip_put16(local+8,entries[i].method);
        zip_put32(local+14,0x12345678U);
        zip_put32(local+18,data_length);
        zip_put32(local+22,data_length);
        zip_put16(local+26,name_length);
        zip_put16(local+28,0U);
        memcpy(local+30,entries[i].name,name_length);
        memcpy(local+30+name_length,entries[i].data,data_length);
        position+=30U+name_length+data_length;
        if (entries[i].flags & (1U<<3)) {
            zip_put32(buffer+position,0x08074b50U);
            zip_put32(buffer+position+4,0x12345678U);
            zip_put32(buffer+position+8,data_length);
            zip_put32(buffer+position+12,data_length);
            position+=16U;
        }
    }

    cd_offset=position;
    for (i=0; i<entry_count; ++i) {
        uint16_t name_length=(uint16_t)strlen(entries[i].name);
        uint16_t data_length=(uint16_t)strlen(entries[i].data);
        uint8_t *central;
        entries[i].central_offset=position;
        central=buffer+position;
        zip_put32(central,0x02014b50U);
        zip_put16(central+4,20U);
        zip_put16(central+6,20U);
        zip_put16(central+8,entries[i].flags);
        zip_put16(central+10,entries[i].method);
        zip_put32(central+16,0x12345678U);
        zip_put32(central+20,data_length);
        zip_put32(central+24,data_length);
        zip_put16(central+28,name_length);
        zip_put16(central+30,0U);
        zip_put16(central+32,0U);
        zip_put16(central+34,0U);
        zip_put32(central+42,entries[i].local_offset);
        memcpy(central+46,entries[i].name,name_length);
        position+=46U+name_length;
    }
    cd_size=position-cd_offset;
    zip_put32(buffer+position,0x06054b50U);
    zip_put16(buffer+position+8,entry_count);
    zip_put16(buffer+position+10,entry_count);
    zip_put32(buffer+position+12,cd_size);
    zip_put32(buffer+position+16,cd_offset);
    zip_put16(buffer+position+20,0U);
    return position+22U;
}

static void test_apk_zip_inspection(void) {
    uint8_t archive[4096];
    struct apk_fixture_entry entries[4]={
        {"AndroidManifest.xml","xml",0,ZAPK_METHOD_STORE,0,0},
        {"classes.dex","dex",0,ZAPK_METHOD_STORE,0,0},
        {"lib/arm64-v8a/libdemo.so","a64",0,ZAPK_METHOD_STORE,0,0},
        {"lib/x86_64/libdemo.so","x64",0,ZAPK_METHOD_STORE,0,0}
    };
    struct zapk_info info;
    uint32_t size;

    size=make_apk_fixture(archive,entries,4);
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_OK);
    CHECK(info.entry_count==4);
    CHECK(info.manifest_count==1 && info.dex_count==1);
    CHECK(info.arm64_library_count==1 && info.x86_64_library_count==1);
    CHECK(info.total_uncompressed_bytes==12);
    CHECK(info.manifest.uncompressed_size==3);
    CHECK(info.first_dex.uncompressed_size==3);
    CHECK(info.first_dex.data_offset<size);

    /* Data-descriptor form with a CRC and sizes after compressed bytes. */
    entries[0].flags=(1U<<3);
    size=make_apk_fixture(archive,entries,1);
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_OK);
    CHECK(info.manifest_count==1);
    archive[entries[0].local_offset+30U+
            (uint32_t)strlen(entries[0].name)+
            (uint32_t)strlen(entries[0].data)+4U]=0; /* bad descriptor CRC */
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_BAD_ZIP);

    size=make_apk_fixture(archive,entries,1);
    zip_put32(archive+entries[0].central_offset+20U,0x1000U);
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_BAD_ZIP); /* data past CD */

    entries[0].flags=1U; /* encrypted entry */
    size=make_apk_fixture(archive,entries,1);
    info.entry_count=0xa5a5U;
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_UNSUPPORTED);
    CHECK(info.entry_count==0xa5a5U); /* output remains unchanged on failure */

    entries[0].flags=0;
    entries[0].name="../escape";
    size=make_apk_fixture(archive,entries,1);
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_UNSAFE_PATH);

    entries[0].name="AndroidManifest.xml";
    entries[0].method=99;
    size=make_apk_fixture(archive,entries,1);
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_UNSUPPORTED);

    entries[0].method=ZAPK_METHOD_STORE;
    size=make_apk_fixture(archive,entries,1);
    archive[entries[0].local_offset+30U]='X'; /* local/central name mismatch */
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_BAD_ZIP);

    size=make_apk_fixture(archive,entries,1);
    zip_put16(archive+size-22U+10U,0xffffU); /* ZIP64 sentinel */
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_UNSUPPORTED);

    entries[0].name="AndroidManifest.xml";
    entries[1].name="AndroidManifest.xml";
    size=make_apk_fixture(archive,entries,2);
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_BAD_ZIP);

    entries[0].name="AndroidManifest.xml";
    size=make_apk_fixture(archive,entries,1);
    archive[size-22U]=0;
    CHECK(zapk_inspect(archive,size,&info)==ZAPK_BAD_ZIP);
    CHECK(zapk_inspect(archive,21U,&info)==ZAPK_TRUNCATED);
    CHECK(zapk_inspect(NULL,size,&info)==ZAPK_BADARG);
    CHECK(zapk_inspect(archive,size,NULL)==ZAPK_BADARG);
    CHECK(zapk_result_str(ZAPK_OK)!=NULL);
    CHECK(zapk_result_str(ZAPK_UNSAFE_PATH)!=NULL);
    CHECK(zapk_result_str(-99)!=NULL);
}

static void make_minimal_dex(uint8_t dex[128]) {
    memset(dex,0,128U);
    dex[0]='d'; dex[1]='e'; dex[2]='x'; dex[3]='\n';
    dex[4]='0'; dex[5]='3'; dex[6]='5'; dex[7]=0;
    zip_put32(dex+32U,128U); /* file_size */
    zip_put32(dex+36U,112U); /* header_size */
    zip_put32(dex+40U,0x12345678U); /* endian_tag */
    zip_put32(dex+52U,112U); /* map_off */
    zip_put32(dex+104U,16U); /* data_size */
    zip_put32(dex+108U,112U); /* data_off */
    zip_put32(dex+112U,1U); /* map_list.size */
    zip_put16(dex+116U,0U); /* map item: header_item */
    zip_put32(dex+120U,1U);
    zip_put32(dex+124U,0U);
}

static void test_dex_header_inspection(void) {
    uint8_t dex[128];
    struct zdex_info info;
    make_minimal_dex(dex);
    CHECK(zdex_inspect(dex,sizeof(dex),&info)==ZDEX_OK);
    CHECK(info.version==35U && info.file_size==sizeof(dex));
    CHECK(info.map_item_count==1U && info.data_offset==112U);
    CHECK(zdex_inspect(dex,111U,&info)==ZDEX_TRUNCATED);
    CHECK(zdex_inspect(NULL,sizeof(dex),&info)==ZDEX_BADARG);

    make_minimal_dex(dex);
    zip_put32(dex+40U,0x78563412U);
    CHECK(zdex_inspect(dex,sizeof(dex),&info)==ZDEX_BAD_LAYOUT);
    make_minimal_dex(dex);
    zip_put32(dex+56U,1U);
    zip_put32(dex+60U,0xfffffffCU);
    CHECK(zdex_inspect(dex,sizeof(dex),&info)==ZDEX_BAD_LAYOUT);
    make_minimal_dex(dex);
    zip_put32(dex+112U,0xffffffffU);
    info.version=0xabcdef01U;
    CHECK(zdex_inspect(dex,sizeof(dex),&info)==ZDEX_BAD_LAYOUT);
    CHECK(info.version==0xabcdef01U); /* failure is output-atomic */
    make_minimal_dex(dex);
    dex[6]='2';
    CHECK(zdex_inspect(dex,sizeof(dex),&info)==ZDEX_UNSUPPORTED);
    make_minimal_dex(dex);
    CHECK(zdex_inspect(dex,sizeof(dex)-1U,&info)==ZDEX_BAD_LAYOUT);
    CHECK(zdex_result_str(ZDEX_OK)!=NULL);
    CHECK(zdex_result_str(-99)!=NULL);
}

static void test_runtime_lifecycle(void) {
    struct zandroid_runtime rt;
    zandroid_init(&rt, "/data/android");

    /* Initial state is DORMANT with 0 resident bytes */
    CHECK(rt.state == ZANDROID_RT_DORMANT);
    CHECK(rt.total_resident_bytes == 0);

    /* Wake runtime to WARM */
    CHECK(zandroid_runtime_wake(&rt) == ZANDROID_OK);
    CHECK(rt.state == ZANDROID_RT_WARM);
    CHECK(rt.total_resident_bytes > 0);
    CHECK(rt.stats.runtime_wakeups == 1);

    /* Suspend runtime under memory pressure */
    CHECK(zandroid_runtime_suspend(&rt) == ZANDROID_OK);
    CHECK(rt.state == ZANDROID_RT_SUSPENDED);

    /* Full stop returns to DORMANT with 0 resident bytes */
    CHECK(zandroid_runtime_stop(&rt) == ZANDROID_OK);
    CHECK(rt.state == ZANDROID_RT_DORMANT);
    CHECK(rt.total_resident_bytes == 0);
}

static void test_storage_root_validation(void) {
    struct zandroid_runtime rt;
    zandroid_init(&rt,"/data/../outside");
    CHECK(strcmp(rt.storage_root,"/data/android")==0);
    zandroid_init(&rt,"/safe/android-store");
    CHECK(strcmp(rt.storage_root,"/safe/android-store")==0);
    zandroid_init(&rt,"/");
    CHECK(strcmp(rt.storage_root,"/data/android")==0);
}

static void test_runtime_resource_budgets(void) {
    struct zandroid_runtime rt;
    struct zandroid_apk_info a={
        .package_name="org.zeroos.budgeta",
        .min_sdk=26,
        .target_sdk=ZANDROID_API_LEVEL_TARGET,
        .version_code=1,
        .abi=ZANDROID_ABI_X86_64
    };
    struct zandroid_apk_info b={
        .package_name="org.zeroos.budgetb",
        .min_sdk=26,
        .target_sdk=ZANDROID_API_LEVEL_TARGET,
        .version_code=1,
        .abi=ZANDROID_ABI_X86_64
    };
    const uint32_t mib=1024U*1024U;

    zandroid_init(&rt,"/data/android");
    CHECK(zandroid_install_apk(&rt,&a)==ZANDROID_OK);
    CHECK(zandroid_install_apk(&rt,&b)==ZANDROID_OK);
    CHECK(zandroid_set_memory_budget(&rt,4U*mib)==ZANDROID_OK);
    CHECK(zandroid_set_app_memory_limit(&rt,"org.zeroos.budgeta",2U*mib)==
          ZANDROID_OK);
    CHECK(zandroid_start_app(&rt,"org.zeroos.budgeta",3U*mib)==ZANDROID_NOSPACE);
    CHECK(rt.state==ZANDROID_RT_DORMANT && rt.total_resident_bytes==0);

    CHECK(zandroid_set_app_memory_limit(&rt,"org.zeroos.budgeta",4U*mib)==
          ZANDROID_OK);
    CHECK(zandroid_start_app(&rt,"org.zeroos.budgeta",3U*mib)==ZANDROID_OK);
    CHECK(rt.total_resident_bytes==4U*mib); /* 1 MiB estimate + app heap */
    CHECK(zandroid_start_app(&rt,"org.zeroos.budgetb",1U*mib)==ZANDROID_NOSPACE);
    CHECK(rt.apps[1].state==ZANDROID_APP_INSTALLED);
    CHECK(rt.total_resident_bytes==4U*mib); /* failed admission is atomic */
    CHECK(zandroid_set_memory_budget(&rt,3U*mib)==ZANDROID_NOSPACE);
    CHECK(rt.memory_budget_bytes==4U*mib);
    CHECK(zandroid_set_app_memory_limit(&rt,"org.zeroos.budgeta",2U*mib)==
          ZANDROID_NOSPACE);

    CHECK(zandroid_runtime_suspend(&rt)==ZANDROID_OK);
    CHECK(zandroid_uninstall_app(&rt,"org.zeroos.budgeta")==ZANDROID_BADSTATE);
    CHECK(rt.apps[0].resident_bytes==3U*mib/2U);
    CHECK(rt.total_resident_bytes==2U*mib); /* 512 KiB + half the app heap */
    CHECK(zandroid_runtime_suspend(&rt)==ZANDROID_OK); /* idempotent */
    CHECK(rt.apps[0].resident_bytes==3U*mib/2U);
    CHECK(rt.total_resident_bytes==2U*mib);

    CHECK(zandroid_runtime_wake(&rt)==ZANDROID_OK);
    CHECK(rt.total_resident_bytes==5U*mib/2U);
    CHECK(zandroid_start_app(&rt,"org.zeroos.budgeta",1U)==ZANDROID_OK);
    CHECK(rt.apps[0].resident_bytes==3U*mib/2U); /* resume keeps allocation */
    CHECK(rt.total_resident_bytes==5U*mib/2U);
    CHECK(zandroid_stop_app(&rt,"org.zeroos.budgeta")==ZANDROID_OK);
    CHECK(rt.state==ZANDROID_RT_WARM && rt.total_resident_bytes==mib);
    CHECK(zandroid_set_app_memory_limit(&rt,"org.zeroos.budgeta",1U*mib)==
          ZANDROID_OK);
    CHECK(zandroid_reset_app_settings(&rt,"org.zeroos.budgeta")==ZANDROID_OK);
    CHECK(rt.apps[0].memory_limit_bytes==0);

    CHECK(zandroid_start_app(&rt,"org.zeroos.budgetb",UINT32_MAX)==
          ZANDROID_NOSPACE);
    CHECK(rt.total_resident_bytes==mib); /* overflow rejected without mutation */
    CHECK(zandroid_runtime_stop(&rt)==ZANDROID_OK);
    CHECK(rt.state==ZANDROID_RT_DORMANT && rt.total_resident_bytes==0);
    CHECK(zandroid_set_memory_budget(&rt,512U*1024U)==ZANDROID_OK);
    CHECK(zandroid_runtime_wake(&rt)==ZANDROID_NOSPACE);
    CHECK(rt.state==ZANDROID_RT_DORMANT && rt.total_resident_bytes==0);
    CHECK(zandroid_set_memory_budget(&rt,mib)==ZANDROID_OK);
    CHECK(zandroid_runtime_wake(&rt)==ZANDROID_OK);
    CHECK(rt.total_resident_bytes==mib);
    CHECK(zandroid_runtime_stop(&rt)==ZANDROID_OK);
}

static void test_app_lifecycle_and_dormancy(void) {
    struct zandroid_runtime rt;
    enum zandroid_app_state state;
    zandroid_init(&rt, "/data/android");

    struct zandroid_apk_info apk = {
        .package_name = "org.zeroos.calc",
        .min_sdk = 26,
        .target_sdk = 34,
        .abi = ZANDROID_ABI_X86_64,
        .version_code = 100,
        .requested_perms = ZANDROID_PERM_INTERNET | ZANDROID_PERM_POST_NOTIFICATIONS,
        .apk_size_bytes = 2048000
    };

    CHECK(zandroid_install_apk(&rt, &apk) == ZANDROID_OK);
    CHECK(zandroid_get_app_state(&rt, "org.zeroos.calc", &state) == ZANDROID_OK);
    CHECK(state == ZANDROID_APP_INSTALLED);
    CHECK(rt.state == ZANDROID_RT_DORMANT); /* installing does not wake ART */
    CHECK(rt.total_resident_bytes == 0);

    /* Starting app demand-wakes runtime and assigns memory */
    CHECK(zandroid_start_app(&rt, "org.zeroos.calc", 8 * 1024 * 1024) == ZANDROID_OK);
    CHECK(zandroid_get_app_state(&rt, "org.zeroos.calc", &state) == ZANDROID_OK);
    CHECK(state == ZANDROID_APP_RUNNING);
    CHECK(rt.state == ZANDROID_RT_ACTIVE);
    CHECK(rt.total_resident_bytes >= 8 * 1024 * 1024);

    /* Pause app */
    CHECK(zandroid_pause_app(&rt, "org.zeroos.calc") == ZANDROID_OK);
    CHECK(zandroid_get_app_state(&rt, "org.zeroos.calc", &state) == ZANDROID_OK);
    CHECK(state == ZANDROID_APP_PAUSED);

    /* Stop app */
    CHECK(zandroid_stop_app(&rt, "org.zeroos.calc") == ZANDROID_OK);
    CHECK(zandroid_get_app_state(&rt, "org.zeroos.calc", &state) == ZANDROID_OK);
    CHECK(state == ZANDROID_APP_STOPPED);

    /* Stop runtime completely -> 0 resident bytes */
    CHECK(zandroid_runtime_stop(&rt) == ZANDROID_OK);
    CHECK(rt.total_resident_bytes == 0);
    CHECK(rt.state == ZANDROID_RT_DORMANT);

    /* Uninstall app */
    CHECK(zandroid_uninstall_app(&rt, "org.zeroos.calc") == ZANDROID_OK);
    CHECK(zandroid_get_app_state(&rt, "org.zeroos.calc", &state) == ZANDROID_NOTFOUND);
}

static void test_dual_abi_metadata_policy(void) {
    struct zandroid_runtime rt;
    struct zandroid_apk_info arm64 = {
        .package_name = "org.zeroos.arm64sample",
        .min_sdk = 26,
        .target_sdk = ZANDROID_API_LEVEL_TARGET,
        .version_code = 1,
        .abi = ZANDROID_ABI_ARM64_V8A
    };
    struct zandroid_apk_info invalid = {
        .package_name = "org.zeroos.unsupportedabi",
        .min_sdk = 26,
        .target_sdk = ZANDROID_API_LEVEL_TARGET,
        .version_code = 1,
        .abi = ZANDROID_ABI_UNSPECIFIED
    };

    zandroid_init(&rt, "/data/android");
    /* Both selected ABI classes pass package-metadata admission. This is
     * not evidence that either APK can execute in an Android runtime. */
    CHECK(zandroid_install_apk(&rt, &arm64) == ZANDROID_OK);
    CHECK(rt.apps[0].apk.abi == ZANDROID_ABI_ARM64_V8A);
    CHECK(zandroid_install_apk(&rt, &invalid) == ZANDROID_UNSUPPORTED);
    invalid.abi = (enum zandroid_abi)99;
    CHECK(zandroid_install_apk(&rt, &invalid) == ZANDROID_UNSUPPORTED);
}

static void test_permissions_matrix(void) {
    struct zandroid_runtime rt;
    zandroid_init(&rt, "/data/android");

    struct zandroid_apk_info apk = {
        .package_name = "org.zeroos.camera",
        .min_sdk = 28,
        .target_sdk = 34,
        .abi = ZANDROID_ABI_X86_64,
        .version_code = 1,
        .requested_perms = ZANDROID_PERM_INTERNET | ZANDROID_PERM_CAMERA | ZANDROID_PERM_RECORD_AUDIO
    };
    CHECK(zandroid_install_apk(&rt, &apk) == ZANDROID_OK);

    /* User-selected safe default: even network is denied until granted. */
    CHECK(zandroid_check_permission(&rt, "org.zeroos.camera", ZANDROID_PERM_INTERNET) == ZANDROID_PERMISSION_DENIED);
    CHECK(zandroid_grant_permission(&rt, "org.zeroos.camera", ZANDROID_PERM_INTERNET) == ZANDROID_OK);
    CHECK(zandroid_check_permission(&rt, "org.zeroos.camera", ZANDROID_PERM_INTERNET) == ZANDROID_OK);
    CHECK(zandroid_revoke_permission(&rt, "org.zeroos.camera", ZANDROID_PERM_INTERNET) == ZANDROID_OK);

    /* Dangerous runtime permission: camera denied initially */
    CHECK(zandroid_check_permission(&rt, "org.zeroos.camera", ZANDROID_PERM_CAMERA) == ZANDROID_PERMISSION_DENIED);
    CHECK(rt.stats.permissions_rejected == 2);

    /* Grant camera permission */
    CHECK(zandroid_grant_permission(&rt, "org.zeroos.camera", ZANDROID_PERM_CAMERA) == ZANDROID_OK);
    CHECK(zandroid_check_permission(&rt, "org.zeroos.camera", ZANDROID_PERM_CAMERA) == ZANDROID_OK);

    /* Revoke camera permission */
    CHECK(zandroid_revoke_permission(&rt, "org.zeroos.camera", ZANDROID_PERM_CAMERA) == ZANDROID_OK);
    CHECK(zandroid_check_permission(&rt, "org.zeroos.camera", ZANDROID_PERM_CAMERA) == ZANDROID_PERMISSION_DENIED);
    CHECK(rt.stats.permissions_rejected == 3);

    /* Permission APIs reject unknown and multi-bit requests. */
    CHECK(zandroid_grant_permission(&rt,"org.zeroos.camera",0)==ZANDROID_BADARG);
    CHECK(zandroid_grant_permission(&rt,"org.zeroos.camera",
          ZANDROID_PERM_CAMERA|ZANDROID_PERM_RECORD_AUDIO)==ZANDROID_BADARG);
    CHECK(zandroid_check_permission(&rt,"org.zeroos.camera",1u<<31)==ZANDROID_BADARG);

    /* Cannot grant permission not requested in manifest */
    CHECK(zandroid_grant_permission(&rt, "org.zeroos.camera", ZANDROID_PERM_ACCESS_FINE_LOCATION) == ZANDROID_BADARG);

    /* Reset returns the app to least privilege and clears every user grant. */
    CHECK(zandroid_grant_permission(&rt,"org.zeroos.camera",
                                    ZANDROID_PERM_CAMERA)==ZANDROID_OK);
    CHECK(zandroid_grant_permission(&rt,"org.zeroos.camera",
                                    ZANDROID_PERM_INTERNET)==ZANDROID_OK);
    CHECK(zandroid_reset_app_permissions(&rt,"org.zeroos.camera")==ZANDROID_OK);
    CHECK(zandroid_check_permission(&rt,"org.zeroos.camera",
                                    ZANDROID_PERM_CAMERA)==
          ZANDROID_PERMISSION_DENIED);
    CHECK(zandroid_check_permission(&rt,"org.zeroos.camera",
                                    ZANDROID_PERM_INTERNET)==
          ZANDROID_PERMISSION_DENIED);
    CHECK(zandroid_reset_app_permissions(&rt,"org.zeroos.missing")==
          ZANDROID_NOTFOUND);
}

static void test_path_translation_and_sandboxing(void) {
    struct zandroid_runtime rt;
    char path[128];
    zandroid_init(&rt, "/data/android");

    struct zandroid_apk_info apk = {
        .package_name = "org.zeroos.notes",
        .min_sdk = 26,
        .target_sdk = 34,
        .abi = ZANDROID_ABI_X86_64,
        .requested_perms = ZANDROID_PERM_SHARED_STORAGE
    };
    CHECK(zandroid_install_apk(&rt, &apk) == ZANDROID_OK);

    /* Shared storage stays private until the user grants the app access. */
    CHECK(zandroid_translate_path(&rt, "org.zeroos.notes", "/sdcard/docs/note.txt", path, sizeof(path)) == ZANDROID_PERMISSION_DENIED);
    CHECK(zandroid_grant_permission(&rt,"org.zeroos.notes",
                                    ZANDROID_PERM_SHARED_STORAGE)==ZANDROID_OK);
    CHECK(zandroid_translate_path(&rt,"org.zeroos.notes",
                                  "/sdcard/docs/note.txt",path,16)==
          ZANDROID_NOSPACE);
    CHECK(zandroid_translate_path(&rt, "org.zeroos.notes", "/sdcard/docs/note.txt", path, sizeof(path)) == ZANDROID_OK);
    CHECK(strcmp(path, "/data/android/shared/docs/note.txt") == 0);
    CHECK(zandroid_revoke_permission(&rt,"org.zeroos.notes",
                                     ZANDROID_PERM_SHARED_STORAGE)==ZANDROID_OK);
    CHECK(zandroid_translate_path(&rt, "org.zeroos.notes", "/sdcard/docs/note.txt", path, sizeof(path)) == ZANDROID_PERMISSION_DENIED);
    CHECK(zandroid_grant_permission(&rt,"org.zeroos.notes",
                                    ZANDROID_PERM_SHARED_STORAGE)==ZANDROID_OK);

    /* App private storage translation */
    CHECK(zandroid_translate_path(&rt, "org.zeroos.notes", "/data/databases/app.db", path, sizeof(path)) == ZANDROID_OK);
    CHECK(strcmp(path, "/data/android/data/org.zeroos.notes/databases/app.db") == 0);

    /* Sandbox escape attempt via .. rejected */
    CHECK(zandroid_translate_path(&rt, "org.zeroos.notes", "/sdcard/../etc/passwd", path, sizeof(path)) == ZANDROID_UNSUPPORTED);
    CHECK(rt.stats.path_traversals_blocked == 1);

    /* Component boundaries cannot alias another root/package. */
    CHECK(zandroid_translate_path(&rt,"org.zeroos.notes","/sdcard-backup/x",
                                  path,sizeof(path))==ZANDROID_UNSUPPORTED);
    CHECK(zandroid_translate_path(&rt,"org.zeroos.notes",
                                  "/data/data/org.zeroos.other/secrets",
                                  path,sizeof(path))==ZANDROID_UNSUPPORTED);
    CHECK(zandroid_translate_path(&rt,"org.zeroos.notes","/data/database/x",
                                  path,sizeof(path))==ZANDROID_OK);
    CHECK(strcmp(path,"/data/android/data/org.zeroos.notes/database/x")==0);

    /* Access outside allowed root rejected */
    CHECK(zandroid_translate_path(&rt, "org.zeroos.notes", "/etc/shadow", path, sizeof(path)) == ZANDROID_UNSUPPORTED);
    CHECK(rt.stats.path_traversals_blocked == 4);
}

static void test_bridges_and_fault_isolation(void) {
    struct zandroid_runtime rt;
    zandroid_init(&rt, "/data/android");

    struct zandroid_apk_info apk = {
        .package_name = "org.zeroos.messenger",
        .min_sdk = 26,
        .target_sdk = 34,
        .abi = ZANDROID_ABI_X86_64,
        .requested_perms = ZANDROID_PERM_INTERNET | ZANDROID_PERM_POST_NOTIFICATIONS
    };
    CHECK(zandroid_install_apk(&rt, &apk) == ZANDROID_OK);
    CHECK(zandroid_start_app(&rt, "org.zeroos.messenger", 4 * 1024 * 1024) == ZANDROID_OK);

    /* Graphics bridge */
    struct zandroid_gfx_frame frame = {
        .width = 1366,
        .height = 768,
        .stride = 1366,
        .damage_x = 0,
        .damage_y = 0,
        .damage_w = 400,
        .damage_h = 300,
        .frame_seq = 1
    };
    CHECK(zandroid_bridge_submit_frame(&rt, "org.zeroos.messenger", &frame) == ZANDROID_OK);
    CHECK(rt.stats.frames_rendered == 1);

    /* Notification bridge without permission fails */
    CHECK(zandroid_bridge_post_notification(&rt, "org.zeroos.messenger", 1, "Msg", "Hello", 2) == ZANDROID_PERMISSION_DENIED);

    /* Grant notification permission and post */
    CHECK(zandroid_grant_permission(&rt, "org.zeroos.messenger", ZANDROID_PERM_POST_NOTIFICATIONS) == ZANDROID_OK);
    CHECK(zandroid_bridge_post_notification(&rt, "org.zeroos.messenger", 1, "Msg", "Hello", 2) == ZANDROID_OK);
    CHECK(rt.stats.notifications_posted == 1);
    CHECK(zandroid_revoke_permission(&rt,"org.zeroos.messenger",
                                     ZANDROID_PERM_POST_NOTIFICATIONS)==
          ZANDROID_OK);
    CHECK(rt.notifications[0].active==0);
    CHECK(zandroid_bridge_post_notification(&rt,"org.zeroos.messenger",1,
                                            "Msg","Denied",2)==
          ZANDROID_PERMISSION_DENIED);
    CHECK(zandroid_grant_permission(&rt,"org.zeroos.messenger",
                                    ZANDROID_PERM_POST_NOTIFICATIONS)==
          ZANDROID_OK);
    CHECK(zandroid_bridge_post_notification(&rt,"org.zeroos.messenger",1,
                                            "Msg","Hello again",2)==
          ZANDROID_OK);
    CHECK(rt.stats.notifications_posted==2);
    CHECK(zandroid_bridge_cancel_notification(&rt, "org.zeroos.messenger", 1) == ZANDROID_OK);

    /* Settings reset revokes access and clears live notifications. */
    CHECK(zandroid_grant_permission(&rt,"org.zeroos.messenger",
                                    ZANDROID_PERM_INTERNET)==ZANDROID_OK);
    CHECK(zandroid_bridge_post_notification(&rt,"org.zeroos.messenger",2,
                                            "Msg","Reset me",2)==ZANDROID_OK);
    CHECK(zandroid_reset_app_permissions(&rt,"org.zeroos.messenger")==
          ZANDROID_OK);
    CHECK(zandroid_check_permission(&rt,"org.zeroos.messenger",
                                    ZANDROID_PERM_INTERNET)==
          ZANDROID_PERMISSION_DENIED);
    CHECK(rt.notifications[0].active==0);
    CHECK(zandroid_bridge_post_notification(&rt,"org.zeroos.messenger",3,
                                            "Msg","Denied",2)==
          ZANDROID_PERMISSION_DENIED);

    /* Motion bridge */
    struct zandroid_motion_event motion = {
        .action = ZANDROID_MOTION_DOWN,
        .x = 200,
        .y = 150,
        .pointer_id = 0,
        .timestamp_ms = 1000
    };
    CHECK(zandroid_bridge_inject_motion(&rt, "org.zeroos.messenger", &motion) == ZANDROID_OK);

    /* Fault isolation: app crash does NOT kill runtime */
    CHECK(zandroid_crash_app(&rt, "org.zeroos.messenger") == ZANDROID_OK);
    enum zandroid_app_state st;
    CHECK(zandroid_get_app_state(&rt, "org.zeroos.messenger", &st) == ZANDROID_OK);
    CHECK(st == ZANDROID_APP_STOPPED);
    CHECK(rt.apps[0].crashes == 1);
    CHECK(rt.stats.apps_crashed == 1);
    CHECK(rt.state == ZANDROID_RT_WARM); /* runtime is still alive */
}

void test_android_suite(int *p_checks, int *p_failures) {
    RUN(test_apk_zip_inspection);
    RUN(test_dex_header_inspection);
    RUN(test_runtime_lifecycle);
    RUN(test_storage_root_validation);
    RUN(test_runtime_resource_budgets);
    RUN(test_app_lifecycle_and_dormancy);
    RUN(test_dual_abi_metadata_policy);
    RUN(test_permissions_matrix);
    RUN(test_path_translation_and_sandboxing);
    RUN(test_bridges_and_fault_isolation);
    if (p_checks) *p_checks += checks;
    if (p_failures) *p_failures += failures;
}
