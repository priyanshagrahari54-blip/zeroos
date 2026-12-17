#!/usr/bin/env python3
"""Source-contract guard for the Stage 6 package lifecycle.

The Stage 6 certification script greps marker names and runs host binaries.
This guard pins the behavioral promises the host tests rely on so the
implementation cannot regress to a no-op:

  * `zd_pkg_install` must fail closed when no trusted digest is presented;
  * a digest mismatch must quarantine the repository record and bump
    `verification_failures`, and a quarantined record must refuse staging
    until `zd_pkg_quarantine_lift` presents the matching trusted digest;
  * `zd_pkg_rollback` must restore a cached record and mutate accounting only
    after every validation passes;
  * the offline cache must be bounded, accounted in `offline_cache_bytes`,
    and purged on removal;
  * `zd_pkg_stage` / `zd_pkg_commit` / `zd_pkg_abort` must be distinct
    primitives with in-flight exclusivity and token validation.

Run: python3 tools/test_package_lifecycle_cert.py
"""

from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
HEADER = (ROOT / "userspace/desktop/include/zeroos/desktop/package.h").read_text()
SOURCE = (ROOT / "userspace/desktop/src/package.c").read_text()
TESTS = (ROOT / "userspace/desktop/tests/test_package.c").read_text()
CERT = (ROOT / "tools/stage6_security_update_recovery_cert.sh").read_text()
MATRIX = (ROOT / "tools/completion_matrix.py").read_text()


def body(source: str, signature: str, next_signature: str) -> str:
    start = source.index(signature)
    end = source.index(next_signature, start)
    return source[start:end]


# ---- Header contract -------------------------------------------------------

for symbol in (
    "int zd_pkg_stage(struct zd_pkg_manager *pm, const char *name,",
    "int zd_pkg_commit(struct zd_pkg_manager *pm, uint32_t tx_id);",
    "int zd_pkg_abort(struct zd_pkg_manager *pm, uint32_t tx_id);",
    "int zd_pkg_tx_active(const struct zd_pkg_manager *pm, uint32_t *tx_id);",
    "int zd_pkg_quarantine_lift(struct zd_pkg_manager *pm, const char *name,",
):
    assert symbol in HEADER, f"package.h missing contract symbol: {symbol}"

for field in ("struct zd_pkg_cache_entry cache[",
              "struct zd_pkg_transaction tx;",
              "uint32_t offline_cache_bytes;",
              "uint32_t rollback_failures;"):
    assert field in HEADER, f"package.h missing state field: {field}"

# ---- Fail-closed install ---------------------------------------------------

stage = body(SOURCE,
             "static int zp_stage_common(struct zd_pkg_manager *pm, const char *name,",
             "int zd_pkg_stage(struct zd_pkg_manager *pm, const char *name,")
missing_hash = stage.index("if (!expected_hash && !manifest)")
repo_lookup = stage.index("zp_repo_index(pm, name)")
assert missing_hash < repo_lookup, (
    "missing trusted digest must fail before repository lookup"
)
assert "return ZP_EINVAL;" in stage[missing_hash:missing_hash + 200], (
    "missing trusted digest must return EINVAL"
)
# With a trust store bound, the digest-only path may not stage: signature
# verification is mandatory once trust is bound.
bound_check = stage.index("if (pm->trust && !manifest)")
assert bound_check < repo_lookup, (
    "a bound trust store must refuse unsigned staging before any lookup"
)
assert "return ZP_EVERIFY;" in stage[bound_check:bound_check + 200], (
    "unsigned staging under a bound trust store must fail closed"
)
# Signed staging must verify against the bound store through the trust layer
# (the call lives in zp_verify_signed, reached from the stage path).
signed_stage = body(SOURCE,
                    "static int zp_verify_signed(struct zd_pkg_manager *pm,",
                    "/* Shared stage path:")
assert "zd_trust_verify_package_ref(pm->trust, manifest, repo_pkg->hash)" in signed_stage, (
    "signed staging must verify the manifest through the trust layer"
)
assert "zp_verify_signed(pm, (uint32_t)repo_slot, repo_pkg, manifest)" in stage, (
    "stage path must call the signed verification helper"
)

install = body(SOURCE,
               "int zd_pkg_install(struct zd_pkg_manager *pm, const char *name,",
               "int zd_pkg_upgrade(struct zd_pkg_manager *pm, const char *name,")
assert "zd_pkg_stage(pm, name, expected_hash, &tx_id)" in install
assert "zd_pkg_commit(pm, tx_id)" in install
assert "zp_hash_eq" not in install and "zp_memeq" not in install, (
    "install must not re-implement digest checks outside the stage path"
)

upgrade = body(SOURCE,
               "int zd_pkg_upgrade(struct zd_pkg_manager *pm, const char *name,",
               "int zd_pkg_remove(struct zd_pkg_manager *pm, const char *name)")
assert "if (!pm || !name || !name[0] || !expected_hash)" in upgrade, (
    "upgrade must reject a missing trusted digest"
)
quarantine_check = upgrade.index("zp_repo_record_quarantined(repo_pkg)")
version_check = upgrade.index("repo_pkg->version_code <= pm->installed[installed_slot].version_code")
assert quarantine_check < version_check, (
    "quarantine must be enforced before version comparison"
)
assert "zd_pkg_stage(pm, name, expected_hash, &tx_id)" in upgrade
assert "pm->stats.verification_failures++" not in upgrade, (
    "upgrade must quarantine through the shared verification path"
)

# ---- Quarantine lifecycle --------------------------------------------------

quarantine = body(SOURCE,
                  "static void zp_quarantine(struct zd_pkg_manager *pm, uint32_t repo_slot) {",
                  "/* ---- Offline cache")
assert "record->quarantined = 1;" in quarantine
assert "record->state = ZD_PKG_QUARANTINED;" in quarantine
assert "pm->stats.quarantined_count++" in quarantine
quarantine_guard = quarantine.index("if (!record->quarantined || record->state != ZD_PKG_QUARANTINED)")
count_bump = quarantine.index("pm->stats.quarantined_count++")
assert quarantine_guard < count_bump, (
    "quarantined_count must count transitions, not blocked repeats"
)

blocked = body(SOURCE,
               "int zp_stage_common(struct zd_pkg_manager *pm, const char *name,",
               "int zd_pkg_stage(struct zd_pkg_manager *pm, const char *name,")
assert "pm->stats.quarantine_blocks++" in blocked
assert "return ZP_EVERIFY;" in blocked[blocked.index("zp_repo_record_quarantined"):][:200], (
    "a quarantined record must fail closed with EPERM"
)
mismatch = blocked.index("!zp_hash_eq(repo_pkg->hash, expected_hash)")
quarantine_call = blocked.index("zp_quarantine(pm, (uint32_t)repo_slot)")
assert mismatch < quarantine_call, "digest mismatch must quarantine the record"
# A signed manifest that names a different artifact digests the same way:
# the mismatch is checked before signature verification and quarantines.
assert "if (!digest_matches)" in signed_stage, (
    "signed digest mismatch must be detected in the verification helper"
)
signed_mismatch = signed_stage.index("if (!digest_matches)")
signed_verify = signed_stage.index("zd_trust_verify_package_ref(")
assert signed_mismatch < signed_verify, (
    "digest mismatch must be rejected before signature verification"
)
assert "zp_quarantine(pm, repo_slot);" in signed_stage[signed_mismatch:], (
    "signed digest mismatch must quarantine the record"
)

# Package lifecycle decisions must be recorded in the trust audit chain.
for audit_event in ("ZD_TRUST_EV_QUARANTINE", "ZD_TRUST_EV_PKG_COMMITTED",
                    "ZD_TRUST_EV_PKG_ABORTED", "ZD_TRUST_EV_ROLLBACK",
                    "ZD_TRUST_EV_QUARANTINE_LIFT"):
    assert audit_event in SOURCE, (
        f"package.c must audit {audit_event} in the trust chain"
    )

lift = SOURCE[SOURCE.index("int zd_pkg_quarantine_lift"):]
assert "if (!zp_hash_eq(record->hash, trusted_hash))" in lift, (
    "quarantine lift must require the matching trusted digest"
)
assert "record->quarantined = 0;" in lift
assert "record->state = ZD_PKG_AVAILABLE;" in lift
assert "pm->stats.quarantine_lifts++" in lift

# ---- Transaction exclusivity ------------------------------------------------

commit = body(SOURCE,
              "int zd_pkg_commit(struct zd_pkg_manager *pm, uint32_t tx_id) {",
              "int zd_pkg_abort(struct zd_pkg_manager *pm, uint32_t tx_id) {")
assert "pm->tx.id != tx_id" in commit, "commit must validate the transaction token"
assert "zp_tx_clear(pm);" in commit, "commit must retire the transaction"
assert "pm->stats.tx_committed++" in commit
assert "if (pm->tx.kind == ZD_PKG_TX_NONE)" in body(
    SOURCE,
    "int zd_pkg_abort(struct zd_pkg_manager *pm, uint32_t tx_id) {",
    "int zd_pkg_install(struct zd_pkg_manager *pm, const char *name,",
)
assert "if (pm->tx.kind != ZD_PKG_TX_NONE)" in stage, (
    "a second stage must fail while a transaction is in flight"
)
assert "zp_tx_targets(pm, name)" in body(
    SOURCE,
    "int zd_pkg_remove(struct zd_pkg_manager *pm, const char *name) {",
    "int zd_pkg_rollback(struct zd_pkg_manager *pm, const char *name) {",
), "remove must not mutate the target of a live transaction"
assert "zp_tx_targets(pm, pkg->name)" in body(
    SOURCE,
    "int zd_pkg_repo_add(struct zd_pkg_manager *pm, const struct zd_pkg_record *pkg) {",
    "const struct zd_pkg_record *zd_pkg_find_installed",
), "repo add must not mutate the target of a live transaction"

# ---- Offline cache and rollback -------------------------------------------

cache_push = body(SOURCE,
                  "static int zp_cache_push(struct zd_pkg_manager *pm,",
                  "static void zp_cache_purge(")
assert "count >= ZD_PKG_CACHE_DEPTH" in cache_push, (
    "cache depth must be bounded per package"
)
assert "zp_cache_release(pm, (uint32_t)oldest);" in cache_push, (
    "oldest cached entry must be evicted first"
)
assert "pm->offline_cache_bytes += record->installed_bytes;" in cache_push

commit_upgrade = commit[commit.index("ZD_PKG_TX_UPGRADE"):]
assert "zp_cache_push(pm, &previous)" in commit_upgrade, (
    "upgrade commit must retain the replaced version in the offline cache"
)
push_index = commit.index("zp_cache_push(pm, &previous)")
committed_index = commit.index("pm->stats.tx_committed++")
assert push_index < committed_index, (
    "cache push must complete before the transaction is counted as committed"
)
activation = commit.index("pm->installed[slot] = staged;", commit.index("ZD_PKG_TX_UPGRADE"))
assert push_index < activation, (
    "cache push must complete before the new version is activated"
)
# The only failure return between the cache push and activation can be the
# push itself failing; once it succeeds nothing may abort the activation.
after_push = commit[commit.index("if (zp_cache_push(pm, &previous) != 0)"):activation]
after_push = after_push[after_push.index("}") + 1:]
assert "return ZP_" not in after_push, (
    "no failure path may remain once the cache push has succeeded"
)

rollback = body(SOURCE,
                "int zd_pkg_rollback(struct zd_pkg_manager *pm, const char *name) {",
                "int zd_pkg_quarantine_lift(struct zd_pkg_manager *pm, const char *name,")
assert "zp_cache_newest(pm, name)" in rollback, "rollback must select the newest cached version"
assert "pm->installed[slot] = entry.record;" in rollback, (
    "rollback must actually restore the cached record"
)
assert "pm->stats.rollbacks++;" in rollback
# Every validation must run before any state mutation.
first_mutation = rollback.index("pm->installed[slot] = entry.record;")
for guard in ("entry.record.version_code == 0",
              "if (zd_pkg_resolve_deps(pm, &entry.record) != 0)",
              "dep->min_version_code > entry.record.version_code"):
    assert rollback.index(guard) < first_mutation, (
        f"rollback validation {guard!r} must precede state mutation"
    )
assert rollback.count("pm->stats.rollback_failures++") >= 5, (
    "every rollback rejection path must be accounted"
)

purge = body(SOURCE,
             "static void zp_cache_purge(struct zd_pkg_manager *pm, const char *name) {",
             "static int zp_cache_newest(")
assert "zp_cache_release(pm, i);" in purge
remove = body(SOURCE,
              "int zd_pkg_remove(struct zd_pkg_manager *pm, const char *name) {",
              "int zd_pkg_rollback(struct zd_pkg_manager *pm, const char *name) {")
assert "zp_cache_purge(pm, name);" in remove, "removal must purge cached versions"

# ---- Host-test coverage ----------------------------------------------------

for test_name in (
    "test_install_and_upgrade_digests",
    "test_transactions",
    "test_rollback_from_cache",
    "test_rollback_dependency_liveness",
    "test_malformed_repository_records",
    "test_cache_eviction_bound",
):
    assert test_name in TESTS, f"package test suite missing {test_name}"
    assert test_name in TESTS.split("void zd_test_package_suite(void)")[1], (
        f"package test {test_name} is not registered in the suite"
    )

for expectation in (
    "zd_pkg_install(&pm, \"libzero\", 0) == ZP_EINVAL",
    "zd_pkg_install(&pm, \"libzero\", bad_hash) == ZP_EVERIFY",
    "zd_pkg_quarantine_lift(&pm, \"libzero\", bad_hash) == ZP_EVERIFY",
    "zd_pkg_quarantine_lift(&pm, \"libzero\", hash_lib) == 0",
    "zd_pkg_stage(&pm, \"txpkg\", hash, &tx_id) == 0",
    "zd_pkg_abort(&pm, tx_id) == 0",
    "zd_pkg_rollback(&pm, \"rollpkg\") == 0",
):
    assert expectation in TESTS, f"package tests missing negative/behavior expectation: {expectation}"

# ---- Certification wiring --------------------------------------------------

for marker in ("zd_pkg_stage", "zd_pkg_rollback", "zd_pkg_quarantine_lift"):
    assert marker in CERT, f"stage6 cert must require marker {marker}"
    assert marker in SOURCE, f"stage6 cert marker {marker} is not implemented"

assert "userspace/desktop/src/package.c" in MATRIX
print("ZEROOS Stage 6 package lifecycle contract: PASS")
