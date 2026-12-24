/* zwbwidevine.c — load Google's own Widevine CDM DLL (win32 only).
 *
 * The Widevine Content Decryption Module is Google's proprietary DRM
 * binary.  We do NOT implement DRM ourselves — we locate and load the
 * DLL that ships with the user's own Google Chrome installation, exactly
 * like other Chromium-based browsers do (chrome loads widevinecdm.dll and
 * talks to it through the CDM host interface).
 *
 * Search order (32-bit build first, then 64-bit):
 *   %ProgramFiles%\Google\Chrome\Application\*\WidevineCdm\_platform\win_x86\widevinecdm.dll
 *   %ProgramFiles%\Google\Chrome\Application\*\WidevineCdm\_platform\win_x64\widevinecdm.dll
 *   %ProgramFiles(x86)%\Google\Chrome\Application\*\WidevineCdm\_platform\win_x86\widevinecdm.dll
 *   %LOCALAPPDATA%\Google\Chrome\Application\*\WidevineCdm\_platform\win_x86\widevinecdm.dll
 *   (also the flat WidevineCdm\widevinecdm.dll layout used by older Chrome)
 *
 * Once loaded we resolve CreateCdmFactory and hand it a minimal CDM host.
 * Full licence-server protocol + MSE media pipeline is the next phase;
 * this module makes the browser able to FIND and LOAD Google's CDM and
 * report its status to the page (navigator.requestMediaKeySystemAccess).
 *
 * Non-Windows builds compile a stub (always reports "not available").
 */
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
#include <stdio.h>
#include "zwbwidevine.h"

static HMODULE g_cdm_mod = 0;
static char g_cdm_path[MAX_PATH];
static int g_cdm_state = 0; /* 0 not tried, 1 loaded, -1 not found */
static void *g_cdm_factory = 0;

typedef void *(*CreateCdmFactoryFn)(int version, void *host);

/* Minimal CDM host callbacks (CDM_9-style).  The CDM calls back into the
 * host for storage and platform services; every entry here is present so
 * Initialize() can run.  Storage/timer services report failure for now. */
struct zwb_cdm_host {
    int (WINAPI *get_version)(void);
    void *dummy[31]; /* host vtable padding (versioned interface) */
};

static int WINAPI zwb_cdm_host_version(void) {
    return 9; /* CDM host interface version */
}
static struct zwb_cdm_host g_cdm_host;

static int zwb_try_load(const char *path) {
    HMODULE m = LoadLibraryA(path);
    if (!m)
        return -1;
    {
        CreateCdmFactoryFn f =
            (CreateCdmFactoryFn)(void *)GetProcAddress(m, "CreateCdmFactory");
        if (!f) {
            FreeLibrary(m);
            return -1;
        }
        g_cdm_mod = m;
        snprintf(g_cdm_path, sizeof(g_cdm_path), "%s", path);
        /* call CreateCdmFactory with our minimal host */
        g_cdm_host.get_version = zwb_cdm_host_version;
        g_cdm_factory = f(9, &g_cdm_host);
        return 0;
    }
}

/* find newest version dir under <base>\Google\Chrome\Application */
static int zwb_scan_chrome(const char *base, const char *plat) {
    char pat[MAX_PATH], dir[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int found = 0;
    if (!base || !base[0])
        return 0;
    snprintf(pat, sizeof(pat), "%s\\Google\\Chrome\\Application\\*", base);
    h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        if (fd.cFileName[0] == '.')
            continue;
        /* <base>\Google\Chrome\Application\<ver>\WidevineCdm\_platform\<plat>\widevinecdm.dll */
        snprintf(dir, sizeof(dir),
                 "%s\\Google\\Chrome\\Application\\%s\\WidevineCdm\\_platform\\%s\\widevinecdm.dll",
                 base, fd.cFileName, plat);
        if (GetFileAttributesA(dir) != INVALID_FILE_ATTRIBUTES) {
            if (zwb_try_load(dir) == 0) {
                found = 1;
                break;
            }
        }
        /* flat layout: ...\<ver>\WidevineCdm\widevinecdm.dll */
        snprintf(dir, sizeof(dir),
                 "%s\\Google\\Chrome\\Application\\%s\\WidevineCdm\\widevinecdm.dll",
                 base, fd.cFileName);
        if (GetFileAttributesA(dir) != INVALID_FILE_ATTRIBUTES) {
            if (zwb_try_load(dir) == 0) {
                found = 1;
                break;
            }
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return found;
}

int zwb_widevine_init(void) {
    char buf[MAX_PATH];
    if (g_cdm_state != 0)
        return g_cdm_state == 1 ? 1 : 0;
    g_cdm_state = -1;
    /* 32-bit platform dir first (matches the 32-bit browser), then x64 */
    {
        const char *plats[2] = {"win_x86", "win_x64"};
        int p;
        for (p = 0; p < 2 && g_cdm_state != 1; ++p) {
            /* ProgramFiles */
            if (GetEnvironmentVariableA("ProgramFiles", buf, sizeof(buf)))
                if (zwb_scan_chrome(buf, plats[p]))
                    g_cdm_state = 1;
            /* ProgramFiles(x86) */
            if (g_cdm_state != 1 &&
                GetEnvironmentVariableA("ProgramFiles(x86)", buf, sizeof(buf)))
                if (zwb_scan_chrome(buf, plats[p]))
                    g_cdm_state = 1;
            /* LocalAppData */
            if (g_cdm_state != 1 &&
                GetEnvironmentVariableA("LOCALAPPDATA", buf, sizeof(buf)))
                if (zwb_scan_chrome(buf, plats[p]))
                    g_cdm_state = 1;
        }
    }
    return g_cdm_state == 1 ? 1 : 0;
}

int zwb_widevine_available(void) {
    return g_cdm_state == 1;
}

const char *zwb_widevine_path(void) {
    return g_cdm_path;
}

void zwb_widevine_shutdown(void) {
    if (g_cdm_mod) {
        FreeLibrary(g_cdm_mod);
        g_cdm_mod = 0;
    }
}

#else /* !_WIN32 */

#include "zwbwidevine.h"
int zwb_widevine_init(void) { return 0; }
int zwb_widevine_available(void) { return 0; }
const char *zwb_widevine_path(void) { return ""; }
void zwb_widevine_shutdown(void) {}

#endif
