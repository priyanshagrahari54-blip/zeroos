/* zbrowser_all.c — ZeroBrowser ALL-IN-ONE (Windows 7 32/64, CRT-less).
 *
 * User demand: "alag alag engine nhi rhega dono ko ek me hi combine kro ...
 * kahli ek rhega" — ONE browser, ONE icon, BOTH engines inside:
 *
 *   FULL INTERNET  = the real-engine flow (zbx.c): Supermium (real
 *                    Chromium 150, Win7) / Firefox ESR 115 — download,
 *                    SHA-256 verify, install, ZeroBrowser customization,
 *                    Netflix DRM from Google's own CDM, launch.
 *   LITE MODE      = our own engine (zwbrowser_win.c): instant, light,
 *                    private browsing — runs in the SAME exe.
 *
 * CLI (compatible with the old exes):
 *   ZeroBrowser.exe /status            honest engine status box
 *   ZeroBrowser.exe /silent /chrome    no-UI install+launch real engine
 *   ZeroBrowser.exe /lite              open Lite Mode directly
 *   ZeroBrowser.exe --uninstall        remove the installed browser
 *   (no args)                          all-in-one launcher window
 *
 * Built by tools/build_win32.sh as THE ZeroBrowser32/64.exe — there is
 * no separate ZeroBrowserX.exe any more: everything is in this one exe.
 */
#ifndef ZB_ALL_INFO_ONLY /* harness: pure info-text tests only */
#define WinMain zbx_WinMain
#define g_dl g_zbx_dl /* zbx.c's download list vs the browser's */
#include "zbx.c"
#undef g_dl
#undef WinMain
#define WinMain zwb_WinMain
#include "zwbrowser_win.c"
#undef WinMain
#endif

/* Honest launcher facts (pure function - unit tested in the harness).
 * Numbers are MEASURED (tools/zwbrowser_bench.c) on the same engine
 * code the shipped exe uses. */
static const char *zb_allinone_info(void) {
    return
        "EK HI BROWSER - dono engines andar!\n"
        "  1. FULL INTERNET: asli Chromium 150 (Supermium) ya Firefox ESR 115 -\n"
        "     YouTube, WhatsApp Web, Netflix DRM, sab kuch. Download SHA-256\n"
        "     verified, ZeroBrowser customization ke saath.\n"
        "  2. LITE MODE: apna engine - turant khulta hai, halka, private.\n"
        "\n"
        "RAM (measured, same code): Lite engine ~12 MB static structures +\n"
        "  ~22 MB for a real 218 KB page = lagbhag 35 MB total. Real Chrome/\n"
        "  Firefox engines typically use much more (sau MB ke aas-paas -\n"
        "  Task Manager me khud dekh lo).\n"
        "1080p60 video: FULL engine = haan, YouTube/Netflix 1080p60 smooth\n"
        "  (asli engines). LITE engine = H.264 MP4 video Windows ke apne\n"
        "  decoders se chalta hai (1080p theek; hardware accel ho to aur\n"
        "  smooth). VP8/WebM software decode = ~26 fps at 1080p (measured,\n"
        "  keyframe worst-case; video frames usse sasti hoti hain).\n";
}

#ifndef ZB_ALL_INFO_ONLY
#define ZB_IDC_FULL 201
#define ZB_IDC_LITE 202
#define ZB_IDC_INFO 203
#define ZB_IDC_CLOSE 204

static HWND g_all_info;

static LRESULT CALLBACK zb_all_wndproc(HWND hwnd, UINT msg, WPARAM wp,
                                       LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        CreateWindowA("STATIC",
                      "ZeroBrowser - EK HI BROWSER, SAB KUCH!",
                      WS_CHILD | WS_VISIBLE, 16, 12, 460, 26, hwnd,
                      (HMENU)NULL, NULL, NULL);
        CreateWindowA("STATIC",
                      "Dono engines isi ek exe me hain. Koi alag browser "
                      "nahi, koi purana nahi.",
                      WS_CHILD | WS_VISIBLE, 16, 40, 460, 22, hwnd,
                      (HMENU)NULL, NULL, NULL);
        CreateWindowA("BUTTON",
                      "FULL INTERNET - asli Chrome engine (SAB KARO)",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 16, 68, 300, 36,
                      hwnd, (HMENU)ZB_IDC_FULL, NULL, NULL);
        CreateWindowA("BUTTON", "LITE MODE - apna engine (turant)",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 324, 68, 156, 36,
                      hwnd, (HMENU)ZB_IDC_LITE, NULL, NULL);
        g_all_info = CreateWindowA("STATIC", zb_allinone_info(),
                                   WS_CHILD | WS_VISIBLE, 16, 116, 464, 180,
                                   hwnd, (HMENU)ZB_IDC_INFO, NULL, NULL);
        CreateWindowA("BUTTON", "Band karo",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 400, 306, 80, 30,
                      hwnd, (HMENU)ZB_IDC_CLOSE, NULL, NULL);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == ZB_IDC_FULL) {
            zbx_show_wizard(); /* real-engine setup wizard (blocks) */
            return 0;
        }
        if (LOWORD(wp) == ZB_IDC_LITE) {
            zwb_WinMain(GetModuleHandleA(NULL), NULL, "", SW_SHOW);
            return 0; /* back to the launcher when Lite Mode closes */
        }
        if (LOWORD(wp) == ZB_IDC_CLOSE) {
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static int zb_all_launcher(void) {
    WNDCLASSA wc;
    HWND hwnd;
    MSG msg;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = zb_all_wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = "ZeroBrowserAllWnd";
    RegisterClassA(&wc);
    hwnd = CreateWindowA("ZeroBrowserAllWnd", "ZeroBrowser",
                         WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
                             WS_MINIMIZEBOX,
                         CW_USEDEFAULT, CW_USEDEFAULT, 500, 380, NULL, NULL,
                         NULL, NULL);
    if (!hwnd)
        return 1;
    ShowWindow(hwnd, SW_SHOW);
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmdline, int show) {
    /* CLI modes (same interface as the old separate exes) */
    if (cmdline &&
        (strstr(cmdline, "/status") || strstr(cmdline, "/silent") ||
         strstr(cmdline, "/customize-only")))
        return zbx_WinMain(hi, hp, cmdline, show);
    if (cmdline && (strstr(cmdline, "/lite") || strstr(cmdline, "--uninstall")))
        return zwb_WinMain(hi, hp, cmdline, show);
    zbx_log("ZeroBrowser all-in-one starting");
    return zb_all_launcher();
}
#endif /* ZB_ALL_INFO_ONLY */
