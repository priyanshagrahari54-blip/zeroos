#ifndef ZEROOS_PAT_WC_H
#define ZEROOS_PAT_WC_H

#include "types.h"

/*
 * x86-64 IA32_PAT (MSR 0x277) Write-Combining helper (pure integer/header-only).
 *
 * Uses the standard WB/WT/UC-/UC/WC layout so existing UC MMIO mappings
 * (PCD=1, PWT=0, PAT=0 -> PA3) keep exact uncached semantics while dedicated
 * framebuffer / GPU aperture mappings can select Write-Combining (PA4 = 0x01)
 * without altering any control-register mapping.
 *
 * NOTE: Wiring PA4/VMM_PAT into kernel/vmm.c must explicitly preserve
 * VMM_CACHE_DISABLE enforcement for register MMIO windows and issue `sfence`
 * when flushing WC buffers.
 */

#define ZEROOS_IA32_PAT_MSR           0x00000277U
#define ZEROOS_IA32_MISC_ENABLE_MSR   0x000001A0U
#define ZEROOS_IA32_PERF_CTL_MSR      0x00000199U
#define ZEROOS_IA32_PERF_STATUS_MSR   0x00000198U
#define ZEROOS_IA32_ENERGY_PERF_BIAS  0x000001B0U
#define ZEROOS_IA32_POWER_CTL_MSR     0x000001FCU
#define ZEROOS_IA32_THERM_STATUS_MSR  0x0000019CU
#define ZEROOS_IA32_TEMP_TARGET_MSR   0x000001A2U

/* IA32_PAT memory type encodings (SDM Vol. 3A, Table 11-10). */
#define ZEROOS_PAT_TYPE_UC       0x00U /* Strong Uncacheable */
#define ZEROOS_PAT_TYPE_WC       0x01U /* Write Combining */
#define ZEROOS_PAT_TYPE_WT       0x04U /* Write Through */
#define ZEROOS_PAT_TYPE_WP       0x05U /* Write Protected */
#define ZEROOS_PAT_TYPE_WB       0x06U /* Write Back */
#define ZEROOS_PAT_TYPE_UC_MINUS 0x07U /* Uncached (MTRR overridable) */

/* 4 KiB PTE PAT bit (bit 7). */
#define ZEROOS_VMM_PTE_PAT       (1ULL << 7)
/* 2 MiB PDE PAT bit (bit 12). */
#define ZEROOS_VMM_PDE_PAT_2M    (1ULL << 12)

/* IA32_POWER_CTL (0x1FC) bit 0: BD PROCHOT enable (bit 1 is C1E enable; read-only diagnostic by default). */
#define ZEROOS_POWER_CTL_BD_PROCHOT (1ULL << 0)

/* Standard 8-slot PAT encoding with WC at slot 4 (PAT=1, PCD=0, PWT=0). */
#define ZEROOS_PAT_WC_SLOT 4U

static inline uint64_t pat_encode_entry(uint32_t slot, uint8_t mem_type) {
    return ((uint64_t)(mem_type & 0x07U)) << ((slot & 7U) * 8U);
}

static inline uint8_t pat_decode_entry(uint64_t pat_msr, uint32_t slot) {
    return (uint8_t)((pat_msr >> ((slot & 7U) * 8U)) & 0xFFU);
}

/*
 * Build a validated IA32_PAT MSR value preserving slots 0..3 as standard
 * WB/WT/UC-/UC and setting slot 4 to WC (0x01). Upper slots mirror WB/WT/UC-/UC
 * for predictable behavior across Arrandale/Ironlake and QEMU.
 */
static inline uint64_t pat_build_wc_msr(uint64_t existing_msr) {
    /* Replace only slot 4 with WC, preserving valid firmware defaults unless
     * the incoming value is zero (uninitialized host-test case). */
    uint64_t base = existing_msr;
    if (base == 0ULL) {
        base = pat_encode_entry(0U, ZEROOS_PAT_TYPE_WB) |
               pat_encode_entry(1U, ZEROOS_PAT_TYPE_WT) |
               pat_encode_entry(2U, ZEROOS_PAT_TYPE_UC_MINUS) |
               pat_encode_entry(3U, ZEROOS_PAT_TYPE_UC) |
               pat_encode_entry(4U, ZEROOS_PAT_TYPE_WC) |
               pat_encode_entry(5U, ZEROOS_PAT_TYPE_WT) |
               pat_encode_entry(6U, ZEROOS_PAT_TYPE_UC_MINUS) |
               pat_encode_entry(7U, ZEROOS_PAT_TYPE_UC);
        return base;
    }
    uint64_t mask = 0xFFULL << (ZEROOS_PAT_WC_SLOT * 8U);
    return (base & ~mask) | pat_encode_entry(ZEROOS_PAT_WC_SLOT, ZEROOS_PAT_TYPE_WC);
}

static inline int pat_msr_has_wc_slot4(uint64_t pat_msr) {
    return pat_decode_entry(pat_msr, ZEROOS_PAT_WC_SLOT) == ZEROOS_PAT_TYPE_WC;
}

static inline uint64_t pat_wc_pte_flags_4k(uint64_t base_flags) {
    /* Clear PCD (bit 4) and PWT (bit 3), set PAT (bit 7) -> selects slot 4 (WC). */
    return (base_flags & ~((1ULL << 3) | (1ULL << 4))) | ZEROOS_VMM_PTE_PAT;
}

static inline uint64_t pat_wc_pde_flags_2m(uint64_t base_flags) {
    /* Clear PCD (bit 4) and PWT (bit 3), set 2 MiB PAT (bit 12) -> slot 4 (WC). */
    return (base_flags & ~((1ULL << 3) | (1ULL << 4))) | ZEROOS_VMM_PDE_PAT_2M;
}

/* Read-only BD PROCHOT diagnostic helper for IA32_POWER_CTL. */
static inline int power_ctl_bd_prochot_active(uint64_t power_ctl_msr) {
    return (power_ctl_msr & ZEROOS_POWER_CTL_BD_PROCHOT) != 0ULL;
}

/* Intel Nehalem/Arrandale/Westmere+ gate for read-only IA32_POWER_CTL (0x1FC). */
static inline int pat_cpu_supports_power_ctl_msr(int is_intel, uint32_t family,
                                                 uint32_t model) {
    return is_intel && family == 6U && model >= 0x1AU;
}

#endif
