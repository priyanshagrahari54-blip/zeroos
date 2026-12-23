#ifndef ZWB_STUB_SHELLAPI_H
#define ZWB_STUB_SHELLAPI_H
#include "windows.h"
#define SW_SHOWNORMAL 1
HINSTANCE ShellExecuteA(HWND w, LPCSTR op, LPCSTR file, LPCSTR params,
                        LPCSTR dir, int show);
#endif
