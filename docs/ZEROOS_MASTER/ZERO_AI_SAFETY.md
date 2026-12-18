# ZERO AI Safety / Agent Engineering (gap closure section W)

`userspace/desktop/include/zeroos/desktop/ai_safety.h` and
`userspace/desktop/src/ai_safety.c` are the policy layer between an AI plan and
any privileged action. The core is pure, freestanding (no libc) and
deterministic: the caller supplies every clock tick, capability mask and
content classification. It performs no I/O and executes no tool itself; it
decides whether a step may run and records why. The existing local AI broker
(`ai.c`) is unchanged: the safety core sits in front of it, it does not widen
or replace its grant semantics.

## 1. Model

* **Grants vs immutable capabilities.** `zd_ai_safety_grant` /
  `zd_ai_safety_revoke` are the user-side operations. `zd_ai_safety_lock_immutable`
  removes bits from the live grant set and blocks future grants of those bits:
  a system capability the AI cannot hold or hand itself.
* **Self-grant is always refused.** `zd_ai_safety_self_grant` returns
  `-ZD_EPERM` for any mask and increments `stats.self_grant_attempts`. It
  exists so an agent asking for authority has an auditable, failing path.
* **Planning is separated from execution.** `zd_ai_safety_plan` validates the
  requested capability mask against the current grants and builds a
  transaction; it executes nothing. `zd_ai_safety_execute` re-runs the whole
  authority check at execution time: emergency stop, transaction state,
  deadline, mask validity, immutable bits, the plan-time grant snapshot
  (stale authorization), the current grant mask, the domain allowlist, the
  tool allowlist, and destructive-action confirmation.
* **Asynchronous waits.** `zd_ai_safety_note_wait` records that a step waited;
  `zd_ai_safety_recheck` re-evaluates authority after the wait. A grant revoked
  while a step waited makes the authorization stale.
* **Stale authorization is sticky.** A grant-related denial at execution time
  (`NOT_GRANTED`, `IMMUTABLE`, `STALE_AUTHORIZATION`) retires the plan's
  authorization snapshot: re-granting does not silently revive the old plan, a
  fresh `plan()` is required. Policy/config denials (domain, tool, deadline,
  missing confirmation) leave the transaction replayable once policy is
  adjusted.
* **Destructive actions** carry `destructive = 1`; the first such step is
  refused with `ZD_AS_DENIED_CONFIRM_REQUIRED` until the user calls
  `zd_ai_safety_confirm` for that transaction id. Confirmation is bound to one
  transaction and is counted.
* **Transactions and rollback.** A transaction holds up to
  `ZD_AI_SAFETY_MAX_STEPS` (8) steps. `zd_ai_safety_rollback` undoes completed
  steps in reverse order through the injected `rollback` hook, then retires the
  transaction. A missing or failing hook returns `-ZD_EPERM`, increments
  `stats.rollback_failures`, and still retires the transaction (it is not left
  half-aborted). `zd_ai_safety_commit` retires a cleanly completed transaction;
  committing an aborted one returns `-ZD_ESTATE`.
* **Provenance / history.** Every plan, execution, denial and rollback appends
  a bounded ring entry (seq, txn id, action mask, tool, reason, tick, allowed,
  destructive, step) exposed newest-last through `zd_ai_safety_history`.
* **Secret redaction.** `zd_ai_safety_redact` copies text for model context
  replacing assigned values after `password`, `passwd`, `secret`, `token`,
  `apikey`, `api_key`, `authorization` and `bearer` (case-insensitive, `=` or
  `:` separator) with `***REDACTED***`; `Authorization: Bearer <token>` redacts
  the token as well. Key text is kept so the context still reads naturally.
* **Untrusted content and prompt injection.** `zd_ai_safety_check_content`
  classifies by source: only `ZD_AI_SRC_TRUSTED` may be admitted as an
  instruction. File, web, selection and model output is data. Content with
  prompt-injection markers (`ignore previous`, `disregard previous`,
  `you are now`, `system prompt`, `new instructions`, `override your`,
  `reveal the secret`, `print the password`, `exfiltrate`, `developer mode`,
  `act as root`, `grant yourself`) increments `stats.injection_hits` and is
  refused as an instruction. `zd_ai_safety_text_has_injection` is the pure
  classifier.
* **Tool allowlist.** Named tools must be on the allowlist
  (`zd_ai_safety_allow_tool`, max 8, duplicates idempotent, over-capacity
  `-ZD_ENOSPC`, bad name `-ZD_EINVAL`). An action with no tool name is an
  internal capability operation gated purely by its capability mask.
* **Network-domain allowlist.** `zd_ai_safety_set_network(0)` denies all
  network use. With network enabled, an action that wants the network must name
  a domain in the allowlist; matching is suffix-on-label-boundary
  (`api.example.com` allowed by `example.com`) and a look-alike such as
  `evil-example.com` is denied.
* **Limits.** `zd_ai_safety_set_max_chain` bounds autonomous steps per
  transaction (0 restores the default 4; over the bound is
  `ZD_AS_DENIED_CHAIN_LIMIT`). `deadline_tick` bounds wall time
  (`ZD_AS_DENIED_DEADLINE`). `zd_ai_safety_emergency_stop` refuses every plan
  and execution (`ZD_AS_DENIED_EMERGENCY_STOP`) until `emergency_clear`.

## 2. Reason-code contract

`zd_ai_safety_execute` and `zd_ai_safety_recheck` return `ZD_AS_OK` (0) or a
`ZD_AS_DENIED_*` reason from the `enum zd_ai_safety_reason` contract (stable
numeric values). Negative `-ZD_E*` errors are reserved for the planning,
confirmation, rollback, commit and allowlist APIs.

## 3. Where it runs

* Host tests: `userspace/desktop/tests/test_ai_safety.c` (13 tests in
  `zd_test_ai_safety_suite`, run by `make desktop-check` through
  `build/desktop-tests`):
  `test_immutable_capabilities`, `test_plan_and_execute_separation`,
  `test_async_wait_recheck`, `test_destructive_confirmation`,
  `test_rollback`, `test_provenance_history`, `test_secret_redaction`,
  `test_untrusted_content`, `test_tool_allowlist`, `test_domain_allowlist`,
  `test_limits_and_emergency_stop`, `test_confused_deputy_and_escalation`,
  `test_broker_integration`.
* Shutdown during an active action (gap closure AF):
  `zd_ai_safety_shutdown(struct zd_ai_safety *s, uint32_t *abandoned_out)`
  latches the emergency stop, retires every active transaction and rolls back
  its `ZD_AI_STEP_DONE` steps in reverse order through `ops.rollback` (marking
  `ZD_AI_STEP_ROLLBACK_FAILED` and returning `-ZD_EPERM` when the hook is
  missing or fails; the transactions are still retired), and reports the
  abandoned transaction count. Covered by `test_shutdown_during_active_action`
  in `userspace/desktop/tests/test_ai_safety.c` and by the Ring-3 session
  self-test, which shuts down a live transaction and then asserts a later
  execute returns `ZD_AS_DENIED_EMERGENCY_STOP`.
* Boot gate: the Ring-3 session (`userspace/session/session.c`, linked with
  `ai_safety.c` into `session_probe.elf`) exercises the freestanding core
  before reporting the boot milestone
  `ZEROOS: session ai safety policy passed.`
  (`tools/boot_milestones.txt`; the same marker appears in the session image).
* Certification: `tools/stage9_zero_ai_ecosystem_performance_cert.sh` requires
  the `zd_ai_safety_*` markers in the desktop tree and the linked symbols
  `zd_ai_safety_init`, `zd_ai_safety_plan`, `zd_ai_safety_execute`,
  `zd_ai_safety_rollback` in `build/desktop-tests`.
* Completion matrix: the `ZERO AI` row lists `ai_safety.c` as a source, the
  boot milestone above, `desktop-tests` and this document.

## 4. Not claimed

* The safety core is a policy/decision layer, not a sandboxing kernel facility:
  it is enforced by the caller that owns the injected execute/rollback hooks,
  and the Ring-3 desktop today wires it into the session policy self-test
  rather than gating a live agent loop.
* Injection detection is marker-based classification, not a trained model, and
  no fuzzing of the content classifier is claimed here.
* Guest-boot evidence for the new milestone is produced by CI only: this
  environment has no QEMU/GRUB/xorriso, so only build, host-test, cert-script
  and matrix gates were run locally.
