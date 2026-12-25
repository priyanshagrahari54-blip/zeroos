#ifndef ZEROOS_WIN10_DRV_API_H
#define ZEROOS_WIN10_DRV_API_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * ZeroOS Standalone Windows 10 Driver-Only Pack API
 *
 * Strictly drivers ONLY: zero OS kernel, zero VMM, zero scheduler,
 * zero userspace desktop/GUI. Wraps all 63 pure C11 freestanding
 * ZeroOS hardware/protocol driver cores behind a clean Win10-portable
 * catalog and verification contract.
 *
 * IMPORTANT (Honest Engineering Boundary):
 *   - This pack compiles cleanly with C11 host/MinGW toolchains into
 *     libzwin10_drivers.a + exerciser + benchmark binaries.
 *   - It is NOT a WHQL-signed Windows 10 kernel-mode (.sys) WDF binary;
 *     building signed .sys files requires MSVC + Windows Driver Kit (WDK)
 *     + EV code-signing certificate / Microsoft HLK submission.
 */

#define ZWIN10_DRV_PACK_VERSION  "1.1.0-g560-drvonly-x86-x64"
#define ZWIN10_DRV_TOTAL_CORES   63U

#if defined(_M_IX86) || defined(__i386__)
#define ZWIN10_DRV_ARCH_TAG      "x86-32 (NTx86.10.0)"
#define ZWIN10_DRV_IS_32BIT      1
#elif defined(_M_X64) || defined(__x86_64__)
#define ZWIN10_DRV_ARCH_TAG      "x64-64 (NTamd64.10.0)"
#define ZWIN10_DRV_IS_32BIT      0
#else
#define ZWIN10_DRV_ARCH_TAG      "portable-c11"
#define ZWIN10_DRV_IS_32BIT      0
#endif

_Static_assert(sizeof(uint32_t) == 4U, "uint32_t must be 4 bytes on x86/x64");
_Static_assert(sizeof(uint64_t) == 8U, "uint64_t must be 8 bytes on x86/x64");

enum zwin10_drv_domain {
    ZWIN10_DOM_GRAPHICS = 0,
    ZWIN10_DOM_VIDEO,
    ZWIN10_DOM_AUDIO,
    ZWIN10_DOM_STORAGE,
    ZWIN10_DOM_NETWORK,
    ZWIN10_DOM_WIFI,
    ZWIN10_DOM_USB,
    ZWIN10_DOM_BLUETOOTH,
    ZWIN10_DOM_INPUT,
    ZWIN10_DOM_POWER_EC,
    ZWIN10_DOM_CORE_BUS,
    ZWIN10_DOM_SECURITY_D5,
    ZWIN10_DOM_PERF_MEM,
    ZWIN10_DOM_DIAGNOSTIC,
    ZWIN10_DOM_COUNT
};

struct zwin10_drv_info {
    uint8_t index;           /* 1..63 */
    uint8_t domain;          /* enum zwin10_drv_domain */
    uint8_t win10_ready;     /* 1 = pure C11 driver core compiles standalone */
    uint8_t needs_hal_shim;  /* 1 = uses win10_hal_shim hooks (net_nic/net_stack) */
    const char *name;        /* driver core stem (matches kernel/<name>.c) */
    const char *hwid;        /* Lenovo G560 / generic Win10 HWID or "GENERIC" */
    const char *win10_role;  /* Equivalent Windows 10 driver stack layer */
};

struct zwin10_drv_check_report {
    uint32_t total;
    uint32_t passed;
    uint32_t failed;
    uint64_t pass_mask_lo;   /* bits 0..62 map to drivers 1..63 */
};

/* Provided by zwin10_hal_shim.c */
uint32_t zwin10_hal_log_count(void);
void     zwin10_hal_reset_stats(void);

#ifdef __cplusplus
}
#endif

#endif /* ZEROOS_WIN10_DRV_API_H */
