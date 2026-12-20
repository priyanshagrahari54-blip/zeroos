/* ZEROOS CPU / ISA / RAS Policy (Section C).
 *
 * Closes the CPU / ISA / RAS gap: minimum x86-64 ISA baseline, detection of
 * optional ISA extensions before use, guarding AVX/AVX2 and other optional
 * instructions, XSAVE/XCR0 policy, FPU state across threads, SIMD state across
 * preemption, machine-check/error handling policy, corrected-error reporting,
 * unrecoverable CPU error behaviour, unsupported CPU topology assumptions,
 * invariant-TSC absence fallback and APIC timer behaviour across CPU power
 * states.
 * Freestanding, fixed capacity, no heap.
 * Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_CPUPOLICY_H
#define ZEROOS_DESKTOP_CPUPOLICY_H

#include <stdint.h>

#define ZD_CP_MAX_THREADS 8
#define ZD_CP_STATE_WORDS 4
#define ZD_CP_CORRECTED_THRESHOLD 8U
#define ZD_CP_MAX_CSTATE 3U

/* Optional feature bits. */
enum zd_cp_feature {
    ZD_CP_F_SSE2 = 1U << 0,
    ZD_CP_F_FXSR = 1U << 1,
    ZD_CP_F_CX16 = 1U << 2,
    ZD_CP_F_XSAVE = 1U << 3,
    ZD_CP_F_AVX = 1U << 4,
    ZD_CP_F_AVX2 = 1U << 5,
    ZD_CP_F_AVX512 = 1U << 6,
    ZD_CP_F_FMA = 1U << 7,
    ZD_CP_F_BMI = 1U << 8,
    ZD_CP_F_INVARIANT_TSC = 1U << 9,
    ZD_CP_F_X2APIC = 1U << 10,
    ZD_CP_F_APIC_TIMER = 1U << 11,
    ZD_CP_F_MCE = 1U << 12
};

/* Minimum x86-64 baseline for ZEROOS. */
#define ZD_CP_BASELINE (ZD_CP_F_SSE2 | ZD_CP_F_FXSR | ZD_CP_F_CX16)

/* XCR0 state-component bits. */
#define ZD_CP_XCR0_X87 1U
#define ZD_CP_XCR0_SSE 2U
#define ZD_CP_XCR0_AVX 4U
#define ZD_CP_XCR0_AVX512 0xE0U

struct zd_cp_fpu {
    uint64_t words[ZD_CP_STATE_WORDS];
    uint32_t marker;
    uint8_t in_use;
};

struct zd_cp {
    uint32_t supported;      /* detected hardware features */
    uint32_t enabled;        /* optional features software is allowed to use */
    uint32_t baseline_ok;
    uint32_t xcr0;
    uint32_t xsave_configured;
    struct zd_cp_fpu fpu[ZD_CP_MAX_THREADS];
    uint32_t fpu_current;
    uint32_t simd_preempt_saved;
    /* machine-check / RAS */
    uint32_t mca_enabled;
    uint32_t corrected_errors;
    uint32_t corrected_threshold;
    uint32_t corrected_escalated;
    uint32_t correctable_reporting;
    uint32_t unrecoverable;
    char unrecoverable_reason[32];
    /* topology */
    uint32_t packages;
    uint32_t cores_per_package;
    uint32_t threads_per_core;
    uint32_t logical_cpus;
    uint32_t topology_problem;
    /* TSC */
    uint32_t tsc_fallback;
    /* APIC timer */
    uint32_t apic_timer_mode; /* 0 none, 1 one-shot, 2 periodic */
    uint32_t apic_timer_hz;
    uint32_t cstate;
    uint32_t apic_recalibrations;
    struct {
        uint32_t extension_checks;
        uint32_t guards_refused;
        uint32_t fpu_switches;
        uint32_t simd_checks;
        uint32_t corrected_reports;
        uint32_t topology_checks;
        uint32_t tsc_checks;
    } stats;
};

void zd_cp_init(struct zd_cp *cp);

/* ISA baseline and optional extensions */
int zd_cp_set_features(struct zd_cp *cp, uint32_t supported);
int zd_cp_check_baseline(const struct zd_cp *cp);
int zd_cp_detect_extensions(struct zd_cp *cp);
int zd_cp_extension_enabled(const struct zd_cp *cp, uint32_t feature);
int zd_cp_guard_optional(struct zd_cp *cp, uint32_t feature);

/* XSAVE / XCR0 policy */
int zd_cp_xsave_configure(struct zd_cp *cp, int os_xsave);
uint32_t zd_cp_xcr0(const struct zd_cp *cp);

/* FPU state across threads */
int zd_cp_fpu_switch(struct zd_cp *cp, uint32_t thread_id);
int zd_cp_fpu_fill_current(struct zd_cp *cp, uint32_t marker);
uint32_t zd_cp_fpu_marker(const struct zd_cp *cp, uint32_t thread_id);

/* SIMD state across preemption */
int zd_cp_simd_save(struct zd_cp *cp);
int zd_cp_simd_restore(struct zd_cp *cp);
int zd_cp_simd_preempted(const struct zd_cp *cp);

/* machine-check / RAS */
int zd_cp_mca_configure(struct zd_cp *cp, int reporting_enabled);
int zd_cp_mce_corrected(struct zd_cp *cp, uint32_t count);
uint32_t zd_cp_corrected_total(const struct zd_cp *cp);
int zd_cp_corrected_escalated(const struct zd_cp *cp);
int zd_cp_mce_unrecoverable(struct zd_cp *cp, const char *reason);
int zd_cp_unrecoverable(const struct zd_cp *cp);
const char *zd_cp_unrecoverable_reason(const struct zd_cp *cp);

/* topology */
int zd_cp_topology_set(struct zd_cp *cp, uint32_t packages,
                       uint32_t cores_per_package, uint32_t threads_per_core,
                       uint32_t logical_cpus);
int zd_cp_topology_consistent(const struct zd_cp *cp);
int zd_cp_topology_problem(const struct zd_cp *cp);

/* invariant TSC */
int zd_cp_tsc_check(struct zd_cp *cp);
int zd_cp_tsc_is_invariant(const struct zd_cp *cp);
int zd_cp_timekeeping_uses_pit(const struct zd_cp *cp);

/* APIC timer across power states */
int zd_cp_apic_timer_configure(struct zd_cp *cp, uint32_t mode,
                               uint32_t hz);
int zd_cp_apic_timer_power_transition(struct zd_cp *cp, uint32_t cstate);
int zd_cp_apic_timer_mode(const struct zd_cp *cp);
uint32_t zd_cp_apic_timer_hz(const struct zd_cp *cp);

#endif /* ZEROOS_DESKTOP_CPUPOLICY_H */
