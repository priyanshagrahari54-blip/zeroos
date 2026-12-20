# Stage 6 — Identity, Sessions and Capability Gating

This document records the identity / access-control spine added in Stage 6:
what it enforces, which files own it, how it is tested, and what is *not*
claimed.

## 1. Layers

| Layer | Files | Responsibility |
| --- | --- | --- |
| Pure policy core | `kernel/access_core.{h,c}` | Credentials, file-access rule, password records + KDF, authentication with lockout, session state machine, shutdown phase table. No I/O, deterministic, host-tested. |
| Kernel glue | `kernel/access.{h,c}` | Session table under one IRQ-saving spinlock, per-process session binding, capability checks, cross-identity grant policy, release-on-reap. |
| Shutdown orchestrator | `kernel/shutdown.{h,c}` | Maps the 8-phase order onto real kernel steps (refuse work, bounded drain, barrier flush, socket close, display stop, capability revoke). |
| Syscall ABI | `kernel/syscall.h`, `userspace/include/zeroos/syscall.h`, `kernel/syscall.c` | `ZEROOS_SYS_SESSION_OPEN/CTL/INFO` (63-65), `ZEROOS_ABI_FEATURE_SESSION`, and capability gates on IPC/shmem/socket/filesystem syscalls. |
| Ring-3 certification | `userspace/session/session.c` §11 | End-to-end login, capability denial, lock/unlock, revocation on lock/logout. |
| Host test | `tests/access_core_test.c` | 213 explicit checks over the pure core (valid, boundary and malformed inputs). |

## 2. Identity model

* Every process has `uid` and `gid` on `struct process`, inherited from its
  parent at creation (`process_create`); root (uid 0) is the only identity
  that may set another process's credentials or open a session for another
  uid. `zeroos_cred_set` performs a one-way downgrade (`root -> non-root`
  only) and `zeroos_cred_is_root` is the single root predicate.
* A process may be **unbound** (no login session: kernel/boot services and
  certification probes) or **bound** to exactly one session slot plus the
  generation it was opened with. Unbound processes retain the kernel's
  historical unrestricted behaviour; binding a session makes every
  capability check enforce that session's mask. Rebinding and forged/stale
  handles are refused.

## 3. Password records and authentication

* Record layout: 64 bytes, magic `ZAUT-v1\0`, 16-byte salt, big-endian
  32-bit iteration count, 32-byte derived hash, 4 reserved zero bytes.
* KDF: iterated salted SHA-256 built on `zeroos_sha256`
  (`kernel/verify_core.c`). Default 1024 iterations, hard bounds 1..100000.
* Verification is constant-time and fails closed: a record that is short,
  mis-magiced, non-zero in the reserved bytes or outside the iteration
  bounds returns an error rather than "not matched" being treated as "bad
  password".
* Account database: 8 accounts, names up to 32 printable bytes, per-account
  failure counter and lockout after 5 failures for 30 ticks
  (`zeroos_access_userdb_*`). The database is kernel-side only and lives in
  kernel memory; it is not persisted to a filesystem across reboot.

### 3.1 Lost-credential recovery (gap closure J)

The one defined recovery path for a lost password is the out-of-band,
root-only record reset `zeroos_access_userdb_recover_password(db, actor_uid,
name, record, &account)` in `kernel/access_core.c`:

* Fail-closed on the actor: `actor_uid` must be 0, so the account owner (and
  any other non-root process) is refused with `ZEROOS_ACCESS_EPERM` before
  any account state is touched.
* Fail-closed on the input: the replacement record must decode cleanly
  through `zeroos_access_password_decode` (magic, iteration bounds, reserved
  tail); a malformed record is `ZEROOS_ACCESS_EINVAL` and changes nothing.
* An unknown account is `ZEROOS_ACCESS_ENOENT`; a NULL database or record is
  `ZEROOS_ACCESS_EINVAL`.
* On success it replaces the stored record, re-enables authentication, clears
  the failure counter and any active lockout window (a locked account is not
  left unreachable after the reset), and increments `recovery_resets` so the
  event is observable. The replacement credential works immediately, even
  inside the pre-reset lockout window; the old password stops working.

The reset is kernel-side only today: `zeroos_access_userdb_recover_password`
is not exposed through a syscall, so the Stage 6.7 recovery environment
(`userspace/desktop/src/recovery.c`, which runs root-identity) cannot call it
directly yet; the syscall surface for an operator UI is a follow-on. There is
no self-service "forgot password" bypass from the login path by design — the
reset is an administrator action, never a login-time shortcut.

## 4. Session lifecycle and capabilities

States: `FREE -> ACTIVE <-> LOCKED`, `ACTIVE -> LOGGED_OUT` (terminal).
Capability classes: `FILES`, `IPC`, `NET`, `DISPLAY`, `POWER` (`ALL` = union).

* `ZEROOS_SYS_SESSION_OPEN(name, uid, gid, caps, &handle)` binds the calling
  process to a fresh session and returns a generation-tagged handle.
* `ZEROOS_SYS_SESSION_CTL(handle, action)` with `LOCK`, `UNLOCK`, `LOGOUT`
  and `DETACH`. Only the process that opened the session (`session_owner`)
  may control it; a child that inherited the binding is gated by the session
  but cannot lock, log out or detach it, and its teardown does not release
  the parent's session. Lock and logout revoke every delegated
  IPC/shared-memory handle the process holds (`access_revoke_process_caps`).
  Unlock restores the granted mask but does not resurrect a revoked handle:
  a handle identity is never reused. `DETACH` is root-only and valid only
  once the session is LOGGED_OUT with zero capabilities; it releases the
  binding back to the unbound kernel identity (so a boot service that
  certified the login path can keep running) and can never restore a
  capability.
* `ZEROOS_SYS_SESSION_INFO(&info)` reports the binding (`bound`, state, uid,
  gid, granted mask, effective mask, handle); unbound processes report
  `bound = 0`.
* **Fast user switching (gap closure J).** At most one ACTIVE session owns
  the console: the unique ACTIVE session whose granted mask includes
  `ZEROOS_SESSION_CAP_DISPLAY` (`zeroos_session_console_slot()` in
  `kernel/access_core.c`). A second DISPLAY session opened while another owns
  the console is admitted into the table but starts `LOCKED` (live,
  authenticated, zero effective capabilities), and `UNLOCK` refuses it with
  `-EPERM` while the console is owned. `ZEROOS_SYS_SESSION_CTL(handle,
  ZEROOS_SESSION_ACTION_SWITCH)` (action 4, also accepted as an ABI feature
  bit `ZEROOS_ABI_FEATURE_SESSION_SWITCH`, ABI minor 4) brings the calling
  session owner's session to the console: the outgoing owner stays live and
  keeps its identity but is locked (effective mask zero, delegated
  IPC/shared-memory handles revoked by `access_revoke_slot_holders()`), and
  the target becomes ACTIVE. Both directions need no re-authentication and
  add no capability. A logged-out session or one without a DISPLAY grant is
  refused as a switch target (`-EINVAL`); a forged handle is `-EBADF`.
  Logging out the console owner releases the console; a subsequent UNLOCK or
  switch of another DISPLAY session, or a fresh DISPLAY login, becomes the
  console owner.
* Gate points: `access_session_cap()` is checked by the IPC channel/grant/send
  path, shared-memory create/grant/map, the UDP socket syscalls (`NET`) and
  the filesystem dispatch (`FILES`, except `GETCRED`/`SETCRED`).
* On process teardown (reap or aborted create) `access_process_release()`
  revokes and logs out the bound session and clears the binding fields.

## 5. Cross-identity IPC/shared-memory policy

* `access_check_ipc_grant(owner, target)` allows same-uid grants and refuses
  cross-uid grants with `-ZEROOS_EPERM` (confused-deputy defence). It is
  called by `IPC_GRANT` and `SHM_GRANT` before the capability is created.
* `access_check_manage(actor, target)` lets root manage any process and lets a
  user manage only processes of its own uid.
* Denials increment `access_denied_count()`.
* **Peer identity (Section K):** `ipc_send_timeout()` stamps every queued
  message with the sender's `pid`, process `generation`, `uid`, `gid` and a
  monotonic kernel `sequence` from the sending process record under
  `ipc_lock`; userspace never supplies it. `ZEROOS_SYS_IPC_PEER_INFO` (66,
  feature bit `ZEROOS_ABI_FEATURE_IPC_PEER`) returns the authenticated sender
  of the next queued message for a handle that holds RECV (`-EBADF` for a
  foreign owner, `-EAGAIN` on an empty queue). `struct zeroos_ipc_sender_info`
  is 32 bytes and gated by `abi_consistency.py`.

## 5a. Privileged-service exposure (Section K)

A process bound to a login session is gated per capability class at the
syscall boundary (`access_session_cap`); an unbound kernel/boot process keeps
its historical unrestricted behaviour (`session_slot < 0` returns 0).

| Syscall | Required session capability |
| --- | --- |
| `IPC_CREATE/GRANT/SEND/RECEIVE/CLOSE`, `PIPE_*`, `EVENT_*`, `IPC_PEER_INFO` | `IPC` |
| `SHM_CREATE/GRANT/MAP` | `IPC` |
| `SOCKET_BIND/SEND/RECEIVE/CLOSE` | `NET` |
| `OPEN`/`CLOSE`/`READ`/`WRITE`/`STAT`/`MMAP`/… (filesystem dispatch; `GETCRED`/`SETCRED` exempt) | `FILES` |
| `DISPLAY_INFO`, `DISPLAY_PRESENT`, `INPUT_POLL`, `INPUT_WAIT` | `DISPLAY` |
| `POWER` transition (also requires uid 0; `STATUS` query stays unprivileged) | `POWER` |

`PCI_LIST`, `RANDOM`, `CLOCK`, `GETPID/GETTID/YIELD`, `WAIT`, `SPAWN`,
`EXIT` and `SESSION_*` are unprivileged or self-scoped. A privileged service
(a display compositor, a power daemon) therefore requests only the
capability class it needs in its session, and losing the session (lock or
logout) removes that exposure immediately.

## 6. Filesystem credentials

`kernel/storage/fsyscall.c` already builds `struct vfs_cred` from
`process->uid/gid`; `vfs_permission` applies owner/group/other with root
bypass, `vfs_chmod` is owner-or-root and `vfs_chown` is root-only. The pure
core mirrors that rule set in `zeroos_access_check`, bounds symlink hops in
`zeroos_access_follow_symlink`, and sanitises creation modes
(`zeroos_access_sanitize_mode` strips setuid/setgid for non-root while
keeping the sticky bit).

## 7. Shutdown ordering (gap-closure AF)

`kernel/shutdown.c` implements the fixed order defined in
`kernel/access_core.h`:

1. **STOP_NEW_WORK** — set the refusal flag (blocks new session opens).
2. **DRAIN_WORKERS** — bounded 5-tick wait for every block device to report
   idle (`block_idle() == 0` counts a busy device), draining VFS/fsyscall
   deferred queues.
3. **CANCEL_TIMERS** — confirm no periodic work remains armed.
4. **FLUSH_STORAGE** — page-cache sync, `vfs_sync_clean_all()`, per-device
   `block_flush` barrier, `nvme_shutdown_all()`. If a device is still busy
   after the drain window, the phase escalates instead of blocking forever on
   a synchronous barrier behind an in-flight request.
5. **CLOSE_NETWORK** — close every live owner's UDP sockets through the
   socket bridge.
6. **STOP_DISPLAY** — record the in-flight scanout presents
   (`fb_presents_in_flight()`) and stop presentation (`fb_stop_presentation()`;
   admission goes through `display_present_admissible()` in
   `kernel/display_core.c`).
7. **REVOKE_CAPS** — record queued IPC messages (`ipc_pending_messages()`)
   and revoke IPC and shmem capability tables for every live process.
8. **POWER_OFF** — the caller's ACPI S5/reset plan.

A phase reports OK / AGAIN / FAIL; attempts are counted per phase (reset on
OK), and after `max_attempts` (3) the core records the phase as forced,
increments `escalations`, and the remaining mandatory phases still run.
`power_shutdown()` invokes `shutdown_prepare()` before issuing the power
plan, which emits one consolidated line:

    ZEROOS: shutdown active-work quiesced: phases=8 escalations=N io_abandoned=N ipc_abandoned=N gpu_abandoned=N caps_revoked=N.

### 7.1 Reboot during active work (section AF)

`kernel/shutdown_core.{h,c}` is the pure active-work model: four classes
(I/O, IPC, AI, GPU) each owned by a fixed phase, new work refused once the
transition starts (internal flush I/O still admitted), a class retired at its
phase, and `phase_run()` returning the summed abandoned count. Its
deterministic self-test runs at boot and the milestone
`ZEROOS: shutdown active-work core self-test passed.` is a boot gate.

The live path grounds each class:

* **I/O** — `shutdown_flush_storage()` escalates on a busy device and records
  `io_abandoned`.
* **IPC** — `shutdown_revoke_caps()` records `ipc_abandoned` from
  `ipc_pending_messages()` before dropping handles.
* **GPU** — `DISPLAY_PRESENT` brackets its pixel copies with
  `fb_present_enter()`/`fb_present_leave()`; `STOP_DISPLAY` records
  `gpu_abandoned` and refuses further presents.
* **AI** — there is no kernel-side AI-action subsystem; the live transaction
  lives in the Ring-3 AI safety core. `zd_ai_safety_shutdown()` (in
  `userspace/desktop/src/ai_safety.c`) latches the emergency stop, retires the
  active transaction and rolls back its completed steps in reverse order
  (returning `-ZD_EPERM` when rollback fails). The Ring-3 session self-test
  calls it on a live transaction before reporting its milestone.

The guest gate for the whole scenario is `ZEROOS_TEST_REBOOT_ACTIVE`
(`make iso-reboot-active` + `tools/reboot_active_test.sh`): after every
certification milestone the kernel monitor arms one active I/O request on a
paused ramdisk, one undelivered IPC message and one in-flight scanout present,
runs `shutdown_prepare()`, verifies the abandoned-work report, and requests a
real platform reset inside a `-no-reboot` QEMU. QEMU exiting by itself is the
pass condition; a timeout (the reset plan was never issued) fails the gate.

## 8. Evidence

* `tests/access_core_test.c` — 213 checks (compiled and run inline by
  `make hardware-core-test`, which builds `$(BUILD)/access-core-test`; the
  same binary is required by `tools/stage6_security_update_recovery_cert.sh`).
* `tests/shutdown_activity_test.c` — 130 checks (`make shutdown-activity-test`,
  in `make check:` and CI): all four active-work classes, the fixed phase per
  class, internal-versus-external admission after refusal, out-of-order
  phases retiring nothing, summed abandoned counts for REVOKE_CAPS (IPC + AI),
  fail-closed edges, and the core self-test.
* `tests/display_core_test.c` asserts `display_present_admissible()` refuses a
  scanout present once presentation is stopped.
* `userspace/desktop/tests/test_ai_safety.c` `test_shutdown_during_active_action`
  and the Ring-3 session self-test cover `zd_ai_safety_shutdown()`.
* `tools/test_reboot_active_gate_fail_closed.py` pins the reboot-during-active
  work gate (timeout fails, zero abandoned work fails, evidence must be
  ordered, the reset plan must be the final serial line).
* `tests/access_kernel_policy_test.c` — 9 checks: compiles `kernel/access.c`
  against minimal stubs and runs `access_system_init()` (the exact boot-path
  entry point that fails closed and panics the kernel), so the policy
  self-test is a local gate rather than only a QEMU-boot gate. This caught a
  real self-test bug (a reused `handle` variable) that only CI's boot gate
  had flagged.
* `kernel/access.c` — `access_kernel_policy_self_test()` runs at boot and in
  `access_debug_validate()`: cross-identity grant policy, session binding,
  gating, lock/unlock/logout, forged handles, release-on-teardown.
* Boot milestones (`tools/boot_milestones.txt`):
  `ZEROOS: shutdown active-work core self-test passed.`,
  `ZEROOS: access-control core self-test passed.` and
  `ZEROOS: session identity and capability gating passed.`
* `tools/stage6_security_update_recovery_cert.sh` asserts the markers,
  linked symbols (`access_system_init`, `access_session_open`,
  `access_session_ctl`, `access_check_ipc_grant`,
  `zeroos_access_authenticate`, `zeroos_shutdown_init`, `shutdown_prepare`)
  and the `access-core-test` binary.
* `tools/completion_matrix.py` Security row derives its sources, linked
  symbols, boot-gate milestones and host tests from the built tree.

## 9. Not claimed

* The account database is not persisted across reboot; there is no
  password-management UI yet. The lost-credential recovery path is the
  root-only record reset in §3.1 (host-tested and in the boot self-test);
  the desktop recovery environment is its operator surface, but there is no
  dedicated UI dialog for it.
* The Ring-3 desktop `/bin/login` user experience is not productised: the
  certification proves the syscall ABI and enforcement, not a graphical
  login screen.
* Fast user switching is implemented and tested at the kernel session level
  (§4, `tests/access_core_test.c`, `access_kernel_policy_self_test()` and the
  Ring-3 `SWITCH` path in `userspace/session/session.c` §11): one console
  owner at a time, concurrent live sessions, switch without re-auth. There is
  no graphical user-picker UI yet (the `SWITCH` syscall is the mechanism).
* Per-message peer identity stamping and IPC state-machine fuzzing are closed
  by `tests/ipc_fuzz_test.c` and §5 above; filesystem parser fuzzing remains
  open under gap closure L.
* Guest-boot evidence for the two new milestones is produced by CI only; in
  this environment there is no QEMU/GRUB/xorriso, so only the build,
  host-test, ABI-consistency, cert-script and matrix gates were run locally.
