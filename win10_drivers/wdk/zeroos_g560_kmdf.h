#ifndef ZEROOS_G560_KMDF_H
#define ZEROOS_G560_KMDF_H

/*
 * Shared IOCTL contract between ZeroOS KMDF kernel driver (zeroos_g560_kmdf.sys)
 * and user-mode probe (zwin10_ioctl_probe.exe) on Windows 10 x86 (32-bit) & x64.
 */

#ifdef _KERNEL_MODE
#include <ntddk.h>
#else
#include <windows.h>
#include <winioctl.h>
#endif
#include <stdint.h>

#define ZEROOS_G560_DEVICE_NAME   L"\\Device\\ZeroOSG560"
#define ZEROOS_G560_SYMLINK_NAME  L"\\DosDevices\\ZeroOSG560"
#define ZEROOS_G560_USER_PATH     L"\\\\.\\ZeroOSG560"

#define ZEROOS_G560_IOCTL_BASE    0x800U
#define IOCTL_ZEROOS_G560_QUERY_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, ZEROOS_G560_IOCTL_BASE + 0U, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_ZEROOS_G560_RUN_SELFTEST \
    CTL_CODE(FILE_DEVICE_UNKNOWN, ZEROOS_G560_IOCTL_BASE + 1U, METHOD_BUFFERED, FILE_READ_DATA)

#define ZEROOS_G560_STATUS_MAGIC  0x5A313044U /* "Z10D" */

struct zeroos_g560_kmdf_status {
    uint32_t magic;            /* ZEROOS_G560_STATUS_MAGIC */
    uint32_t struct_size;      /* sizeof(struct zeroos_g560_kmdf_status) */
    uint32_t arch_bits;        /* 32 (Win10 x86) or 64 (Win10 x64) */
    uint32_t core_count;       /* 63 */
    uint32_t selftest_passed;  /* 10 when all suites pass */
    uint32_t selftest_total;   /* 10 */
    uint32_t selftest_mask;    /* 0x3FF when all 10/10 pass */
    uint32_t ioctl_calls;      /* Running count handled in Ring 0 */
    uint32_t ec_write_allowed; /* Always 0 (read-only EC0 safety lock) */
    uint32_t last_rc;          /* 0 = healthy */
};

#endif /* ZEROOS_G560_KMDF_H */
