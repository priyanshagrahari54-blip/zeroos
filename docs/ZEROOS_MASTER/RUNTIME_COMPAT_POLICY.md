# ZEROOS — Windows / Android Runtime Operational Policy (Section U)

This document defines the Windows and Android runtime operational policy that
closes Section U of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative policy core is
`userspace/desktop/include/zeroos/desktop/runtime_policy.h` /
`userspace/desktop/src/runtime_policy.c`, which layers operational limits and
mappings on top of the existing compatibility cores
(`userspace/compat/include/zeroos/compat/compat.h` /
`userspace/compat/src/compat.c` and
`userspace/compat/include/zeroos/compat/android.h` /
`userspace/compat/src/android.c`). Error codes are the plain negative syscall
errno subset: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC,
-38 ENOSYS. Everything is freestanding, fixed capacity, no heap, and is
exercised from Ring 3 during the certified boot (`userspace/session/session.c`,
milestone `ZEROOS: runtime operational policy passed.`).

## 1. Runtime startup cost

Each runtime kind (Windows or Android) tracks its startup state
(`struct zd_rp_runtime_state`). `zd_rp_runtime_start` measures the start
against an explicit ceiling: the first (cold) start must complete within
`ZD_RP_STARTUP_COLD_BUDGET_TICKS` (50 ticks), later (warm) starts within
`ZD_RP_STARTUP_WARM_BUDGET_TICKS` (10 ticks). A start over budget returns
-28, increments `over_budget`, and leaves the runtime **dormant** — fail
closed, never half-started. Starting an already-active runtime returns -16
(no double-start). The observed cold and warm start ticks are recorded, and
the resident footprint is `ZD_RP_WARM_RESIDENT_BYTES` (1 MiB) only while
active.

## 2. Dormant until a workload starts

Runtimes are dormant at `zd_rp_init` with `resident_bytes == 0` on both
kinds. `zd_rp_runtime_dormant` returns 1 only when the runtime is in
`ZD_RP_STATE_DORMANT` **and** holds zero resident bytes (the check is
counted in `stats.dormant_checks`). `struct zd_rp_process` creation requires a
loaded runtime: against a dormant runtime the guest runtime stays dormant,
and `zd_rp_process_create` returns -16 rather than waking it implicitly —
`zd_rp_runtime_start` is the only wake path. `zd_rp_runtime_stop` returns
the runtime to dormant with zero resident bytes and is idempotent.

## 3. Runtime process isolation

`zd_rp_process_create` gives every guest process a unique `pid`, a unique
`uid` (`ZD_RP_UID_BASE + slot`), and a unique `address_space` tag
distinguished by runtime kind (Windows `0x10000000`-based, Android
`0x20000000`-based). `zd_rp_process_isolated` asserts two processes differ in
pid, uid and address-space tag. `zd_rp_process_access` enforces cross-process
boundary: a process may touch only its own address space; any other target
returns -3 and increments `stats.process_denied`. Process names are validated
(no path separators, no colon, printable) and a bad name returns -22.

## 4. Foreign-code memory permissions

Foreign-code mappings (`struct zd_rp_mem_region`, up to 16) carry explicit
permission bits `ZD_RP_MEM_R`, `ZD_RP_MEM_W`, `ZD_RP_MEM_X`. **W^X is
enforced**: a mapping or protection request that is both writable and
executable is refused -3 and counted in `stats.wx_denied`; zero permissions
or unknown bits are refused the same way. A data page may not become
executable in place while writable — the legal transition is to drop the
write bit first, then protect it read+execute. `zd_rp_mem_executable` reports
whether an address is mapped executable for a process (so no address is
assumed executable). Duplicate addresses return -16, zero address or zero
length -22, and unmapping tears down a process's mappings.

## 5. Syscall/API translation boundary

`zd_rp_syscall_register` pins a guest (runtime, guest_nr) pair to exactly one
host call and its argument count (host number 0, more than 6 arguments, or a
duplicate guest number return -22 / -16). `zd_rp_syscall_translate` resolves a
guest call through that table; an unmapped call never passes through
untranslated — it returns -38 (`stats.syscall_unmapped` increments) and
records a diagnostic. `zd_rp_syscall_invoke` validates the whole invocation
before it reaches the host: the caller process must exist (-2), the call must
be mapped (-38), and the argument count must match the registered row (-22).

## 6. Unsupported-call diagnostics

Every refused translation or invocation is recorded in a bounded ring
(`ZD_RP_MAX_DIAGS` 32 entries, newest-last) carrying the runtime kind, guest
call number, pid, negative-errno code and tick. `zd_rp_diagnostic_count` and
`zd_rp_diagnostic_get` expose the ring; the ring never grows past 32 and
evicts the oldest entry.

## 7. Runtime shutdown cleanup

`zd_rp_shutdown` tears down one runtime: it destroys that runtime's
processes and their address-space mappings, resets the per-app resource
usage counters, returns the runtime to dormant with zero resident bytes, and
flushes the shared graphics translation cache once no other runtime is
active. `zd_rp_shutdown_clean` is the post-condition: the runtime is
dormant, has zero resident bytes, and owns no live process or mapping. A
clean shutdown allows a fresh `zd_rp_runtime_start`.

## 8. Per-app resource limits

`zd_rp_limits_set` installs a per-(runtime, app) limit record with explicit
ceilings for four resource classes: CPU ticks, memory bytes, handles and
sockets (`enum zd_rp_res_kind`). A **zero ceiling means unlimited** (matching
the kernel accounting convention). `zd_rp_limits_charge` rejects any charge
that would exceed the class ceiling with -28, counts it in
`stats.limits_exceeded`, and charges nothing; `zd_rp_limits_release` frees
capacity (clamped at zero). Unknown apps return -2 and invalid classes -22.
Records are bounded at `ZD_RP_MAX_LIMITS` (8).

## 9. Graphics translation cache

`struct zd_rp_gfx_entry` caches translated shader/blitter blobs keyed by a
bounded identity string (`ZD_RP_GFX_KEY_CAP` 16). `zd_rp_gfx_put` returns a
stable opaque `blob_id` per key and updates an existing key in place
(replacing bytes, not adding); an oversize blob (> `ZD_RP_GFX_CACHE_MAX_BYTES`
2 MiB), empty or oversized key, or zero bytes is refused. `zd_rp_gfx_get`
returns 1 hit (refreshing LRU recency) / 0 miss. The cache is bounded in both
slots (`ZD_RP_GFX_SLOTS` 16) and total bytes (2 MiB); the least recently used
entry is evicted on pressure (`stats.gfx_evictions`). `zd_rp_gfx_used`
reports live bytes and `zd_rp_gfx_clear` flushes the cache.

## 10. Filesystem mapping security

`zd_rp_fs_map` maps a guest path into the app's **own** scoped root:
`/data/android/data/<app>/...` for Android (with `/sdcard/...` folded to the
same app root and `/data/data/...` normalised the same way) and
`/data/compat/win/<app>/...` for Windows (`/C/...` folded into the app
root). Fail-closed checks reject with -22 and increment `stats.fs_rejected`:
any `..` component, any backslash `\`, any `:` (alternate data streams), a
triple slash, a relative path or an empty path. Raw device access
(`/dev/...`) is refused -3. An undersized output buffer returns -28.
`zd_rp_fs_within_app` re-verifies that a mapped path stays inside the named
app's root — with a **separator boundary**, so a sibling whose name shares a
prefix (`org.zeroos` vs `org.zeroos.calc`, `Note` vs `NoteApp`) is rejected.

## 11. Network mapping security

`zd_rp_net_map_register` accepts **only loopback** host mappings
(`127.0.0.1`); any LAN address, wildcard or other host returns -3 and
increments `stats.net_denied` — host services are never exposed to guest
runtimes. `zd_rp_net_connect` allows a guest connect only when the runtime +
host + guest port match an explicitly registered mapping; anything else
(unmapped port, other host, other runtime) returns -3 and is counted. Socket
classes are limited to loopback stream/datagram (classes 0 and 1); raw socket
classes (2+) return -38 (`zd_rp_net_socket_class`). The mapping table is
bounded at `ZD_RP_NET_SLOTS` (8); re-mapping the same guest port updates the
host port.

## 12. Runtime update compatibility

`zd_rp_runtime_declare` records a runtime version and API level and validates
it against the host API range (`ZD_RP_HOST_API_MIN` 30 ..
`ZD_RP_HOST_API_MAX` 36); a declaration outside the range or with an API level
outside its own min/max returns -22. `zd_rp_app_compatible` answers whether an
app targeting a given API can run: apps below the host floor keep working
through the compatibility floor, and apps above the current runtime API are
incompatible. `zd_rp_runtime_update` moves the runtime to a new version and
API level and is refused (-38, counted `update_rejected`) when the new level
is outside the declared host range, when the runtime was never declared (-16),
or when it would drop a feature an installed app already relies on (a matrix
row with a non-unsupported status at a guest API above the new level). An
accepted update is counted in `stats.updates`.

## 13. Versioned compatibility matrices

`zd_rp_matrix_add` records one explicit row: **(runtime, guest API, host API,
feature) -> support status** (UNSUPPORTED / PARTIAL / SUPPORTED), stamped with
the declared host version. Generic claims are structurally impossible: a row
missing the guest API, the host API, or the feature name, or naming a host
API outside the host range, is refused -22. Re-adding the same key updates
its status in place (no duplicates). `zd_rp_matrix_query` is an exact lookup
returning 1 (with the status) or 0; a generic query (zero guest API, empty
feature) returns -22. `zd_rp_matrix_find` returns the row and
`zd_rp_matrix_row_count` the populated count, bounded at `ZD_RP_MATRIX_SLOTS`
(24).

## 14. Evidence

- Tests: `userspace/desktop/tests/test_runtime_policy.c` (suite
  `runtime-operational-policy`, 12 cases: `test_rp_startup_cost`,
  `test_rp_dormancy`, `test_rp_process_isolation`,
  `test_rp_foreign_memory_permissions`, `test_rp_syscall_translation_boundary`,
  `test_rp_shutdown_cleanup`, `test_rp_per_app_limits`,
  `test_rp_graphics_cache`, `test_rp_filesystem_mapping`,
  `test_rp_network_mapping`, `test_rp_update_compatibility`,
  `test_rp_compatibility_matrices`), wired into
  `userspace/desktop/tests/test_main.c` via `zd_test_runtime_policy_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6f; boot milestone
  `tools/boot_milestones.txt` line `ZEROOS: runtime operational policy
  passed.`
- Guard: `tools/test_runtime_policy.py` (invariants over the core, tests,
  session exercise, boot milestone, docs and ledger), Makefile target
  `runtime-policy-test`.
