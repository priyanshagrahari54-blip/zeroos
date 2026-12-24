/* zwbwidevine.h — load Google's Widevine CDM DLL from the user's Chrome
 * install (win32).  See zwbwidevine.c for details. */
#ifndef ZWBWIDEVINE_H
#define ZWBWIDEVINE_H

/* Search Chrome install dirs + LoadLibrary the CDM.  Returns 1 when the
 * DLL was found and loaded (navigator.requestMediaKeySystemAccess then
 * advertises com.widevine.alpha), 0 when Chrome/CDM is not present. */
int zwb_widevine_init(void);

/* 1 when the CDM DLL is loaded in this process. */
int zwb_widevine_available(void);

/* Full path of the loaded DLL ("" when none). */
const char *zwb_widevine_path(void);

void zwb_widevine_shutdown(void);

#endif
