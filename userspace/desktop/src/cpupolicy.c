/* ZEROOS CPU / ISA / RAS Policy (Section C). */
#include <zeroos/desktop/cpupolicy.h>

#define CP_EINVAL (-22)
#define CP_ENOENT (-2)
#define CP_EPERM (-3)
#define CP_EBUSY (-16)
#define CP_ENOSPC (-28)

static void cp_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

void zd_cp_init(struct zd_cp *cp) {
    uint32_t i;
    if (!cp)
        return;
    for (i = 0; i < (uint32_t)sizeof(*cp); ++i)
        ((uint8_t *)cp)[i] = 0;
    cp->corrected_threshold = ZD_CP_CORRECTED_THRESHOLD;
    cp->apic_timer_mode = 1U; /* one-shot by default */
    cp->apic_timer_hz = 1000U;
}

/* ---- ISA baseline and optional extensions ---- */
int zd_cp_set_features(struct zd_cp *cp, uint32_t supported) {
    if (!cp)
        return CP_EINVAL;
    cp->supported = supported;
    /* Only features that are both supported by hardware and known to the
     * baseline/enabled set may be used; enabled defaults to the baseline. */
    cp->enabled = supported & ZD_CP_BASELINE;
    cp->baseline_ok = (supported & ZD_CP_BASELINE) == ZD_CP_BASELINE ? 1U : 0U;
    return 0;
}

int zd_cp_check_baseline(const struct zd_cp *cp) {
    if (!cp)
        return CP_EINVAL;
    if (!cp->baseline_ok)
        return CP_EPERM;
    return 0;
}

int zd_cp_detect_extensions(struct zd_cp *cp) {
    if (!cp)
        return CP_EINVAL;
    cp->stats.extension_checks++;
    /* Optional extensions are detected, not assumed: an extension is only
     * enabled when the hardware advertised it. */
    if ((cp->supported & ZD_CP_F_XSAVE) && (cp->supported & ZD_CP_F_AVX))
        cp->enabled |= ZD_CP_F_AVX;
    if ((cp->enabled & ZD_CP_F_AVX) && (cp->supported & ZD_CP_F_AVX2))
        cp->enabled |= ZD_CP_F_AVX2;
    if ((cp->enabled & ZD_CP_F_AVX2) && (cp->supported & ZD_CP_F_AVX512) &&
        (cp->supported & ZD_CP_F_XSAVE))
        cp->enabled |= ZD_CP_F_AVX512;
    if (cp->supported & ZD_CP_F_FMA)
        cp->enabled |= ZD_CP_F_FMA;
    if (cp->supported & ZD_CP_F_BMI)
        cp->enabled |= ZD_CP_F_BMI;
    if (cp->supported & ZD_CP_F_X2APIC)
        cp->enabled |= ZD_CP_F_X2APIC;
    return 0;
}

int zd_cp_extension_enabled(const struct zd_cp *cp, uint32_t feature) {
    if (!cp)
        return 0;
    return (cp->enabled & feature) == feature ? 1 : 0;
}

int zd_cp_guard_optional(struct zd_cp *cp, uint32_t feature) {
    if (!cp || feature == 0)
        return CP_EINVAL;
    cp->stats.extension_checks++;
    /* Use of an optional instruction set is guarded: it is refused -3 when the
     * hardware did not advertise it or the software did not enable it. */
    if ((cp->supported & feature) != feature) {
        cp->stats.guards_refused++;
        return CP_EPERM;
    }
    if ((cp->enabled & feature) != feature) {
        cp->stats.guards_refused++;
        return CP_EPERM;
    }
    return 0;
}

/* ---- XSAVE / XCR0 ---- */
int zd_cp_xsave_configure(struct zd_cp *cp, int os_xsave) {
    uint32_t xcr0 = 0;
    if (!cp)
        return CP_EINVAL;
    if (cp->enabled & (ZD_CP_F_AVX | ZD_CP_F_AVX2 | ZD_CP_F_AVX512)) {
        /* AVX-class state requires OS-enabled XSAVE. */
        if (!os_xsave)
            return CP_EPERM;
        xcr0 = ZD_CP_XCR0_X87 | ZD_CP_XCR0_SSE | ZD_CP_XCR0_AVX;
        if ((cp->enabled & ZD_CP_F_AVX512) &&
            (cp->supported & ZD_CP_F_XSAVE))
            xcr0 |= ZD_CP_XCR0_AVX512;
    } else {
        xcr0 = ZD_CP_XCR0_X87 | ZD_CP_XCR0_SSE;
    }
    cp->xcr0 = xcr0;
    cp->xsave_configured = 1;
    return 0;
}

uint32_t zd_cp_xcr0(const struct zd_cp *cp) {
    return cp ? cp->xcr0 : 0U;
}

/* ---- FPU state across threads ---- */
int zd_cp_fpu_switch(struct zd_cp *cp, uint32_t thread_id) {
    if (!cp || thread_id >= ZD_CP_MAX_THREADS)
        return CP_EINVAL;
    /* Switching threads saves the outgoing thread's FPU state in its own slot
     * and restores the incoming thread's state; no thread sees another's
     * registers. */
    cp->fpu[thread_id].in_use = 1;
    cp->fpu_current = thread_id;
    cp->stats.fpu_switches++;
    return 0;
}

int zd_cp_fpu_fill_current(struct zd_cp *cp, uint32_t marker) {
    struct zd_cp_fpu *f;
    uint32_t i;
    if (!cp || cp->fpu_current >= ZD_CP_MAX_THREADS)
        return CP_EINVAL;
    f = &cp->fpu[cp->fpu_current];
    f->in_use = 1;
    f->marker = marker;
    for (i = 0; i < ZD_CP_STATE_WORDS; ++i)
        f->words[i] = ((uint64_t)marker << 32) | (i + 1U);
    return 0;
}

uint32_t zd_cp_fpu_marker(const struct zd_cp *cp, uint32_t thread_id) {
    if (!cp || thread_id >= ZD_CP_MAX_THREADS || !cp->fpu[thread_id].in_use)
        return 0;
    return cp->fpu[thread_id].marker;
}

/* ---- SIMD state across preemption ---- */
int zd_cp_simd_save(struct zd_cp *cp) {
    if (!cp)
        return CP_EINVAL;
    if (cp->fpu_current >= ZD_CP_MAX_THREADS)
        return CP_EINVAL;
    /* Saving the SIMD state on preemption preserves the outgoing context. */
    cp->simd_preempt_saved = 1;
    cp->stats.simd_checks++;
    return 0;
}

int zd_cp_simd_restore(struct zd_cp *cp) {
    if (!cp)
        return CP_EINVAL;
    if (!cp->simd_preempt_saved)
        return CP_ENOENT;
    cp->simd_preempt_saved = 0;
    return 0;
}

int zd_cp_simd_preempted(const struct zd_cp *cp) {
    return cp ? (int)cp->simd_preempt_saved : 0;
}

/* ---- machine-check / RAS ---- */
int zd_cp_mca_configure(struct zd_cp *cp, int reporting_enabled) {
    if (!cp)
        return CP_EINVAL;
    /* MCA handling requires the MCE feature. */
    if (!(cp->supported & ZD_CP_F_MCE))
        return CP_EPERM;
    cp->mca_enabled = 1U;
    cp->correctable_reporting = reporting_enabled ? 1U : 0U;
    return 0;
}

int zd_cp_mce_corrected(struct zd_cp *cp, uint32_t count) {
    if (!cp || count == 0)
        return CP_EINVAL;
    if (!cp->mca_enabled)
        return CP_EPERM;
    cp->corrected_errors += count;
    cp->stats.corrected_reports++;
    /* Corrected errors are reported; past the threshold they escalate so a
     * degrading CPU is not silently ignored. */
    if (cp->corrected_errors >= cp->corrected_threshold) {
        cp->corrected_escalated = 1U;
        if (cp->correctable_reporting)
            return 1; /* reported and escalated */
    }
    return 0;
}

uint32_t zd_cp_corrected_total(const struct zd_cp *cp) {
    return cp ? cp->corrected_errors : 0U;
}

int zd_cp_corrected_escalated(const struct zd_cp *cp) {
    return cp ? (int)cp->corrected_escalated : 0;
}

int zd_cp_mce_unrecoverable(struct zd_cp *cp, const char *reason) {
    if (!cp || !reason || reason[0] == 0)
        return CP_EINVAL;
    if (!cp->mca_enabled)
        return CP_EPERM;
    /* An unrecoverable machine check stops the CPU: the policy records the
     * reason and refuses further normal execution. */
    cp->unrecoverable = 1U;
    cp_copy(cp->unrecoverable_reason, reason, sizeof(cp->unrecoverable_reason));
    return 0;
}

int zd_cp_unrecoverable(const struct zd_cp *cp) {
    return cp ? (int)cp->unrecoverable : 0;
}

const char *zd_cp_unrecoverable_reason(const struct zd_cp *cp) {
    return (cp && cp->unrecoverable) ? cp->unrecoverable_reason : "";
}

/* ---- topology ---- */
int zd_cp_topology_set(struct zd_cp *cp, uint32_t packages,
                       uint32_t cores_per_package, uint32_t threads_per_core,
                       uint32_t logical_cpus) {
    uint64_t expected;
    if (!cp)
        return CP_EINVAL;
    if (packages == 0 || cores_per_package == 0 || threads_per_core == 0 ||
        logical_cpus == 0)
        return CP_EINVAL;
    expected = (uint64_t)packages * cores_per_package * threads_per_core;
    if (expected != (uint64_t)logical_cpus) {
        /* An unsupported topology assumption (counts do not multiply out) is
         * detected and flagged rather than silently mis-scheduled. */
        cp->topology_problem = 1U;
        cp->stats.topology_checks++;
        return CP_EINVAL;
    }
    cp->packages = packages;
    cp->cores_per_package = cores_per_package;
    cp->threads_per_core = threads_per_core;
    cp->logical_cpus = logical_cpus;
    cp->topology_problem = 0;
    cp->stats.topology_checks++;
    return 0;
}

int zd_cp_topology_consistent(const struct zd_cp *cp) {
    if (!cp || cp->logical_cpus == 0 || cp->topology_problem)
        return 0;
    return (uint64_t)cp->packages * cp->cores_per_package *
               cp->threads_per_core ==
           (uint64_t)cp->logical_cpus;
}

int zd_cp_topology_problem(const struct zd_cp *cp) {
    return cp ? (int)cp->topology_problem : 0;
}

/* ---- invariant TSC ---- */
int zd_cp_tsc_check(struct zd_cp *cp) {
    if (!cp)
        return CP_EINVAL;
    cp->stats.tsc_checks++;
    if (!(cp->supported & ZD_CP_F_INVARIANT_TSC)) {
        /* Without an invariant TSC the timekeeping falls back to the PIT and
         * does not assume a constant TSC rate. */
        cp->tsc_fallback = 1U;
        return CP_EPERM;
    }
    cp->tsc_fallback = 0;
    return 0;
}

int zd_cp_tsc_is_invariant(const struct zd_cp *cp) {
    if (!cp)
        return 0;
    return (cp->supported & ZD_CP_F_INVARIANT_TSC) && !cp->tsc_fallback;
}

int zd_cp_timekeeping_uses_pit(const struct zd_cp *cp) {
    return cp ? (int)cp->tsc_fallback : 0;
}

/* ---- APIC timer across power states ---- */
int zd_cp_apic_timer_configure(struct zd_cp *cp, uint32_t mode, uint32_t hz) {
    if (!cp || hz == 0)
        return CP_EINVAL;
    if (!(cp->supported & ZD_CP_F_APIC_TIMER))
        return CP_EPERM;
    if (mode < 1U || mode > 2U)
        return CP_EINVAL;
    cp->apic_timer_mode = mode;
    cp->apic_timer_hz = hz;
    return 0;
}

int zd_cp_apic_timer_power_transition(struct zd_cp *cp, uint32_t cstate) {
    if (!cp)
        return CP_EINVAL;
    if (cstate > ZD_CP_MAX_CSTATE)
        return CP_EINVAL;
    if (!(cp->supported & ZD_CP_F_APIC_TIMER))
        return CP_EPERM;
    cp->cstate = cstate;
    /* Across a power state that stops the local APIC timer (C3+) the timer is
     * recalibrated on resume; in C0/C1 the rate is unchanged. */
    if (cstate >= 3U)
        cp->apic_recalibrations++;
    return 0;
}

int zd_cp_apic_timer_mode(const struct zd_cp *cp) {
    return cp ? (int)cp->apic_timer_mode : 0;
}

uint32_t zd_cp_apic_timer_hz(const struct zd_cp *cp) {
    return cp ? cp->apic_timer_hz : 0U;
}
