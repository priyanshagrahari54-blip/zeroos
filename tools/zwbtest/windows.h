/* Minimal Win32 stub for the Linux regression test of zwbrowser_win.c
 * (tools/zwbrowser_test.c compiles the real browser source with
 * ZWB_TEST_SIM against these headers). */
#ifndef ZWB_STUB_WINDOWS_H
#define ZWB_STUB_WINDOWS_H
#include <stdint.h>
#include <stddef.h>
typedef void *HWND, *HINSTANCE, *HDC, *HANDLE, *HKEY, *HBRUSH, *HCURSOR, *HMENU;
typedef void *LPVOID, *HICON;
typedef char *LPSTR, *LPWSTR, *LPTSTR;
typedef const char *LPCSTR, *LPCWSTR;
typedef unsigned int UINT, DWORD, ULONG, UINT_PTR;
typedef int BOOL, INT;
typedef long LONG, LRESULT, LPARAM;
typedef unsigned long WPARAM, DWORD_PTR;
typedef unsigned short WORD, WCHAR;
typedef unsigned char BYTE, *LPBYTE;
#define LOWORD(l) ((WORD)((uint32_t)(l) & 0xffffu))
#define HIWORD(l) ((WORD)(((uint32_t)(l) >> 16) & 0xffffu))
typedef struct { int32_t x, y, w, h; } RECT, zd_rect;
typedef struct { LONG left, top, right, bottom; } RECTSTUB;
#define WINAPI
#define CALLBACK
#define MAX_PATH 260
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define WM_PAINT 15
#define WM_SIZE 5
#define WM_DESTROY 2
#define WM_QUIT 18
#define WM_MOUSEWHEEL 522
#define WM_MOUSEMOVE 512
#define WM_LBUTTONDOWN 513
#define WM_MBUTTONDOWN 520
#define WM_KEYDOWN 256
#define WM_CHAR 258
#define WM_TIMER 275
#define CF_TEXT 1
#define VK_OEM_PLUS 0xBB
#define VK_OEM_MINUS 0xBD
#define VK_ADD 0x6B
#define VK_SUBTRACT 0x6D
#define VK_BACK 8
#define VK_RETURN 13
#define VK_ESCAPE 27
#define VK_TAB 9
#define VK_UP 38
#define VK_DOWN 40
#define VK_PRIOR 33
#define VK_NEXT 34
#define VK_HOME 36
#define VK_END 35
#define VK_LEFT 37
#define VK_RIGHT 39
#define VK_F5 116
#define VK_CONTROL 17
#define VK_MENU 18
#define CS_VREDRAW 1
#define WS_OVERLAPPEDWINDOW 0x00CF0000
#define WS_VISIBLE 0x10000000
#define CW_USEDEFAULT 0x80000000
#define COLOR_WINDOW 5
#define IDC_ARROW ((HCURSOR)1)
#define DIB_RGB_COLORS 0
#define BI_RGB 0
#define SRCCOPY 0x00CC0020
#define MB_OK 0
#define MB_YESNO 4
#define MB_ICONERROR 0x10
#define MB_ICONQUESTION 0x20
#define MB_ICONINFORMATION 0x40
#define IDYES 6
#define KEY_ALL_ACCESS 0xF003F
#define ERROR_SUCCESS 0
#define GENERIC_WRITE 0x40000000
#define CREATE_ALWAYS 2
#define FILE_ATTRIBUTE_NORMAL 0x80
#define REG_SZ 1
#define REG_DWORD 4
#define HKEY_CURRENT_USER ((HKEY)(intptr_t)1)
#define PM_REMOVE 1
#define TRUE 1
#define FALSE 0
typedef struct { int dummy; } MSG;
typedef struct { int dummy; } WNDCLASSA;
typedef struct {
    int dummy;
} PAINTSTRUCT;
typedef struct {
    uint32_t biSize;
    int32_t biWidth;
    int32_t biHeight;
    uint16_t biPlanes;
    uint16_t biBitCount;
    uint32_t biCompression;
    uint32_t biSizeImage;
    int32_t biXPelsPerMeter;
    int32_t biYPelsPerMeter;
    uint32_t biClrUsed;
    uint32_t biClrImportant;
} BITMAPINFOHEADER;
typedef struct {
    BITMAPINFOHEADER bmiHeader;
    uint32_t bmiColors[1];
} BITMAPINFO;
typedef struct {
    int dummy;
} STARTUPINFOA;
typedef struct {
    HANDLE hProcess, hThread;
    int dummy;
} PROCESS_INFORMATION;
typedef struct {
    uint32_t Data1;
    uint16_t Data2, Data3;
    uint8_t Data4[8];
} GUID, IID, CLSID;
extern const GUID CLSID_ShellLink, IID_IShellLinkA, IID_IPersistFile;
#define SUCCEEDED(x) ((x) >= 0)
#define FAILED(x) ((x) < 0)
#define ERROR_SUCCESS 0
/* functions used by the browser source (implemented in winstub.c) */
int RegisterClassA(const WNDCLASSA *wc);
HWND CreateWindowA(const char *cls, const char *title, uint32_t style,
                   int x, int y, int w, int h, HWND parent, HMENU menu,
                   HINSTANCE inst, void *param);
BOOL GetMessageA(MSG *m, HWND w, UINT a, UINT b);
BOOL PeekMessageA(MSG *m, HWND w, UINT a, UINT b, UINT f);
BOOL TranslateMessage(const MSG *m);
LRESULT DispatchMessageA(const MSG *m);
void PostQuitMessage(int code);
LRESULT DefWindowProcA(HWND w, UINT m, WPARAM wp, LPARAM lp);
HDC BeginPaint(HWND w, PAINTSTRUCT *ps);
BOOL EndPaint(HWND w, const PAINTSTRUCT *ps);
int StretchDIBits(HDC dc, int xd, int yd, int dw, int dh, int xs, int ys,
                  int ws, int hs, const void *bits, const BITMAPINFO *bi,
                  UINT usage, DWORD rop);
BOOL InvalidateRect(HWND w, const void *r, BOOL erase);
HWND GetActiveWindow(void);
short GetKeyState(int key);
HCURSOR LoadCursor(HINSTANCE inst, LPCSTR name);
uint64_t GetTickCount64(void);
uint32_t GetEnvironmentVariableA(LPCSTR name, LPSTR buf, uint32_t cap);
BOOL DeleteFileA(LPCSTR path);
BOOL RemoveDirectoryA(LPCSTR path);
BOOL CreateDirectoryA(LPCSTR path, void *sa);
HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, void *sa,
                   DWORD disp, DWORD flags, HANDLE tmpl);
BOOL WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *wrote, void *ov);
BOOL CloseHandle(HANDLE h);
BOOL CreateProcessA(LPCSTR app, LPSTR cmd, void *pa, void *ta, BOOL inh,
                    DWORD flags, void *env, LPCSTR dir, STARTUPINFOA *si,
                    PROCESS_INFORMATION *pi);
LONG RegCreateKeyExA(HKEY key, LPCSTR sub, DWORD res, LPSTR cls, DWORD opt,
                     DWORD access, void *sa, HKEY *out, DWORD *disp);
LONG RegSetValueExA(HKEY key, LPCSTR name, DWORD res, DWORD type,
                    const BYTE *data, DWORD len);
LONG RegCloseKey(HKEY key);
LONG RegDeleteKeyA(HKEY key, LPCSTR sub);
int MessageBoxA(HWND w, LPCSTR text, LPCSTR cap, UINT type);
uint32_t GetLastError(void);
BOOL OpenClipboard(HWND w);
HANDLE GetClipboardData(UINT fmt);
BOOL CloseClipboard(void);
void *GlobalLock(HANDLE h);
BOOL GlobalUnlock(HANDLE h);
UINT_PTR SetTimer(HWND w, UINT_PTR id, UINT elapse, void *fn);
BOOL KillTimer(HWND w, UINT_PTR id);
void ExitProcess(UINT code);
HINSTANCE GetModuleHandleA(LPCSTR name);
LPSTR GetCommandLineA(void);
int MultiByteToWideChar(UINT cp, DWORD flags, LPCSTR src, int srclen,
                        LPWSTR dst, int dstlen);
BOOL CoInitialize(void *p);
void CoUninitialize(void);
int CoCreateInstance(const CLSID *c, void *outer, DWORD ctx, const IID *i,
                     void **out);
#endif
