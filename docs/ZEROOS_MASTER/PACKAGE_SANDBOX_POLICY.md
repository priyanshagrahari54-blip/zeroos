# ZEROOS — Package / Application Sandbox Policy (Section S)

This document defines the package and application-sandbox policy that closes
Section S of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative policy core is
`userspace/desktop/include/zeroos/desktop/pkg_policy.h` /
`userspace/desktop/src/pkg_policy.c`, which builds on the existing package
manager (`userspace/desktop/include/zeroos/desktop/package.h` /
`userspace/desktop/src/package.c`) and the sandbox profile core
(`userspace/desktop/include/zeroos/desktop/sandbox.h` /
`userspace/desktop/src/sandbox.c`). Error codes use the package manager's
syscall-errno subset: -22 EINVAL, -2 ENOENT, -3 EPERM (denied privilege),
-16 EBUSY, -28 ENOSPC. Everything is freestanding and exercised from Ring 3
during the certified boot (`userspace/session/session.c`, milestone
`ZEROOS: session package and sandbox policy passed.`).

## 1. Package identity

A package identity (`struct zd_pp_identity`) is **name + publisher + version +
version code + artifact digest**. `zd_pp_identity_valid` rejects an empty
name/publisher, a path separator or control byte in the name, a zero version
code, a 0.0.0 version, or an all-zero digest. `zd_pp_identity_same_app` matches
name + publisher only (the same application across versions);
`zd_pp_identity_equal` requires every field including the digest.
`zd_pp_install_dir` derives the immutable install root
`/opt/zeroos/<name>/<version>`; `zd_pp_data_dir` derives the writable root
`/home/user/.local/share/<name>`.

## 2. Version comparison

`zd_pp_version_parse` accepts exactly `MAJOR.MINOR.PATCH` with decimal numeric
components (each at most 6 digits) and rejects anything else with -22 —
missing parts, extra parts, non-digits, spaces, signs. Comparison
(`zd_pp_version_compare`) is numeric tuple order (major, minor, patch), so
`1.10.0 > 1.9.0`; equality returns 0.

## 3. Dependency constraints

`struct zd_pp_dependency` carries a dependency kind and a constraint:
`ZD_PP_CONSTRAINT_ANY`, `EQ`, `GE`, or `LE` against a `struct zd_pp_version`.
`zd_pp_constraint_satisfied` evaluates it (unknown operator fails closed).
`zd_pp_verify_dependencies` checks every dependency against the installed view
and fills `struct zd_pp_dep_result`: `required_satisfied`, `required_missing`,
`constraint_failures`, `optional_installed`, `optional_absent`,
`optional_mismatched`, and the first failing name. A required dependency that
is missing or outside its constraint fails with -2; malformed names and
over-capacity lists fail with -22.

## 4. Optional dependencies

A dependency of kind `ZD_PP_DEP_OPTIONAL` is legal when absent
(`optional_absent++`, no failure). When installed, it is counted in
`optional_installed`; if it is installed but outside the constraint the
result is reported in `optional_mismatched` and the verification still
succeeds. Optional dependencies never turn into required ones.

## 5. Conflicts and replacements

`struct zd_pp_relation` is either `ZD_PP_RELATION_CONFLICT` or
`ZD_PP_RELATION_REPLACES`. `zd_pp_check_relations` returns -16 (-EBUSY) with
`first_conflict` when an installed application conflicts; replacements are
always listed in `replace_names`/`replacements` (an absent replacement target
is still a declaration, not a conflict). Unknown relation kinds and malformed
names fail with -22.

## 6. Per-app writable data directory

Every application has exactly one writable root returned by
`zd_pp_data_dir`: `/home/user/.local/share/<app>`. The install root
(`zd_pp_install_dir`) is never writable. `zd_pp_path_writable` returns 1 only
for paths inside the application's own data directory.

## 7. Executable/resource separation

`zd_pp_classify_path` classifies a path for a given application:

- `ZD_PP_PATH_EXEC` — `/opt/zeroos/<app>/<version>/bin/...`;
- `ZD_PP_PATH_RESOURCE` — any other file in the immutable install tree;
- `ZD_PP_PATH_DATA` — inside `/home/user/.local/share/<app>/...`;
- `ZD_PP_PATH_FORBIDDEN` — everything else (another app's tree, `/etc`,
  relative paths, any path containing `..`, or the bare install root).

Read-only install tree and writable data directory are therefore separated
by construction and enforced at classification time.

## 8. Application permissions

`struct zd_pkg_policy` tracks `requested_permissions` and
`granted_permissions` per installed application across twelve permissions
(camera, microphone, location, files, network, notifications, bluetooth, USB,
autostart, print, contacts, clipboard). Registration (`zd_pp_install_app`,
`zd_pp_install_finish`) records the request but grants nothing — default
deny. `zd_pp_permission_grant` grants only a requested permission; any
attempt to grant a permission the app did not request is denied with -3
(-EPERM) and counted in `stats.permissions_denied`. Revocation always
succeeds. `zd_pp_permission_check` and `zd_pp_granted_permissions` report the
live state; unknown apps and out-of-range permission indices return 0.

## 9. Uninstall cleanup

`zd_pp_uninstall` removes the application record, clears requested and
granted permissions, purges every package-cache entry owned by the app and
decrements the cache byte total. The data directory is removed when
`remove_data` is non-zero (`stats.data_removed`); otherwise, if data is
present, it becomes an orphan (see §10). Uninstalling an unknown app returns
-2.

## 10. Orphaned data policy

Orphaned data is retained for a bounded grace period
(`ZD_PP_ORPHAN_GRACE_NS`, 30 days) rather than deleted silently. Reinstalling
an application with the same name re-attaches its orphan data
(`stats.orphans_reattached`) instead of losing it. `zd_pp_orphan_sweep`
removes entries at or beyond the grace period and reports the count; before
the grace period nothing is swept. The orphan table is bounded
(`ZD_PP_MAX_ORPHANS`); the oldest entry is replaced when full.

## 11. Package cache garbage collection

`struct zd_pkg_policy` holds a bounded cache (`ZD_PP_CACHE_SLOTS`, default
budget `ZD_PP_DEFAULT_CACHE_BUDGET`, default max age
`ZD_PP_DEFAULT_CACHE_MAX_AGE_NS`). `zd_pp_cache_put` refuses entries larger
than the whole budget (-28, `stats.cache_refusals`), replaces same-key entries
in place, and LRU-evicts until the byte budget and slot count permit the new
entry. `zd_pp_cache_get` refreshes the LRU stamp on a hit.
`zd_pp_cache_gc` expires entries older than the maximum age and LRU-evicts
while over budget, reporting bytes freed. `zd_pp_cache_purge_owner` drops one
owner's entries. Cache bytes never exceed the budget.

## 12. Package scripts cannot gain unintended privilege

`zd_pp_script_authorize` evaluates a script's requested privilege mask against
its declared mask and a fixed unprivileged allow-list
(`ZD_PP_SCRIPT_ALLOWED_MASK`: write to own data, read own resources, run own
binaries). Any requested bit outside the allow-list — network, read user
files, root, setuid, kernel module, write system, elevate — or any bit that
was not declared denies the **entire** script with -3 (-EPERM,
`stats.script_denied`); there is no partial grant and no way to acquire an
undeclared privilege. `zd_pp_script_tick` refuses to run scripts outside a
package transaction (-3) and enforces the per-install tick ceiling
(ZD_PP_MAX_SCRIPT_TICKS) with -16.

## 13. Install-time resource limits

Fixed ceilings bound every install: `ZD_PP_MAX_INSTALL_BYTES` (256 MiB),
`ZD_PP_MAX_INSTALL_FILES` (4096), and `ZD_PP_MAX_SCRIPT_TICKS` (100).
`zd_pp_check_install_limits` rejects zero or over-ceiling payload requests
with -28 and counts `stats.limits_rejected`. `zd_pp_install_begin` allows one
transaction at a time (-16 if busy), rejects already-installed names (-16),
and records the identity and requested permissions.
`zd_pp_install_account` accumulates bytes/files and aborts the transaction
with -28 the moment either ceiling would be exceeded. `zd_pp_install_finish`
commits the app record (permissions requested, none granted);
`zd_pp_install_abort` discards the transaction. The install table is bounded
(`ZD_PP_MAX_APPS`) and returns -28 when full.

## 14. Verification

Host tests (`make desktop-check`):

| Area | Test |
| --- | --- |
| identity | `test_pkg_policy.c::test_package_identity` |
| version parse/compare | `test_pkg_policy.c::test_version_parsing_and_comparison` |
| dependencies + optional | `test_pkg_policy.c::test_dependency_constraints_and_optional` |
| conflicts/replacements | `test_pkg_policy.c::test_conflicts_and_replacements` |
| path separation | `test_pkg_policy.c::test_paths_and_executable_separation` |
| permissions + uninstall | `test_pkg_policy.c::test_permissions_and_uninstall` |
| orphans | `test_pkg_policy.c::test_orphan_grace_and_sweep` |
| cache GC | `test_pkg_policy.c::test_cache_gc_bounds` |
| script privilege | `test_pkg_policy.c::test_script_privilege_denial` |
| install limits/tx | `test_pkg_policy.c::test_install_limits_and_transaction` |

Ring-3 boot exercise: step 6d in `userspace/session/session.c` prints
`ZEROOS: session package and sandbox policy passed.` (milestone 141 in
`tools/boot_milestones.txt`). Guard:
`python3 tools/test_package_sandbox_policy.py` (`make
package-sandbox-policy-test`, run in CI).

## 15. Limitations

- The policy core is the authority for decisions; the session's package
  manager integration uses the same `package.h` transaction engine for
  artifact/staging/rollback and `pkg_policy.h` for the Section S policy
  questions. The on-target integration point remains the Ring-3 shell; the
  core is exercised from Ring 3 and the host suite.
- Constraint ranges are expressed as single `EQ`/`GE`/`LE`/`ANY` comparisons;
  compound ranges are represented by multiple dependency entries on the same
  name (each checked independently).
- Signature and trust-store verification is enforced by the existing
  `trust.h`/`package.h` path; `pkg_policy.h` is the policy layer above it and
  does not duplicate cryptography.
- `zd_pp_install_finish` records the transaction's identity (the digest
  supplied at `zd_pp_install_begin`); the artifact digest for repository
  installs is verified by the package manager before staging.
