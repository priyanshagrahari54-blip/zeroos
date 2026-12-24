/* zwbrowser_setup.c — ZeroBrowserSetup: a single-file installer, the way
 * a normal Windows app installs.  Double-click it:
 *   1. copies ZeroBrowser.exe (embedded) to %LOCALAPPDATA%\ZeroBrowser
 *   2. drops a side-by-side manifest (Windows 7..11 compatibility)
 *   3. creates Desktop + Start Menu shortcuts (.lnk via IShellLink)
 *   4. registers in Programs and Features (HKCU Uninstall key)
 *   5. launches the browser
 * No repo, no DLLs, no admin rights needed.  Built CRT-less against
 * msvcrt.dll so it runs on Windows 7 (see zwbrowser_crtcompat.c).
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <stdio.h>
#include <string.h>
#include "zwbrowser_payload.h" /* generated: zwb_payload[], zwb_payload_len */
#include "zbx_payload.h"       /* generated: zbx_payload[], zbx_payload_len */

/* GUIDs normally provided by libuuid (which drags in the UCRT-era
 * startup object); defined here so the exe stays CRT-less. */
const GUID CLSID_ShellLink = {
    0x00021401, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
const GUID IID_IShellLinkA = {
    0x000214EE, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
const GUID IID_IPersistFile = {
    0x0000010b, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static const char g_manifest[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\r\n"
    " <assemblyIdentity version=\"0.2.1.0\" processorArchitecture=\"X86\""
    " name=\"ZeroOS.ZeroBrowser\" type=\"win32\"/>\r\n"
    " <description>ZeroBrowser - ZeroOS web browser</description>\r\n"
    " <trustInfo xmlns=\"urn:schemas-microsoft-com:asm.v3\"><security>\r\n"
    "  <requestedPrivileges><requestedExecutionLevel level=\"asInvoker\""
    " uiAccess=\"false\"/></requestedPrivileges></security></trustInfo>\r\n"
    " <compatibility xmlns=\"urn:schemas-microsoft-com:compatibility.v1\">\r\n"
    "  <application>\r\n"
    "   <supportedOS Id=\"{35138b9a-5d96-4fbd-8e2d-a2440225f93a}\"/>\r\n"
    "   <supportedOS Id=\"{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}\"/>\r\n"
    "   <supportedOS Id=\"{1f676c76-80e1-4239-95bb-83d0f6d0da78}\"/>\r\n"
    "   <supportedOS Id=\"{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}\"/>\r\n"
    "  </application></compatibility>\r\n"
    " <application xmlns=\"urn:schemas-microsoft-com:asm.v3\"><windowsSettings>\r\n"
    "  <dpiAware xmlns=\"http://schemas.microsoft.com/SMI/2005/WindowsSettings\">true</dpiAware>\r\n"
    " </windowsSettings></application>\r\n"
    "</assembly>\r\n";

static int write_file(const char *path, const void *data, DWORD len) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD wrote = 0;
    if (h == INVALID_HANDLE_VALUE)
        return -1;
    WriteFile(h, data, len, &wrote, NULL);
    CloseHandle(h);
    return wrote == len ? 0 : -1;
}

/* create a .lnk shortcut to target_path at lnk_path */
static int make_shortcut(const char *target_path, const char *lnk_path) {
    IShellLinkA *link = NULL;
    IPersistFile *file = NULL;
    WCHAR wlnk[MAX_PATH];
    int ok = -1;
    if (FAILED(CoInitialize(NULL)))
        return -1;
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL,
                                    CLSCTX_INPROC_SERVER, &IID_IShellLinkA,
                                    (void **)&link))) {
        link->lpVtbl->SetPath(link, target_path);
        link->lpVtbl->SetWorkingDirectory(link, NULL);
        link->lpVtbl->SetDescription(link, "ZeroBrowser - ZeroOS web browser");
        if (SUCCEEDED(link->lpVtbl->QueryInterface(link, &IID_IPersistFile,
                                                   (void **)&file))) {
            MultiByteToWideChar(CP_ACP, 0, lnk_path, -1, wlnk, MAX_PATH);
            if (SUCCEEDED(file->lpVtbl->Save(file, wlnk, TRUE)))
                ok = 0;
            file->lpVtbl->Release(file);
        }
        link->lpVtbl->Release(link);
    }
    CoUninitialize();
    return ok;
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmdline, int show) {
    char base[MAX_PATH], dir[MAX_PATH], path[MAX_PATH], lnk[MAX_PATH];
    char desk[MAX_PATH], startm[MAX_PATH];
    HKEY key;
    DWORD n;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    (void)hi; (void)hp; (void)cmdline; (void)show;

    if (MessageBoxA(NULL,
                    "ZeroBrowser X install karein?\n\n"
                    "- ZeroBrowser X (Real Engine Edition - asli Chrome/Firefox\n"
                    "  engine, Netflix DRM, sab kuch) install hoga\n"
                    "- ZeroBrowser Lite (apna engine) bhi saath aayega\n"
                    "- Desktop + Start Menu shortcut banega\n"
                    "- Turant khul jayega\n"
                    "- Koi admin rights nahi chahiye",
                    "ZeroBrowser X Setup", MB_YESNO | MB_ICONQUESTION) != IDYES)
        return 0;

    n = GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base));
    if (n == 0 || n >= sizeof(base)) {
        MessageBoxA(NULL, "LOCALAPPDATA nahi mila!", "ZeroBrowser Setup",
                    MB_OK | MB_ICONERROR);
        return 1;
    }
    snprintf(dir, sizeof(dir), "%s\\ZeroBrowser", base);
    CreateDirectoryA(dir, NULL);

    snprintf(path, sizeof(path), "%s\\ZeroBrowser.exe", dir);
    if (write_file(path, zwb_payload, zwb_payload_len) != 0) {
        MessageBoxA(NULL, "ZeroBrowser.exe likh nahi paya! Antivirus rok "
                          "raha hai?", "ZeroBrowser Setup", MB_OK | MB_ICONERROR);
        return 1;
    }
    snprintf(path, sizeof(path), "%s\\ZeroBrowser.exe.manifest", dir);
    write_file(path, g_manifest, (DWORD)strlen(g_manifest));

    /* ZeroBrowser X (Real Engine Edition) - MAIN browser */
    snprintf(path, sizeof(path), "%s\\ZeroBrowserX.exe", dir);
    if (write_file(path, zbx_payload, zbx_payload_len) != 0) {
        MessageBoxA(NULL, "ZeroBrowserX.exe likh nahi paya!", "ZeroBrowser X Setup",
                    MB_OK | MB_ICONERROR);
        return 1;
    }
    snprintf(path, sizeof(path), "%s\\ZeroBrowserX.exe.manifest", dir);
    write_file(path, g_manifest, (DWORD)strlen(g_manifest));

    /* shortcuts: ZeroBrowser X primary, ZeroBrowser Lite secondary */
    n = GetEnvironmentVariableA("USERPROFILE", desk, sizeof(desk));
    if (n) {
        snprintf(path, sizeof(path), "%s\\ZeroBrowserX.exe", dir);
        snprintf(lnk, sizeof(lnk), "%s\\Desktop\\ZeroBrowser X.lnk", desk);
        make_shortcut(path, lnk);
    }
    n = GetEnvironmentVariableA("APPDATA", startm, sizeof(startm));
    if (n) {
        snprintf(path, sizeof(path), "%s\\ZeroBrowserX.exe", dir);
        snprintf(lnk, sizeof(lnk),
                 "%s\\Microsoft\\Windows\\Start Menu\\Programs\\ZeroBrowser X.lnk",
                 startm);
        make_shortcut(path, lnk);
        snprintf(path, sizeof(path), "%s\\ZeroBrowser.exe", dir);
        snprintf(lnk, sizeof(lnk),
                 "%s\\Microsoft\\Windows\\Start Menu\\Programs\\ZeroBrowser Lite.lnk",
                 startm);
        make_shortcut(path, lnk);
    }

    /* Programs and Features entry (HKCU - no admin) */
    if (RegCreateKeyExA(HKEY_CURRENT_USER,
                        "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZeroBrowser",
                        0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL) ==
        ERROR_SUCCESS) {
        DWORD zero = 0;
        const char *nm = "ZeroBrowser X";
        const char *ver = "1.0.0";
        const char *pub = "ZeroOS project";
        snprintf(path, sizeof(path), "\"%s\\ZeroBrowser.exe\" --uninstall", dir);
        RegSetValueExA(key, "DisplayName", 0, REG_SZ, (const BYTE *)nm,
                       (DWORD)strlen(nm) + 1);
        RegSetValueExA(key, "DisplayVersion", 0, REG_SZ, (const BYTE *)ver,
                       (DWORD)strlen(ver) + 1);
        RegSetValueExA(key, "Publisher", 0, REG_SZ, (const BYTE *)pub,
                       (DWORD)strlen(pub) + 1);
        RegSetValueExA(key, "UninstallString", 0, REG_SZ, (const BYTE *)path,
                       (DWORD)strlen(path) + 1);
        RegSetValueExA(key, "NoModify", 0, REG_DWORD, (const BYTE *)&zero, 4);
        RegSetValueExA(key, "NoRepair", 0, REG_DWORD, (const BYTE *)&zero, 4);
        RegCloseKey(key);
    }

    /* launch the installed browser: ZeroBrowser X (main product) */
    snprintf(path, sizeof(path), "%s\\ZeroBrowserX.exe", dir);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (CreateProcessA(path, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }

    MessageBoxA(NULL,
                "ZeroBrowser X install ho gaya!\n\n"
                "Desktop par 'ZeroBrowser X' shortcut ban gaya hai.\n"
                "Ab usme 'SAB KARO' dabao - asli Chrome engine download,\n"
                "verify, install aur customize ho jayega (Netflix DRM ke saath).\n\n"
                "Hataana ho to: Control Panel > Programs > ZeroBrowser X",
                "ZeroBrowser X Setup", MB_OK | MB_ICONINFORMATION);
    return 0;
}
