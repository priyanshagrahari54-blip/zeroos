# ZEROOS — Entropy and Time

This document describes the kernel entropy core (`kernel/random_core.c`,
`kernel/random.c`) and the time syscall (`ZEROOS_SYS_CLOCK`), and maps them
to the checklist in `ZEROOS_REMAINING_GAP_CLOSURE.md` sections F, I and O.

## 1. Entropy model

Two layers, deliberately separated:

| Layer | File | Role |
| --- | --- | --- |
| Core | `kernel/random_core.c` | Pure, host-testable ChaCha20 CSPRNG with fast key erasure. No globals, no locking. |
| Module | `kernel/random.c` | Gathers early-boot entropy, owns the single kernel state under a spinlock, exposes `random_init/random_fill/random_u64/random_self_test`. |

### 1.1 Early-boot entropy sources

`random_init()` runs in `kernel/kernel.c` right after `power_init()` and
before the verification-core self-test (well before any task or Ring-3 code
exists). It mixes every source that is actually present:

1. `RDRAND` (CPUID feature bit 11), four bounded 64-bit draws.
2. The TSC (`cpu_read_tsc()`).
3. The PIT tick counter (`timer_ticks()`).
4. The CMOS wall clock (`timer_wallclock_unix_seconds()`).
5. A stack address (ASLR-style pointer entropy).
6. CPU identity (family/model/stepping/features).

The samples, a fixed domain-separation tag, and a SHA-256 finalisation form
the seed. **Fail-closed rule:** at least two distinct non-zero sources must
contribute, otherwise `random_init()` returns -1 and the kernel panics
(`kernel entropy source unavailable`). A boot that cannot produce randomness
does not expose `ZEROOS_SYS_RANDOM`.

### 1.2 CSPRNG contract

- State: 32-byte key, 12-byte nonce, 32-bit counter (`struct zeroos_random_state`).
- `zeroos_random_init_state`: clears the state first (a rejected seed leaves
  the state invalid, never a previous key), then mixes the seed via SHA-256.
- `zeroos_random_generate`: ChaCha20 keystream blocks (RFC 8439),
  `ZEROOS_RANDOM_MAX_REQUEST` = 1 MiB per call, then **fast key erasure**:
  the next unreleased block becomes the new key and the counter resets to 0.
  The key that produced the returned bytes is destroyed, so an observer of
  the output cannot recover prior or future state.
- `zeroos_random_reseed`: mixes fresh entropy into key+nonce and rekeys.
- All local copies of key material and unused keystream blocks are wiped
  before returning; key bytes are never logged through `klog`.

### 1.3 Exposed syscall

`ZEROOS_SYS_RANDOM` (57): `zeroos_random(buffer, length)`.

- Returns the number of bytes written, or `-ZEROOS_EAGAIN` when the state is
  not ready, `-ZEROOS_EOVERFLOW` above `ZEROOS_SYSCALL_MAX_TRANSFER` (512),
  `-ZEROOS_EFAULT` for a NULL or out-of-range user buffer.
- The destination is validated as a writable user range before any byte is
  copied; the kernel staging buffer is wiped after the copy.

## 2. Time model

`ZEROOS_SYS_CLOCK` (58) exposes the existing kernel clocksources to Ring-3:

| Form | Arguments | Result |
| --- | --- | --- |
| Structure | `rdi = ptr`, `rsi = sizeof(zeroos_clock_info)` | 0 on success |
| Monotonic scalar | `rdi = 0`, `rsi = 0`, `r10 = 0` | monotonic nanoseconds |
| Wall-clock scalar | `rdi = 0`, `rsi = 0`, `r10 = 1` | Unix seconds |

`struct zeroos_clock_info` = `{ uint64_t monotonic_ns; uint64_t
wallclock_seconds; uint32_t tick_hz; uint32_t padding; }`; `padding` is
always zero (no uninitialised ABI bytes). Both headers are gated by
`userspace/tests/abi_consistency.py`.

- **Monotonic** = `timer_monotonic_ns()`: invariant TSC when available
  (`cpu.h` feature bit), PIT tick otherwise. It is a separate source from
  the wall clock, so a wall-clock change (RTC read) cannot move timers or
  scheduler pacing.
- **Wall clock** = `timer_wallclock_unix_seconds()`: RTC-derived Unix
  seconds (CMOS BCD/binary and 12/24h handling in `kernel/timer.c`).
- Ring-3 helper wrappers in `userspace/include/zeroos/syscall.h`:
  `zeroos_clock_info_get`, `zeroos_clock_monotonic_ns`,
  `zeroos_clock_wallclock_seconds`.
- The session display service now uses the real monotonic clock for pacing
  (`session_ticks`) instead of the previous constant 0.

### 2.1 Precision and limits

- Monotonic precision is bounded by the clocksource: TSC (nanoseconds with
  frequency-scaled remainder), PIT (10 ms ticks at 100 Hz).
- Wall-clock precision is one second (RTC granularity); sub-second
  wall-clock values would need an offset capture, which is not currently
  stored.
- No timezone storage, DST rules, locale or NTP synchronisation exists yet;
  those remain open in `ZEROOS_REMAINING_GAP_CLOSURE.md` section I.

## 3. Evidence

| Claim | Evidence |
| --- | --- |
| CSPRNG core state machine (fail-closed, determinism, divergence, fast key erasure, reseed accounting, bounds) | `tests/random_core_test.c` — 106 checks, `random-core-test` in `hardware-core-test` |
| Kernel module gathers ≥ 2 entropy sources and produces distinct draws at every boot | `random_init()` + `random_self_test()` in `kernel/kernel.c`; boot milestone `ZEROOS: entropy core self-test passed (sources=N).` |
| Ring-3 `ZEROOS_SYS_RANDOM` and `ZEROOS_SYS_CLOCK` work end-to-end | `userspace/session/session.c` section 10; boot milestone `ZEROOS: session clock, entropy and UDP socket syscalls passed.` |
| ABI structure layout parity | `userspace/tests/abi_consistency.py` (`zeroos_clock_info`, `zeroos_socket_receive_info`) |
| Matrix row | `Entropy | QEMU_CERTIFIED` in `docs/ZEROOS_MASTER/COMPLETION_MATRIX.md` |

Not claimed: physical G560 entropy quality, VM starvation behaviour under
adversarial load, or any cryptographic randomness guarantee beyond the
software contract above.
