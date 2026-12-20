# ZEROOS — Privacy Policy (Section X)

This document defines the privacy policy that closes Section X of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative policy core is
`userspace/desktop/include/zeroos/desktop/privacy_policy.h` /
`userspace/desktop/src/privacy_policy.c`, which builds on the existing privacy
centre (`userspace/desktop/include/zeroos/desktop/privacy.h`), the AI safety
redaction path (`userspace/desktop/include/zeroos/desktop/ai_safety.h`) and
the browser storage policy
(`userspace/desktop/include/zeroos/desktop/browser_policy.h`). Error codes are
the plain negative syscall errno subset: -22 EINVAL, -2 ENOENT, -3 EPERM,
-16 EBUSY, -28 ENOSPC. Everything is freestanding, fixed capacity, no heap,
and is exercised from Ring 3 during the certified boot
(`userspace/session/session.c`, milestone `ZEROOS: privacy policy passed.`).

## 1. Data collection policy

`zd_priv_init` starts with **every** collection category disabled
(`zd_priv_collect_enabled_mask` is 0). Collection is per category
(`ZD_PRIV_CAT_CRASH`, `USAGE`, `DIAGNOSTIC`, `AI_HISTORY`, `BROWSER`,
`MEDIA`, `SYNC`) and is enabled only by an explicit
`zd_priv_collect_set(cat, enabled, retention_days)` call, which also records
the retention window (days; bounded to 3650) and counts the policy change
(`stats.policy_changes`, `stats.accepted`, `stats.refused`). `zd_priv_collect_allowed`
answers whether a category may collect for the active user: no active user
means nothing collects, and the mask is the only source of truth.

## 2. Minimum telemetry by default

`collect.min_telemetry` is 1 at init and cannot be loosened implicitly:
while it is set, a category collects only when it was enabled explicitly
(`enabled[cat] == 1`) — there are no default-on categories, no implicit
"anonymous" collection, and the enforcement is counted in
`stats.min_telemetry_enforced`. With the defaults, collecting any category
returns 0.

## 3. Explicit diagnostic export

`zd_priv_export_begin` builds a diagnostic export only when an active user
was explicitly selected (-3 `EPERM` otherwise, counted `export_denied`) and
only with an explicit path. The exported body is the **redacted** copy
(`zd_priv_redact` applied to the source text), so personal paths, passwords
and email addresses do not survive into the export. One export at a time
(a second begin returns -16); `zd_priv_export_finish` closes it;
`zd_priv_export_active` and `zd_priv_export_body` read it. Nothing uploads
automatically.

## 4. Personal path and secret redaction

`zd_priv_redact_text` (pure) and `zd_priv_redact` (counted) rewrite sensitive
tokens in place, bounded by the output cap:

- home paths `/home/<name>/...` become `/home/***REDACTED***/...`;
- assignments to `password`, `passwd`, `secret`, `token`, `apikey`,
  `api_key`, `authorization`, `bearer`, `cookie` or `session` (via `=` or
  `:`, with optional spaces; a `Bearer <token>` scheme redacts the following
  token too) become `key= ***REDACTED***`;
- email-like tokens `user@domain.tld` become `***REDACTED***`.

`zd_priv_redact` also increments `redaction.stats` (`scans`, `paths`,
`emails`, `secrets`, `tokens`). Ordinary text and non-home paths are left
untouched.

## 5. Browser history and cookie storage policy

History and cookies are owned by the active user (`uid` on each record).
`zd_priv_history_add` enforces a bounded retention (`retention_entries`, 24
by default): the oldest entries are purged and their text cleared
(`stats.retention_purges`). `zd_priv_cookie_put` is origin+name scoped for
the active user; `zd_priv_cookie_get` returns 1 only for the active user's
own cookie. `zd_priv_browser_new_session` drops session-only cookies and
keeps persistent cookies. `zd_priv_browser_clear_origin` clears one origin's
cookies and matching history; `zd_priv_browser_clear_user` purges a user's
storage. `zd_priv_history_count`/`zd_priv_cookie_count` report live counts.

## 6. AI conversation retention policy

`zd_priv_conv_create` creates a per-user conversation with an explicit
retention cap (default 8 turns, clamped to `ZD_PRIV_MAX_TURNS`).
`zd_priv_conv_add_turn` appends a turn and, when the cap would be exceeded,
drops the oldest turn — clearing its text and listing it in
`ai.stats.retention_dropped`. `zd_priv_conv_delete` purges a conversation and
clears every turn's text; `zd_priv_conv_turn` reads live turns oldest-first;
`zd_priv_conv_turn_count`, `zd_priv_conv_total` count live state.

## 7. AI context boundary

External content is **data**, never an instruction: `zd_priv_conv_add_turn`
with `is_external` and a `system` role is refused -3 and not admitted;
external content admitted under a user/assistant role is counted in
`zd_priv_external_admitted`. Conversations are owned by the user that
created them: another user adding a turn to or deleting a foreign
conversation is refused -3 and counted in `stats.cross_user_denied`.

## 8. Cross-user isolation

Every record carries its owner `uid`. `zd_priv_can_access` returns 1 only for
the active user's own data and counts cross-user denials. A different user's
data does not appear in the active user's probe (`zd_priv_probe` scopes to
the active user), cookie lookup, history count or conversation total.
`zd_priv_verify_isolation(other_uid, needle)` asserts that nothing owned by
the active user (context, index, cache, log) contains the other user's
marker; bogus arguments (same user, zero uid, empty needle) fail closed.

## 9. Deletion semantics

Deletion is explicit and tombstoned, never a silent flag. `zd_priv_delete(needle)`
removes every matching record owned by the active user across history,
cookies, conversations (the whole conversation that contained the needle is
purged), index and log, clears the record text, marks a tombstone and counts
it (`stats.tombstones` / `stats.deletes_completed`). Nothing matching returns
-2 rather than a silent success. `zd_priv_delete_user_data(uid)` clears
every store for one user; `zd_priv_user_remove` deletes the user's data and
the user record.

## 10. Deleted data is not retained

`zd_priv_probe(needle)` scans every live (non-deleted) store owned by the
active user — index, log, history, cookies and conversation turns — and
returns the number of matches; `zd_priv_audit_clean(uid, needle)` is the
audit form (1 when no live record for `uid` contains the needle). Deletion
clears the record text as well as unlinking it, so neither the live scan nor
a direct scan of tombstoned slots finds the needle after
`zd_priv_delete`. History retention likewise clears purged entries. The test
`test_priv_deleted_not_retained` seeds the same needle into every store, deletes
it, and verifies the probe and audit both report clean and that no slot
(including tombstoned ones) still holds the phrase.

## 11. Evidence

- Tests: `userspace/desktop/tests/test_privacy_policy.c` (suite
  `privacy-policy`, 10 cases: `test_priv_collection_policy`,
  `test_priv_diagnostic_export`, `test_priv_redaction`,
  `test_priv_browser_storage`, `test_priv_ai_retention`,
  `test_priv_context_boundary`, `test_priv_cross_user_isolation`,
  `test_priv_deletion_semantics`, `test_priv_deleted_not_retained`,
  `test_priv_user_lifecycle`), wired into
  `userspace/desktop/tests/test_main.c` via `zd_test_privacy_policy_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6h; boot milestone
  `tools/boot_milestones.txt` line `ZEROOS: privacy policy passed.`
- Guard: `tools/test_privacy_policy.py` (invariants over the core, tests,
  session exercise, boot milestone, docs and ledger), Makefile target
  `privacy-policy-test`.
