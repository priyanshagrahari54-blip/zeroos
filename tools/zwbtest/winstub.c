/* Win32 stub implementations for the Linux browser regression test. */
#include "windows.h"
#include "shellapi.h"
#include <stdio.h>
#include <string.h>

const GUID CLSID_ShellLink = {0x00021401, 0, 0, {0xC0,0,0,0,0,0,0,0x46}};
const GUID IID_IShellLinkA = {0x000214EE, 0, 0, {0xC0,0,0,0,0,0,0,0x46}};
const GUID IID_IPersistFile = {0x0000010b, 0, 0, {0xC0,0,0,0,0,0,0,0x46}};

static uint64_t g_tick = 1000;

int RegisterClassA(const WNDCLASSA *wc) { (void)wc; return 1; }
HWND CreateWindowA(const char *cls, const char *title, uint32_t style,
                   int x, int y, int w, int h, HWND parent, HMENU menu,
                   HINSTANCE inst, void *param) {
    (void)cls; (void)title; (void)style; (void)x; (void)y; (void)w; (void)h;
    (void)parent; (void)menu; (void)inst; (void)param;
    return (HWND)(intptr_t)0x1234;
}
BOOL GetMessageA(MSG *m, HWND w, UINT a, UINT b) { (void)m; (void)w; (void)a; (void)b; return 0; }
BOOL PeekMessageA(MSG *m, HWND w, UINT a, UINT b, UINT f) { (void)m; (void)w; (void)a; (void)b; (void)f; return 0; }
BOOL TranslateMessage(const MSG *m) { (void)m; return 1; }
LRESULT DispatchMessageA(const MSG *m) { (void)m; return 0; }
void PostQuitMessage(int code) { (void)code; }
LRESULT DefWindowProcA(HWND w, UINT m, WPARAM wp, LPARAM lp) { (void)w; (void)m; (void)wp; (void)lp; return 0; }
HDC BeginPaint(HWND w, PAINTSTRUCT *ps) { (void)w; (void)ps; return (HDC)1; }
BOOL EndPaint(HWND w, const PAINTSTRUCT *ps) { (void)w; (void)ps; return 1; }
int StretchDIBits(HDC dc, int xd, int yd, int dw, int dh, int xs, int ys,
                  int ws, int hs, const void *bits, const BITMAPINFO *bi,
                  UINT usage, DWORD rop) {
    (void)dc; (void)xd; (void)yd; (void)dw; (void)dh; (void)xs; (void)ys;
    (void)ws; (void)hs; (void)bits; (void)bi; (void)usage; (void)rop;
    return dh;
}
BOOL InvalidateRect(HWND w, const void *r, BOOL erase) { (void)w; (void)r; (void)erase; return 1; }
HWND GetActiveWindow(void) { return (HWND)(intptr_t)0x1234; }
short GetKeyState(int key) { (void)key; return 0; }
HCURSOR LoadCursor(HINSTANCE inst, LPCSTR name) { (void)inst; (void)name; return (HCURSOR)1; }
uint64_t GetTickCount64(void) { return g_tick += 50; }
uint32_t GetEnvironmentVariableA(LPCSTR name, LPSTR buf, uint32_t cap) {
    (void)name;
    if (cap) buf[0] = 0;
    return 0;
}
BOOL DeleteFileA(LPCSTR path) { (void)path; return 1; }
BOOL RemoveDirectoryA(LPCSTR path) { (void)path; return 1; }
BOOL CreateDirectoryA(LPCSTR path, void *sa) { (void)path; (void)sa; return 1; }
HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, void *sa,
                   DWORD disp, DWORD flags, HANDLE tmpl) {
    (void)path; (void)access; (void)share; (void)sa; (void)disp; (void)flags;
    (void)tmpl;
    return (HANDLE)1;
}
BOOL WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *wrote, void *ov) {
    (void)h; (void)buf; (void)ov;
    if (wrote) *wrote = len;
    return 1;
}
BOOL CloseHandle(HANDLE h) { (void)h; return 1; }
BOOL CreateProcessA(LPCSTR app, LPSTR cmd, void *pa, void *ta, BOOL inh,
                    DWORD flags, void *env, LPCSTR dir, STARTUPINFOA *si,
                    PROCESS_INFORMATION *pi) {
    (void)app; (void)cmd; (void)pa; (void)ta; (void)inh; (void)flags;
    (void)env; (void)dir; (void)si; (void)pi;
    return 1;
}
LONG RegCreateKeyExA(HKEY key, LPCSTR sub, DWORD res, LPSTR cls, DWORD opt,
                     DWORD access, void *sa, HKEY *out, DWORD *disp) {
    (void)key; (void)sub; (void)res; (void)cls; (void)opt; (void)access;
    (void)sa; (void)disp;
    if (out) *out = (HKEY)1;
    return 0;
}
LONG RegSetValueExA(HKEY key, LPCSTR name, DWORD res, DWORD type,
                    const BYTE *data, DWORD len) {
    (void)key; (void)name; (void)res; (void)type; (void)data; (void)len;
    return 0;
}
LONG RegCloseKey(HKEY key) { (void)key; return 0; }
LONG RegDeleteKeyA(HKEY key, LPCSTR sub) { (void)key; (void)sub; return 0; }
int MessageBoxA(HWND w, LPCSTR text, LPCSTR cap, UINT type) {
    (void)w; (void)type;
    printf("[MessageBox] %s: %s\n", cap ? cap : "", text ? text : "");
    return IDYES;
}
uint32_t GetLastError(void) { return 0; }
BOOL OpenClipboard(HWND w) { (void)w; return 0; }
HANDLE GetClipboardData(UINT fmt) { (void)fmt; return NULL; }
BOOL CloseClipboard(void) { return 1; }
void *GlobalLock(HANDLE h) { (void)h; return NULL; }
BOOL GlobalUnlock(HANDLE h) { (void)h; return 1; }
UINT_PTR SetTimer(HWND w, UINT_PTR id, UINT elapse, void *fn) {
    (void)w; (void)elapse; (void)fn; return id ? id : 1;
}
BOOL KillTimer(HWND w, UINT_PTR id) { (void)w; (void)id; return 1; }
void ExitProcess(UINT code) { (void)code; }
HINSTANCE GetModuleHandleA(LPCSTR name) { (void)name; return (HINSTANCE)1; }
LPSTR GetCommandLineA(void) { return (LPSTR)""; }
int MultiByteToWideChar(UINT cp, DWORD flags, LPCSTR src, int srclen,
                        LPWSTR dst, int dstlen) {
    (void)cp; (void)flags; (void)src; (void)srclen; (void)dst; (void)dstlen;
    return 0;
}
BOOL CoInitialize(void *p) { (void)p; return 0; }
void CoUninitialize(void) {}
int CoCreateInstance(const CLSID *c, void *outer, DWORD ctx, const IID *i,
                     void **out) {
    (void)c; (void)outer; (void)ctx; (void)i;
    if (out) *out = NULL;
    return -1;
}
HINSTANCE ShellExecuteA(HWND w, LPCSTR op, LPCSTR file, LPCSTR params,
                        LPCSTR dir, int show) {
    (void)w; (void)op; (void)file; (void)params; (void)dir; (void)show;
    return (HINSTANCE)1;
}
