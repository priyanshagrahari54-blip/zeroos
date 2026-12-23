/* zwbrowser_crtcompat.c — CRT-less startup + minimal C runtime for
 * ZeroBrowser.exe.  The exe links against msvcrt.dll (present on every
 * Windows since 95) instead of the Windows 10-only Universal CRT, so it
 * runs on Windows 7 machines (e.g. a 2010 Lenovo G560) with no "api-ms-
 * win-crt-*.dll is missing" error.  zig cc -nostdlib + generated msvcrt
 * import library (tools/build_win32.sh).
 */
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

/* ---- entry points (no CRT startup is linked) ---- */
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int);

void WinMainCRTStartup(void) {
    ExitProcess((UINT)WinMain(GetModuleHandleA(NULL), NULL, GetCommandLineA(),
                              10 /* SW_SHOWDEFAULT */));
}
void wWinMainCRTStartup(void) { WinMainCRTStartup(); }

/* mingw headers compiled in UCRT mode reference __acrt_iob_func; the
 * msvcrt.dll (Win95+) equivalent is __iob_func.  Provide the bridge. */
extern FILE *__cdecl __iob_func(void);
FILE *__cdecl __acrt_iob_func(unsigned idx) { return &__iob_func()[idx]; }

/* ---- minimal vsnprintf/snprintf (the exe's own; msvcrt's are not
 * guaranteed to exist under these names on Windows 7) ---- */
static void put_ch(char *buf, size_t cap, size_t *pos, char c) {
    if (*pos + 1 < cap)
        buf[*pos] = c;
    (*pos)++;
}

static void put_num(char *buf, size_t cap, size_t *pos, unsigned long long v,
                    int base, int neg, int width, int zero_pad, int upper) {
    char tmp[24];
    int n = 0, i;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (v == 0)
        tmp[n++] = '0';
    while (v && n < (int)sizeof(tmp)) {
        tmp[n++] = digits[v % (unsigned)base];
        v /= (unsigned)base;
    }
    if (neg && zero_pad) {
        put_ch(buf, cap, pos, '-');
        if (width > 0)
            width--;
        neg = 0;
    }
    while (n + (neg ? 1 : 0) < width && zero_pad)
        put_ch(buf, cap, pos, '0');
    if (neg)
        put_ch(buf, cap, pos, '-');
    while (n + 0 < width && !zero_pad)
        put_ch(buf, cap, pos, ' '), width--;
    for (i = n - 1; i >= 0; --i)
        put_ch(buf, cap, pos, tmp[i]);
}

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    size_t pos = 0;
    if (!buf || !fmt)
        return -1;
    while (*fmt) {
        if (*fmt != '%') {
            put_ch(buf, cap, &pos, *fmt++);
            continue;
        }
        fmt++;
        {
            int zero_pad = 0, width = 0, is_long = 0, is_ll = 0;
            while (*fmt == '0') { zero_pad = 1; fmt++; }
            while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
            while (*fmt == 'l') { is_long = 1; fmt++; }
            if (*fmt == 'l') { is_ll = 1; fmt++; }
            if (*fmt == 'z') { is_long = 1; fmt++; }
            switch (*fmt) {
            case 'd':
            case 'i': {
                long long v = (is_ll || is_long) ? va_arg(ap, long long)
                                                : va_arg(ap, int);
                int neg = v < 0;
                unsigned long long uv = neg ? (unsigned long long)(-(v + 1)) + 1
                                            : (unsigned long long)v;
                put_num(buf, cap, &pos, uv, 10, neg, width, zero_pad, 0);
                break;
            }
            case 'u': {
                unsigned long long uv = (is_ll || is_long)
                                            ? va_arg(ap, unsigned long long)
                                            : va_arg(ap, unsigned int);
                put_num(buf, cap, &pos, uv, 10, 0, width, zero_pad, 0);
                break;
            }
            case 'x':
            case 'X': {
                unsigned long long uv = (is_ll || is_long)
                                            ? va_arg(ap, unsigned long long)
                                            : va_arg(ap, unsigned int);
                put_num(buf, cap, &pos, uv, 16, 0, width, zero_pad, *fmt == 'X');
                break;
            }
            case 'p': {
                unsigned long long uv = (unsigned long long)(size_t)va_arg(ap, void *);
                put_ch(buf, cap, &pos, '0');
                put_ch(buf, cap, &pos, 'x');
                put_num(buf, cap, &pos, uv, 16, 0, width, 0, 0);
                break;
            }
            case 'c':
                put_ch(buf, cap, &pos, (char)va_arg(ap, int));
                break;
            case 's': {
                const char *s = va_arg(ap, const char *);
                size_t n = 0;
                if (!s)
                    s = "(null)";
                while (s[n])
                    n++;
                while ((int)n < width) {
                    put_ch(buf, cap, &pos, ' ');
                    width--;
                }
                while (*s)
                    put_ch(buf, cap, &pos, *s++);
                break;
            }
            case '%':
                put_ch(buf, cap, &pos, '%');
                break;
            default:
                put_ch(buf, cap, &pos, '%');
                if (*fmt)
                    put_ch(buf, cap, &pos, *fmt);
                break;
            }
            if (*fmt)
                fmt++;
        }
    }
    if (cap) {
        if (pos < cap)
            buf[pos] = 0;
        else
            buf[cap - 1] = 0;
    }
    return (int)pos;
}

int snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return r;
}
