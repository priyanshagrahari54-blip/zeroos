/* ZEROOS CPU / ISA / RAS Policy tests (Section C). */
#include <zeroos/desktop/cpupolicy.h>
#include "test_harness.h"

#define CP_EINVAL (-22)
#define CP_ENOENT (-2)
#define CP_EPERM (-3)

static void test_cp_isa_baseline(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    ZD_CHECK_EQ(zd_cp_check_baseline(&cp), CP_EPERM);
    /* A CPU missing a baseline component (CX16) is refused. */
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_F_SSE2 | ZD_CP_F_FXSR));
    ZD_CHECK_EQ(cp.baseline_ok, 0U);
    ZD_CHECK_EQ(zd_cp_check_baseline(&cp), CP_EPERM);
    /* The full x86-64 baseline passes. */
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE));
    ZD_CHECK_EQ(cp.baseline_ok, 1U);
    ZD_CHECK_OK(zd_cp_check_baseline(&cp));
}

static void test_cp_detect_extensions(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE | ZD_CP_F_XSAVE |
                                                ZD_CP_F_AVX));
    ZD_CHECK_EQ(zd_cp_extension_enabled(&cp, ZD_CP_F_AVX), 0); /* not yet */
    ZD_CHECK_OK(zd_cp_detect_extensions(&cp));
    ZD_CHECK_EQ(zd_cp_extension_enabled(&cp, ZD_CP_F_AVX), 1);
    /* AVX2 detection requires the hardware to advertise it. */
    cp.supported |= ZD_CP_F_AVX2;
    ZD_CHECK_OK(zd_cp_detect_extensions(&cp));
    ZD_CHECK_EQ(zd_cp_extension_enabled(&cp, ZD_CP_F_AVX2), 1);
    ZD_CHECK_EQ(zd_cp_extension_enabled(&cp, ZD_CP_F_FMA), 0);
    ZD_CHECK(cp.stats.extension_checks >= 2U);
}

static void test_cp_guard_optional_instructions(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE));
    ZD_CHECK_OK(zd_cp_detect_extensions(&cp));
    /* AVX is guarded off because the CPU did not advertise it. */
    ZD_CHECK_EQ(zd_cp_guard_optional(&cp, ZD_CP_F_AVX), CP_EPERM);
    ZD_CHECK_EQ(zd_cp_guard_optional(&cp, ZD_CP_F_AVX2), CP_EPERM);
    ZD_CHECK(cp.stats.guards_refused >= 2U);
    /* An advertised but non-enabled optional feature is also guarded. */
    cp.supported |= ZD_CP_F_AVX512 | ZD_CP_F_AVX2;
    ZD_CHECK_EQ(zd_cp_guard_optional(&cp, ZD_CP_F_AVX512), CP_EPERM);
    /* Baseline SSE2 is always safe. */
    ZD_CHECK_OK(zd_cp_guard_optional(&cp, ZD_CP_F_SSE2));
    ZD_CHECK_EQ(zd_cp_guard_optional(&cp, 0), CP_EINVAL);
}

static void test_cp_xsave_xcr0_policy(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE));
    ZD_CHECK_OK(zd_cp_detect_extensions(&cp));
    /* Without AVX, XCR0 covers x87 + SSE. */
    ZD_CHECK_OK(zd_cp_xsave_configure(&cp, 0));
    ZD_CHECK_EQ(zd_cp_xcr0(&cp), ZD_CP_XCR0_X87 | ZD_CP_XCR0_SSE);
    /* Enabling AVX without OS XSAVE support is refused. */
    zd_cp_init(&cp);
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE | ZD_CP_F_XSAVE |
                                                ZD_CP_F_AVX));
    ZD_CHECK_OK(zd_cp_detect_extensions(&cp));
    ZD_CHECK_EQ(zd_cp_xsave_configure(&cp, 0), CP_EPERM);
    /* With OS XSAVE the AVX state component is enabled. */
    ZD_CHECK_OK(zd_cp_xsave_configure(&cp, 1));
    ZD_CHECK(zd_cp_xcr0(&cp) & ZD_CP_XCR0_AVX);
    /* AVX-512 (if advertised) adds the opmask/ZMM components. */
    cp.supported |= ZD_CP_F_AVX512 | ZD_CP_F_AVX2;
    ZD_CHECK_OK(zd_cp_detect_extensions(&cp));
    ZD_CHECK_OK(zd_cp_xsave_configure(&cp, 1));
    ZD_CHECK(zd_cp_xcr0(&cp) & ZD_CP_XCR0_AVX512);
}

static void test_cp_fpu_state_across_threads(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    /* Thread 1 fills its FPU state. */
    ZD_CHECK_OK(zd_cp_fpu_switch(&cp, 0));
    ZD_CHECK_OK(zd_cp_fpu_fill_current(&cp, 0xAAAAU));
    /* Switch to thread 2 and fill a different value. */
    ZD_CHECK_OK(zd_cp_fpu_switch(&cp, 1));
    ZD_CHECK_OK(zd_cp_fpu_fill_current(&cp, 0xBBBBU));
    /* Each thread retains its own FPU state, untouched by the other. */
    ZD_CHECK_EQ(zd_cp_fpu_marker(&cp, 0), 0xAAAAU);
    ZD_CHECK_EQ(zd_cp_fpu_marker(&cp, 1), 0xBBBBU);
    ZD_CHECK_EQ(cp.fpu[0].words[3], ((uint64_t)0xAAAAU << 32) | 4U);
    ZD_CHECK(cp.stats.fpu_switches >= 2U);
    ZD_CHECK_EQ(zd_cp_fpu_switch(&cp, ZD_CP_MAX_THREADS), CP_EINVAL);
    cp.fpu_current = ZD_CP_MAX_THREADS;
    ZD_CHECK_EQ(zd_cp_fpu_fill_current(&cp, 1), CP_EINVAL); /* bad current */
    ZD_CHECK_EQ(zd_cp_fpu_marker(&cp, 5), 0U);
}

static void test_cp_simd_state_across_preemption(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    ZD_CHECK_OK(zd_cp_fpu_switch(&cp, 0));
    ZD_CHECK_OK(zd_cp_fpu_fill_current(&cp, 0x1234U));
    /* On preemption the SIMD state is saved... */
    ZD_CHECK_OK(zd_cp_simd_save(&cp));
    ZD_CHECK_EQ(zd_cp_simd_preempted(&cp), 1);
    /* ...and the interrupted thread's registers are intact. */
    ZD_CHECK_EQ(zd_cp_fpu_marker(&cp, 0), 0x1234U);
    ZD_CHECK_OK(zd_cp_simd_restore(&cp));
    ZD_CHECK_EQ(zd_cp_simd_preempted(&cp), 0);
    /* Restoring without a save is refused. */
    ZD_CHECK_EQ(zd_cp_simd_restore(&cp), CP_ENOENT);
}

static void test_cp_machine_check_policy(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    /* Without MCE support the policy refuses to enable MCA. */
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE));
    ZD_CHECK_EQ(zd_cp_mca_configure(&cp, 1), CP_EPERM);
    ZD_CHECK_EQ(zd_cp_mce_corrected(&cp, 1), CP_EPERM);
    /* With MCE supported, MCA is configured. */
    cp.supported |= ZD_CP_F_MCE;
    ZD_CHECK_OK(zd_cp_mca_configure(&cp, 1));
    ZD_CHECK_EQ(cp.mca_enabled, 1U);
    ZD_CHECK_EQ(cp.correctable_reporting, 1U);
    ZD_CHECK_EQ(zd_cp_mce_corrected(&cp, 0), CP_EINVAL);
}

static void test_cp_corrected_error_reporting(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE | ZD_CP_F_MCE));
    ZD_CHECK_OK(zd_cp_mca_configure(&cp, 1));
    /* Below the threshold corrected errors are reported but not escalated. */
    ZD_CHECK_EQ(zd_cp_mce_corrected(&cp, 3), 0);
    ZD_CHECK_EQ(zd_cp_corrected_total(&cp), 3U);
    ZD_CHECK_EQ(zd_cp_corrected_escalated(&cp), 0);
    /* Crossing the threshold reports and escalates. */
    ZD_CHECK_EQ(zd_cp_mce_corrected(&cp, 6), 1);
    ZD_CHECK_EQ(zd_cp_corrected_total(&cp), 9U);
    ZD_CHECK_EQ(zd_cp_corrected_escalated(&cp), 1);
    ZD_CHECK(cp.stats.corrected_reports >= 2U);
}

static void test_cp_unrecoverable_cpu_error(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE | ZD_CP_F_MCE));
    ZD_CHECK_EQ(zd_cp_mce_unrecoverable(&cp, "uncorrected"), CP_EPERM);
    ZD_CHECK_OK(zd_cp_mca_configure(&cp, 0));
    ZD_CHECK_EQ(zd_cp_mce_unrecoverable(&cp, ""), CP_EINVAL);
    ZD_CHECK_EQ(zd_cp_mce_unrecoverable(&cp, 0), CP_EINVAL);
    /* An unrecoverable error stops the CPU and records why. */
    ZD_CHECK_OK(zd_cp_mce_unrecoverable(&cp, "uncorrectable memory error"));
    ZD_CHECK_EQ(zd_cp_unrecoverable(&cp), 1);
    ZD_CHECK(zd_cp_unrecoverable_reason(&cp)[0] == 'u');
}

static void test_cp_topology_assumptions(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    ZD_CHECK_OK(zd_cp_topology_set(&cp, 1, 2, 2, 4));
    ZD_CHECK_EQ(zd_cp_topology_consistent(&cp), 1);
    ZD_CHECK_EQ(zd_cp_topology_problem(&cp), 0);
    /* A topology that does not multiply out is flagged as a problem. */
    ZD_CHECK_EQ(zd_cp_topology_set(&cp, 1, 2, 2, 5), CP_EINVAL);
    ZD_CHECK_EQ(zd_cp_topology_problem(&cp), 1);
    ZD_CHECK_EQ(zd_cp_topology_consistent(&cp), 0);
    ZD_CHECK_EQ(zd_cp_topology_set(&cp, 0, 1, 1, 1), CP_EINVAL);
    ZD_CHECK_EQ(zd_cp_topology_set(&cp, 2, 4, 2, 16), 0);
    ZD_CHECK_EQ(cp.logical_cpus, 16U);
}

static void test_cp_invariant_tsc_absence(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    /* Without invariant TSC, timekeeping falls back to the PIT rather than
     * assuming a constant TSC rate. */
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE));
    ZD_CHECK_EQ(zd_cp_tsc_check(&cp), CP_EPERM);
    ZD_CHECK_EQ(zd_cp_tsc_is_invariant(&cp), 0);
    ZD_CHECK_EQ(zd_cp_timekeeping_uses_pit(&cp), 1);
    /* With invariant TSC the TSC is usable. */
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE | ZD_CP_F_INVARIANT_TSC));
    ZD_CHECK_OK(zd_cp_tsc_check(&cp));
    ZD_CHECK_EQ(zd_cp_tsc_is_invariant(&cp), 1);
    ZD_CHECK_EQ(zd_cp_timekeeping_uses_pit(&cp), 0);
    ZD_CHECK(cp.stats.tsc_checks >= 2U);
}

static void test_cp_apic_timer_power_states(void) {
    struct zd_cp cp;
    zd_cp_init(&cp);
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE | ZD_CP_F_APIC_TIMER));
    /* An invalid mode or zero frequency is refused. */
    ZD_CHECK_EQ(zd_cp_apic_timer_configure(&cp, 0, 1000), CP_EINVAL);
    ZD_CHECK_EQ(zd_cp_apic_timer_configure(&cp, 1, 0), CP_EINVAL);
    ZD_CHECK_EQ(zd_cp_apic_timer_configure(&cp, 3, 1000), CP_EINVAL);
    ZD_CHECK_OK(zd_cp_apic_timer_configure(&cp, 2, 250));
    ZD_CHECK_EQ(zd_cp_apic_timer_mode(&cp), 2);
    ZD_CHECK_EQ(zd_cp_apic_timer_hz(&cp), 250U);
    /* In C0/C1 the timer rate is unchanged; entering C3 recalibrates. */
    ZD_CHECK_OK(zd_cp_apic_timer_power_transition(&cp, 0));
    ZD_CHECK_EQ(cp.apic_recalibrations, 0U);
    ZD_CHECK_OK(zd_cp_apic_timer_power_transition(&cp, 3));
    ZD_CHECK_EQ(cp.apic_recalibrations, 1U);
    ZD_CHECK_EQ(cp.cstate, 3U);
    ZD_CHECK_EQ(zd_cp_apic_timer_power_transition(&cp, 9), CP_EINVAL);
    /* Without the APIC timer feature, configuration is refused. */
    ZD_CHECK_OK(zd_cp_set_features(&cp, ZD_CP_BASELINE));
    ZD_CHECK_EQ(zd_cp_apic_timer_configure(&cp, 1, 1000), CP_EPERM);
}

void zd_test_cpupolicy_suite(void) {
    ZD_RUN(test_cp_isa_baseline);
    ZD_RUN(test_cp_detect_extensions);
    ZD_RUN(test_cp_guard_optional_instructions);
    ZD_RUN(test_cp_xsave_xcr0_policy);
    ZD_RUN(test_cp_fpu_state_across_threads);
    ZD_RUN(test_cp_simd_state_across_preemption);
    ZD_RUN(test_cp_machine_check_policy);
    ZD_RUN(test_cp_corrected_error_reporting);
    ZD_RUN(test_cp_unrecoverable_cpu_error);
    ZD_RUN(test_cp_topology_assumptions);
    ZD_RUN(test_cp_invariant_tsc_absence);
    ZD_RUN(test_cp_apic_timer_power_states);
}
