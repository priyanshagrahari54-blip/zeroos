#ifndef ZEROOS_ZDRV_UNIFIED_SELFTEST_H
#define ZEROOS_ZDRV_UNIFIED_SELFTEST_H

#include "types.h"

/* ============================================================================
 * ZeroOS 59th Core — Unified End-to-End Driver Stack Self-Test
 *
 * Pure integer, zero-heap, zero-FP/SIMD (-mgeneral-regs-only, -nostdinc).
 * Cross-exercises Stage D1, D2, D3, D5, zwin_parity_core (57th), and
 * zd5_open_stack_core (58th) together as a single deterministic boot/CI gate.
 * ============================================================================ */

#define ZUST_BIT_D1_DISPLAY_AUDIO_TP  (1U << 0)
#define ZUST_BIT_D2_WPA_USB_POWER     (1U << 1)
#define ZUST_BIT_D3_FS_H264_ZRAM      (1U << 2)
#define ZUST_BIT_D5_NO_SPOOF_GATE     (1U << 3)
#define ZUST_BIT_WIN_PARITY_57        (1U << 4)
#define ZUST_BIT_D5_OPEN_STACK_58     (1U << 5)
#define ZUST_BIT_NEXTGEN_60           (1U << 6)
#define ZUST_BIT_OPEN_D5_SCRATCH_61   (1U << 7)
#define ZUST_BIT_TURBO_62             (1U << 8)
#define ZUST_BIT_MATURE_63            (1U << 9)
#define ZUST_ALL_BITS                 0x3FFU
#define ZUST_TOTAL_SUITES             10U

struct zust_report {
    uint32_t pass_mask;
    uint32_t fail_mask;
    uint8_t  passed;
    uint8_t  total;
    uint8_t  all_ok;
    uint8_t  reserved;
};

/* Runs all 6 cross-core integration suites; returns 0 iff all_ok == 1. */
int zdrv_unified_run_all(struct zust_report *out);

#endif /* ZEROOS_ZDRV_UNIFIED_SELFTEST_H */
