/*
 * Tiny Windows 10 User-Mode Probe for ZeroOS KMDF Kernel Driver (.sys)
 * Queries \\.\ZeroOSG560 via IOCTL_ZEROOS_G560_RUN_SELFTEST and prints live
 * Ring-0 10/10 gate status, arch (32-bit x86 / 64-bit x64), and safety flags.
 *
 * Build on Windows 10:
 *   gcc -O2 -Wall -Wextra -I. zwin10_ioctl_probe.c -o zwin10_ioctl_probe.exe
 *   (or cl /O2 zwin10_ioctl_probe.c)
 */

#include <stdio.h>
#include <windows.h>
#include "zeroos_g560_kmdf.h"

int main(void)
{
    HANDLE h = CreateFileW(
        ZEROOS_G560_USER_PATH,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "ERROR: Could not open %ls (Win32 err=%lu).\n",
                ZEROOS_G560_USER_PATH, (unsigned long)GetLastError());
        fprintf(stderr, "       Install zeroos_g560_kmdf.sys first (see wdk\\install_testmode_win10.bat).\n");
        return 1;
    }

    struct zeroos_g560_kmdf_status st;
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(
        h,
        IOCTL_ZEROOS_G560_RUN_SELFTEST,
        NULL, 0,
        &st, (DWORD)sizeof(st),
        &bytes,
        NULL);
    CloseHandle(h);

    if (!ok || bytes < sizeof(st) || st.magic != ZEROOS_G560_STATUS_MAGIC) {
        fprintf(stderr, "ERROR: DeviceIoControl failed (err=%lu, bytes=%lu).\n",
                (unsigned long)GetLastError(), (unsigned long)bytes);
        return 2;
    }

    printf("=== ZeroOS G560 KMDF Ring-0 Live Status (Windows 10) ===\n");
    printf("  Architecture     : %u-bit (%s)\n", st.arch_bits, st.arch_bits == 32U ? "NTx86" : "NTamd64");
    printf("  Driver Core Pack : %u cores\n", st.core_count);
    printf("  Ring-0 Selftest  : %u / %u %s (mask=0x%03x, rc=%u)\n",
           st.selftest_passed, st.selftest_total,
           (st.selftest_passed == st.selftest_total && st.selftest_mask == 0x3FFU) ? "PASS" : "FAIL",
           st.selftest_mask, st.last_rc);
    printf("  EC0 Write Lock   : %u (0 = SAFE READ-ONLY)\n", st.ec_write_allowed);
    printf("  IOCTL Calls      : %u\n", st.ioctl_calls);
    return (st.selftest_passed == st.selftest_total) ? 0 : 3;
}
