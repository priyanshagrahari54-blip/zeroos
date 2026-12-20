# ZEROOS — CPU / ISA / RAS Policy (Section C)

This document defines the CPU, ISA and RAS policy that closes Section C of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/cpupolicy.h` /
`userspace/desktop/src/cpupolicy.c` (`zd_cp_*`). It layers on the CPU
architecture specification (`docs/ZEROOS_MASTER/CPU_ARCHITECTURE.md`), the
timekeeping specification (`docs/ZEROOS_MASTER/ENTROPY_AND_TIME.md`), the boot
policy (`docs/ZEROOS_MASTER/BOOT_CHAIN_FIRMWARE_POLICY.md`) and the certified
boot exercise (`userspace/session/session.c` step 6s, milestone
`ZEROOS: cpu ISA and RAS policy passed.`). Freestanding, fixed capacity, no
heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.

## 1. Minimum x86-64 ISA baseline

`zd_cp_set_features(in, supported)` records the detected CPU feature word and
marks the baseline OK only when SSE2, FXSR and CX16 are all present;
`zd_cp_check_baseline` refuses -3 a CPU missing any baseline component.

## 2. Detect optional ISA extensions before use

`zd_cp_detect_extensions` enables optional extensions (AVX, AVX2, AVX-512,
FMA, BMI, x2APIC) only when the hardware advertised them (AVX/AVX-512 also
require XSAVE); `zd_cp_extension_enabled` reports the enabled set.

## 3. Guard AVX/AVX2/other optional instructions

`zd_cp_guard_optional(in, feature)` is the use-site guard: use of an optional
instruction set is refused -3 and counted in `guards_refused` when the CPU did
not advertise it or software did not enable it. Baseline SSE2 is always
allowed.

## 4. XSAVE/XCR0 policy

`zd_cp_xsave_configure(in, os_xsave)` builds XCR0: x87+SSE always, plus the
AVX component when AVX-class state is enabled, plus the AVX-512 components
when AVX-512 is enabled. Enabling AVX-class state without OS XSAVE support is
refused -3. `zd_cp_xcr0` reports XCR0.

## 5. FPU state across threads

`zd_cp_fpu_switch(in, thread_id)` switches the active thread's FPU slot and
`zd_cp_fpu_fill_current` writes the current slot's registers;
`zd_cp_fpu_marker` reads a thread's slot. Each thread retains its own FPU
state untouched by other threads, and a bad thread id is refused -22.

## 6. SIMD state across preemption

`zd_cp_simd_save(in)` saves the outgoing SIMD state on preemption (leaving the
interrupted thread's registers intact) and `zd_cp_simd_restore` restores it
(-2 if nothing was saved); `zd_cp_simd_preempted` reports the pending state.

## 7. Machine-check/error handling policy

`zd_cp_mca_configure(in, reporting_enabled)` enables MCA handling only when
the MCE feature is present (-3 otherwise), and records whether corrected-error
reporting is on.

## 8. Corrected-error reporting

`zd_cp_mce_corrected(in, count)` accumulates corrected machine-check events
(non-zero count; MCA must be enabled) and counts reports; at the configured
threshold (`ZD_CP_CORRECTED_THRESHOLD`) the condition escalates and, when
reporting is enabled, returns 1 while `zd_cp_corrected_escalated`,
`zd_cp_corrected_total` report the state.

## 9. Unrecoverable CPU error behavior

`zd_cp_mce_unrecoverable(in, reason)` records an unrecoverable machine check
(non-empty reason; MCA must be enabled) and marks the CPU stopped;
`zd_cp_unrecoverable` and `zd_cp_unrecoverable_reason` report it so the panic
path can record the reason.

## 10. Detect unsupported CPU topology assumptions

`zd_cp_topology_set(in, packages, cores_per_package, threads_per_core,
logical_cpus)` refuses -22 and flags `topology_problem` a topology whose
counts do not multiply out; `zd_cp_topology_consistent` and
`zd_cp_topology_problem` expose the result.

## 11. Handle invariant-TSC absence if timekeeping depends on it

`zd_cp_tsc_check` returns -3 and sets the PIT fallback flag when the CPU lacks
an invariant TSC; `zd_cp_tsc_is_invariant` and `zd_cp_timekeeping_uses_pit`
report the effective clocksource, so timekeeping never assumes a constant TSC
rate.

## 12. Validate APIC timer behavior across CPU power states

`zd_cp_apic_timer_configure(in, mode, hz)` configures the APIC timer (mode 1
one-shot or 2 periodic, non-zero frequency; requires the APIC timer feature);
`zd_cp_apic_timer_power_transition(in, cstate)` re-calibrates the timer on
entry to deep (C3+) states and counts `apic_recalibrations`, leaving the rate
unchanged in C0/C1. `zd_cp_apic_timer_mode`/`zd_cp_apic_timer_hz` report it.

## 13. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/cpupolicy.h`,
  `userspace/desktop/src/cpupolicy.c`.
- Tests: `userspace/desktop/tests/test_cpupolicy.c` (12 cases, suite
  `cpu-isa-ras-policy`: `test_cp_isa_baseline`,
  `test_cp_detect_extensions`, `test_cp_guard_optional_instructions`,
  `test_cp_xsave_xcr0_policy`, `test_cp_fpu_state_across_threads`,
  `test_cp_simd_state_across_preemption`, `test_cp_machine_check_policy`,
  `test_cp_corrected_error_reporting`, `test_cp_unrecoverable_cpu_error`,
  `test_cp_topology_assumptions`, `test_cp_invariant_tsc_absence`,
  `test_cp_apic_timer_power_states`), wired into
  `userspace/desktop/tests/test_main.c` via `zd_test_cpupolicy_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6s; boot milestone
  `ZEROOS: cpu ISA and RAS policy passed.` in `tools/boot_milestones.txt`.
- Guard: `tools/test_cpu_isa_policy.py`, Makefile target `cpu-isa-policy-test`.
