# ZEROOS — Release and Supply-Chain Security Policy (Section AD)

This document defines the release and supply-chain security policy that closes
Section AD of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/release_trust.h` /
`userspace/desktop/src/release_trust.c` (`zd_rel_*`). It layers on the existing
signed-update trust path
(`userspace/desktop/include/zeroos/desktop/update.h`,
`userspace/desktop/include/zeroos/desktop/trust.h`), the release tooling
(`tools/release.sh`, `tools/sbom.py`, `tools/release_symbols.py`) and
`tools/test_release_provenance.py`, and is exercised from Ring 3 during the
certified boot (`userspace/session/session.c` step 6n, milestone
`ZEROOS: release and supply-chain security policy passed.`). Freestanding,
fixed capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16
EBUSY, -28 ENOSPC.

## 1. Release artifacts are signed

`zd_rel_sign(r, name, hash, sha256, signer, version)` signs an artifact
through a registered isolated key, recording the hash, SHA-256 digest, signer
and version. `zd_rel_verify_signature(r, name)` returns 1 only when the
artifact has a valid signature, its signer is a registered non-repo key, and
the artifact (and its build inputs) are not revoked. Unsigned, unknown-signer
or revoked artifacts never verify.

## 2. Signing keys are not stored in source control

`zd_rel_key_register` accepts only `ZD_REL_KEY_CI_SECRET` (isolated CI secret
store) or `ZD_REL_KEY_HARDWARE` (hardware-backed signer). A key declared
`ZD_REL_KEY_IN_REPO` is refused -3 and counted in `stats.key_policy_refusals`;
`zd_rel_repo_contains_key` reports 0 for the object and no repo-located key can
ever be registered.

## 3. CI signing is isolated

`zd_rel_ci_signing(r, isolated)` sets the isolation state (default 0).
`zd_rel_sign` refuses -3 (counted `stats.signature_refusals`) when CI signing
is not isolated or the signer is not a registered isolated key; turning
isolation off refuses further signing.

## 4. Release provenance is recorded

`zd_rel_record_provenance(r, ref)` records the build source reference (for
example a commit id); `zd_rel_provenance` returns it or null when unset. Empty
or null references are refused -22.

## 5. Artifact hashes are published

`zd_rel_publish_hash(r, name)` publishes the artifact's recorded hash/SHA-256
and marks it published (`zd_rel_hash_published` 1, counted
`stats.hashes_published`); an artifact with no recorded digest or an unknown
name fails closed.

## 6. Build inputs are traceable

`zd_rel_input_pin(r, name, version, digest)` pins each build input to a
version and digest (re-pinning updates the entry); `zd_rel_input_count`
returns the count and `zd_rel_inputs_traceable` returns 1 only when every
recorded input is pinned with a name, version and digest.

## 7. Compromised dependency response

`zd_rel_advisory(r, component, issue)` records an advisory against a
component; `zd_rel_revoke(r, component, issue)` marks it revoked (counted
`stats.revocations`). `zd_rel_component_revoked` reports the component state
and `zd_rel_artifact_revoked` reports an artifact as revoked when it is named
directly or when any of its pinned inputs is revoked, invalidating its
signature verification.

## 8. Emergency update / revocation path

`zd_rel_set_epoch`/`zd_rel_security_epoch` maintain the security epoch and the
rollback floor. `zd_rel_accept_update(r, target_epoch, emergency,
authorization)` advances the epoch and floor for a normal update, refuses -3 a
downgrade below the floor during normal operation, and accepts an authorized
emergency recovery (`emergency` set and a non-empty `authorization`) that
overrides the floor, counted in `stats.emergency_overrides`.

## 9. Rollback protection does not prevent emergency recovery

The floor check in `zd_rel_accept_update` is the rollback protection; the
emergency branch is the documented recovery path that still works when the
floor would otherwise block it. After recovery the floor follows the recovered
epoch, so protection resumes from the new floor.

## 10. Recovery images are independently verified

`zd_rel_recovery_register(r, digest, signer)` records a recovery image and
requires its signer to be a registered isolated key (-3 otherwise).
`zd_rel_recovery_verify(r, digest, expected_digest)` verifies independently of
the running system: the image digest must match both the expected digest and
the recorded digest, and the signer must not be revoked; success is counted in
`stats.recovery_verifications`.

## 11. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/release_trust.h`,
  `userspace/desktop/src/release_trust.c`.
- Tests: `userspace/desktop/tests/test_release_trust.c` (suite
  `release-supply-chain-security`, 10 cases: `test_rel_signed_artifacts`,
  `test_rel_keys_not_in_repo`, `test_rel_ci_signing_isolated`,
  `test_rel_provenance_recorded`, `test_rel_hashes_published`,
  `test_rel_build_inputs_traceable`,
  `test_rel_compromised_dependency_response`, `test_rel_emergency_update_path`,
  `test_rel_recovery_image_independent_verify`, `test_rel_end_to_end_release`),
  wired into `userspace/desktop/tests/test_main.c` via
  `zd_test_release_trust_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6n; boot milestone
  `ZEROOS: release and supply-chain security policy passed.` in
  `tools/boot_milestones.txt`.
- Guard: `tools/test_release_supply_chain_policy.py`, Makefile target
  `release-supply-chain-policy-test`.
