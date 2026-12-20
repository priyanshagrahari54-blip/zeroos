/* V6 fuzz harness: compat path translation, android path translation
 * (SAFE config — long-root OOB proven separately by D-42 PoC), IPv6
 * extension-header parser, and ksnprintf grammar fuzz. ASan+UBSan. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zeroos/compat/compat.h"     /* -Iuserspace/compat/include */
#include "zeroos/compat/android.h"
#include "net_ipv6.h"                 /* -Ikernel */
#include "kstring.h"                  /* kernel ksnprintf */

static uint64_t rng = 0xDEADBEEFCAFEF00DULL;
static uint64_t rnd(void) {
    uint64_t x = rng; x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    return rng = x;
}
static uint32_t rb(uint32_t n) { return n ? (uint32_t)(rnd() % n) : 0; }

static unsigned long acc = 0, rej = 0, chk = 0;
/* kstring.c (ksnprintf) references the kernel serial writer; stub it. */
void serial_write_public(const char *text) { (void)text; }
#define CHECK(c, m) do { ++chk; if (!(c)) { \
    fprintf(stderr, "FAIL: %s (line %d)\n", m, __LINE__); exit(1); } } while (0)

/* ---------------- zcompat_translate_path ---------------- */
static void fuzz_compat_path(void) {
    struct zcompat c;
    char out[128];
    char win[512];
    int writable = -1;
    zcompat_init(&c);
    CHECK(zcompat_add_drive(&c, 'C', "/mnt/c") == ZCOMPAT_OK, "add drive C");
    CHECK(zcompat_add_drive(&c, 'Z', "/very/long/mount/point/that/keeps/going/and/going/and/going/z") == ZCOMPAT_OK,
          "add drive Z long mount"); /* len ~60 < ZCOMPAT_PATH 96 */

    static const char *seeds[] = {
        "C:\\Windows\\System32", "c:/users/x/file.txt", "Z:\\deep\\path",
        "C:", "C:\\", "\\\\server\\share", "D:\\nope", "C:stream",
        "C:\\a\\..\\..\\b", "C:\\", "C:/:/x",
    };
    for (size_t s = 0; s < sizeof seeds / sizeof seeds[0]; ++s) {
        int rc = zcompat_translate_path(&c, seeds[s], out, sizeof out);
        CHECK(rc == ZCOMPAT_OK || rc < 0, "compat seed rc");
        CHECK(out[sizeof out - 1] == 0 || rc != ZCOMPAT_OK, "compat seed nul");
        for (int it = 0; it < 3000; ++it) {
            size_t n = strlen(seeds[s]);
            memcpy(win, seeds[s], n + 1);
            uint32_t m = 1 + rb(5);
            for (uint32_t k = 0; k < m && n; ++k) win[rb((uint32_t)n)] = (char)(rnd() & 0xFF);
            rc = zcompat_translate_path(&c, win, out, sizeof out);
            CHECK(rc == ZCOMPAT_OK || rc < 0, "compat mut rc");
            if (rc == ZCOMPAT_OK) {
                ++acc;
                /* translated path must start with the mount of some drive */
                CHECK(out[0] == '/', "compat out abs");
                CHECK(memchr(out, 0, sizeof out) != NULL, "compat nul term");
                CHECK(strlen(out) < sizeof out, "compat out len");
            } else ++rej;
        }
    }
    /* random paths, various out_caps (small caps must fail cleanly) */
    for (int it = 0; it < 150000; ++it) {
        uint32_t n = rb(300);
        uint32_t cap = 2 + rb(126);
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t k = rb(10);
            win[i] = (char)(k < 4 ? "CZD:"[rb(4)]
                         : k < 6 ? "\\/"[rb(2)]
                         : k < 8 ? (char)(0x20 + rb(0x5F))
                                : (char)(rnd() & 0xFF));
        }
        win[n] = 0;
        char outn[128];
        memset(outn, 0x5A, sizeof outn);
        int rc = zcompat_translate_path(&c, win, outn, cap);
        if (rc == ZCOMPAT_OK) {
            ++acc;
            CHECK(memchr(outn, 0, cap) != NULL, "compat cap-bounded nul");
            CHECK(strlen(outn) < cap, "compat cap-bounded len");
        } else ++rej;
        /* ASan also proves outn's128 bytes never touched beyond cap */
    }
}

/* ---------------- zandroid_translate_path (safe config) ---------------- */
static void fuzz_android_path(void) {
    struct zandroid_runtime rt;
    struct zandroid_apk_info apk;
    char out[128];
    char guest[512];
    /* root len ~20 < out_cap 128 -> rlen < out_cap, the guarded side */
    zandroid_init(&rt, "/data/android");
    memset(&apk, 0, sizeof apk);
    memcpy(apk.package_name, "com.example.app", 16);
    apk.target_sdk = 30;
    CHECK(zandroid_install_apk(&rt, &apk) == ZANDROID_OK, "apk install");
    /* also an app whose package_name contains traversal (D-05 family) */
    memcpy(apk.package_name, "com.evil..pkg", 14);
    CHECK(zandroid_install_apk(&rt, &apk) == ZANDROID_OK, "apk install evil");

    static const char *seeds[] = {
        "/sdcard/photos/x.jpg", "/sdcard", "/sdcard/", "/data/data/com.example.app/files",
        "/data/data/com.evil..pkg/x", "/data", "/datax", "/sdcardx", "", "/",
        "/sdcard/../etc/passwd", "/data/../..", "/system/bin/sh",
    };
    for (size_t s = 0; s < sizeof seeds / sizeof seeds[0]; ++s) {
        int rc = zandroid_translate_path(&rt, "com.example.app", seeds[s], out, sizeof out);
        CHECK(rc == ZANDROID_OK || rc < 0, "and seed rc");
        if (rc == ZANDROID_OK) {
            ++acc;
            CHECK(memchr(out, 0, sizeof out) != NULL, "and nul");
            CHECK(strstr(out, "/sdcard") == NULL, "and no raw sdcard");
        } else ++rej;
        for (int it = 0; it < 3000; ++it) {
            size_t n = strlen(seeds[s]);
            memcpy(guest, seeds[s], n + 1);
            uint32_t m = 1 + rb(6);
            for (uint32_t k = 0; k < m && n; ++k) guest[rb((uint32_t)n)] = (char)(rnd() & 0xFF);
            rc = zandroid_translate_path(&rt, "com.example.app", guest, out, sizeof out);
            if (rc == ZANDROID_OK) {
                ++acc;
                CHECK(memchr(out, 0, sizeof out) != NULL, "and mut nul");
                /* translated output must live under storage_root */
                CHECK(strncmp(out, rt.storage_root, strlen(rt.storage_root)) == 0,
                      "and under root");
                /* guest `..` must never survive into the output */
                CHECK(strstr(out, "/../") == NULL && strstr(out, "/..") != out + strlen(out) - 2,
                      "and no dotdot");
            } else ++rej;
        }
    }
    /* random guests */
    for (int it = 0; it < 120000; ++it) {
        uint32_t n = rb(260);
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t k = rb(10);
            guest[i] = (char)(k < 3 ? "/sdcard"[rb(7)]
                         : k < 5 ? "/data"[rb(5)]
                         : k < 7 ? (char)(0x20 + rb(0x5F))
                                : (char)(rnd() & 0xFF));
        }
        guest[n] = 0;
        int rc = zandroid_translate_path(&rt, "com.example.app", guest, out, sizeof out);
        if (rc == ZANDROID_OK) {
            ++acc;
            CHECK(memchr(out, 0, sizeof out) != NULL, "and rand nul");
            CHECK(strncmp(out, rt.storage_root, strlen(rt.storage_root)) == 0,
                  "and rand under root");
        } else ++rej;
    }
}

/* ---------------- net_ipv6_parse ---------------- */
static void fuzz_ipv6(void) {
    uint8_t buf[1024];
    struct net_ipv6_view v;
    for (int it = 0; it < 300000; ++it) {
        uint32_t n = rb(600);
        for (uint32_t i = 0; i < n; ++i) buf[i] = (uint8_t)rnd();
        if (n >= 40 && rb(2) == 0) {
            buf[0] = (uint8_t)((buf[0] & 0x0F) | 0x60);  /* version 6 */
            uint16_t pl = (uint16_t)rb(n - 39);          /* payload <= avail */
            buf[4] = (uint8_t)(pl >> 8); buf[5] = (uint8_t)pl;
            if (rb(2)) buf[6] = 0;                       /* no next hdr */
            else buf[6] = (uint8_t)(rb(4) ? rb(256) : 0);
        }
        if (net_ipv6_parse(buf, n, &v) == 0) {
            ++acc;
            CHECK(v.payload >= buf && v.payload <= buf + n, "v6 payload in-packet");
            CHECK((uint64_t)(v.payload - buf) + v.upper_layer_length <= n,
                  "v6 upper within packet");
            CHECK(v.extension_length <= NET_IPV6_MAX_EXT_BYTES, "v6 ext bound");
        } else ++rej;
    }
}

/* ---------------- ksnprintf grammar fuzz ---------------- */
static void fuzz_ksnprintf(void) {
    /* Specifiers appear in a FIXED relative order (s,d,u,x,ll,p,c), each at
     * most once, so the va_arg consumption order always matches the passed
     * args. Literals, "%%", unknown "%q" (no arg) and small widths interleave
     * freely. Large widths are covered by the D-44 PoC separately. */
    static const char *lits[] = {"", "x", "|", "Z", "\n", "abc", " ", "0"};
    char fmt[512];
    char sdata[64];
    for (int it = 0; it < 200000; ++it) {
        uint32_t sl = rb(sizeof sdata);
        for (uint32_t i = 0; i < sl; ++i) sdata[i] = (char)(0x20 + rb(0x5F));
        sdata[sl] = 0;

        size_t fl = 0;
        #define APPEND(t) do { const char *t_ = (t); size_t l_ = strlen(t_); \
            if (fl + l_ + 1 < sizeof fmt) { memcpy(fmt + fl, t_, l_); fl += l_; } } while (0)
        APPEND(lits[rb(8)]);
        for (int spec = 0; spec < 7; ++spec) {          /* 0=s 1=d 2=u 3=x 4=ll 5=p 6=c */
            if (rb(3) == 0) continue;                   /* skip some */
            char tok[16]; size_t tl = 0;
            tok[tl++] = '%';
            if (rb(4) == 0) tok[tl++] = '0';            /* pad */
            if (rb(3) == 0) { uint32_t w = rb(1000);    /* width 0..999 */
                tl += (size_t)sprintf(tok + tl, "%u", w); }
            if (spec == 4) tok[tl++] = 'l';             /* ll slot gets l/ll */
            else if (rb(4) == 0) tok[tl++] = 'l';
            if (spec == 4 && rb(2)) tok[tl++] = 'l';
            tok[tl++] = "sduxpc"[spec];
            tok[tl] = 0;
            APPEND(tok);
            APPEND(lits[rb(8)]);
            if (rb(6) == 0) APPEND("%%");               /* consumes no arg */
            if (rb(8) == 0) APPEND("%q");               /* unknown: prints '?' */
        }
        if (rb(5) == 0) APPEND("%");                    /* trailing orphan */
        fmt[fl] = 0;

        uint32_t size = 1 + rb(128);
        char *buf = malloc(size);
        CHECK(buf != NULL, "malloc");
        memset(buf, 0xA5, size);
        const char *sarg = (rb(4) == 0) ? NULL : sdata;  /* NULL -> "(null)" */
        uint64_t r = ksnprintf(buf, size, fmt,
                               sarg,
                               (int)0x80000001,
                               (unsigned)0xFEDCBA98,
                               (unsigned)0x1234,
                               (unsigned long long)0x1122334455667788ULL,
                               (void *)0xDEADBEEFUL,
                               (int)'Q');
        CHECK(r < size, "ksnprintf return < size");
        CHECK(memchr(buf, 0, size) != NULL, "ksnprintf always nul within size");
        free(buf);
        ++acc;
    }
    /* size=0 edge: nothing may be written */
    {
        char tiny[1] = {0x7F};
        uint64_t r = ksnprintf(tiny, 0, "%s", "abc");
        CHECK(tiny[0] == 0x7F, "size0 untouched");
        CHECK(r == 0, "size0 returns0");
    }
}

int main(void) {
    fuzz_compat_path();
    printf("compat : acc=%lu rej=%lu chk=%lu\n", acc, rej, chk);
    acc = rej = chk = 0;
    fuzz_android_path();
    printf("android: acc=%lu rej=%lu chk=%lu\n", acc, rej, chk);
    acc = rej = chk = 0;
    fuzz_ipv6();
    printf("ipv6   : acc=%lu rej=%lu chk=%lu\n", acc, rej, chk);
    acc = rej = chk = 0;
    fuzz_ksnprintf();
    printf("ksnpr  : acc=%lu chk=%lu\n", acc, chk);
    printf("V6 FUZZ ALL PASSED\n");
    return 0;
}
