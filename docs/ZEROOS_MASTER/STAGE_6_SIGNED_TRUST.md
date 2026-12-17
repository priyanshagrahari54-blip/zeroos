# ZEROOS Stage 6 — Signed Package and Update Trust

## Scope

Stage 6 requires that packages and update payloads are verified against a
**trusted key**, not merely compared against a caller-supplied digest. This
document describes the signed-trust layer added on top of the existing
Stage 6 package manager (`userspace/desktop/src/package.c`) and transactional
update pipeline (`userspace/desktop/src/update.c`):

- keyed Ed25519 signature verification of package and update **manifests**;
- a trusted-root table with provisioning, rotation and revocation;
- a monotonic anti-rollback floor, plus a signed state anchor that protects
  the floor across reboots;
- an append-only audit hash chain recording every trust decision;
- fail-closed enforcement: once a trust store is bound, the digest-only entry
  points cannot stage or verify anything.

The signing seed never enters the OS. The verification core performs
verification only; release infrastructure produces signatures.

## Verification core (`kernel/verify_core.{h,c}`)

A freestanding, allocation-free module linked into the kernel image and
listed in the boot self-test gate. It provides:

| Primitive | Contract |
| --- | --- |
| `zeroos_sha256` / `zeroos_sha512` | FIPS 180-4, streaming (init/update/final) and one-shot |
| `zeroos_ed25519_verify` | RFC 8032 verification (extended twisted-Edwards coordinates over p = 2^255 − 19) |
| `zeroos_verify_roots_*` | bounded trusted-root table (key id → public key), add / find / revoke |
| `zeroos_verify_manifest*` | signed manifest verification with digest binding and anti-rollback |
| `zeroos_verify_state_*` | canonical signed anti-rollback anchor (`ZEROOS-STATE-v1`) |
| `zeroos_verify_audit_*` | SHA-256 hash chain over verify decisions |
| `zeroos_verify_core_self_test` | published-vector self-test (SHA-2 FIPS 180-4, Ed25519 RFC 8032 §7.1 vectors 1–3) |

### Canonical manifest encoding

The signed bytes are a fixed, unambiguous encoding:

```
"ZEROOS-MANIFEST-v1\n"            19 bytes
|| key_id[16]
|| BE32(sequence)
|| BE32(version_code)
|| BE32(payload_len)
|| digest[32]                     SHA-256 of the artifact
|| descriptor[payload_len]        <= 256 bytes, signed metadata
```

`zeroos_verify_manifest_message` exports this encoding so an independent
signer can produce exactly the bytes that are verified. The manifest `digest`
binds the artifact the manifest describes (a package archive or update
image); the descriptor is signed metadata carried inside the manifest (for
packages, the identity descriptor built by
`zd_trust_package_descriptor` — name, version and version code; for updates,
`zd_trust_update_descriptor` — target version and version code).

### Verification order

1. key id resolves to a currently trusted root, else `ENOKEY`;
2. artifact digest equals `manifest->digest`, else `EVERIFY`;
3. `manifest->sequence` is strictly greater than the accepted floor, else
   `EROLLBACK`;
4. Ed25519 signature over the canonical encoding verifies under the root's
   public key, else `EVERIFY`;
5. only then does the anti-rollback floor advance and the chain hash move
   to `SHA-256(BE32(sequence) || prev_chain || digest)`.

Every failure leaves the floor and the chain hash unchanged.

## Desktop trust layer (`userspace/desktop/src/trust.{h,c}`)

Policy around the core, with all state in a caller-owned `struct zd_trust`
(no globals, no allocation, host-testable and freestanding):

- **Roots**: `zd_trust_provision_root`, `zd_trust_revoke_root`,
  `zd_trust_rotate_root` (all-or-nothing: add successor, then revoke
  predecessor). Rejects zero keys, duplicate key ids and a full table
  (`ENOSPC`).
- **Verification entry points**:
  `zd_trust_verify_package[_ref]`, `zd_trust_verify_update[_ref]` and the
  `*_bytes` variants. Each records the decision in the audit chain, counts
  it in `struct zd_trust_stats`, and advances the floor only on acceptance.
- **Audit chain**: every accept/reject appends a record whose payload digest
  binds event kind, key id, sequence and artifact digest.
  `zd_trust_audit_verify` validates the chain from genesis; tampering,
  reordering or truncation returns `EVERIFY`.
- **Cross-reboot anchor**: `zd_trust_adopt_state_anchor` accepts a signed
  state anchor only when a trusted root signed its canonical message and the
  anchor sequence is not older than the in-memory floor. A valid old
  signature over an older generation is rejected as rollback (`EROLLBACK`).

## Enforcement in the package manager

`zd_pkg_bind_trust(pm, trust)` binds a trust store. Once bound:

- `zd_pkg_stage` / `zd_pkg_install` / `zd_pkg_upgrade` (digest-only) refuse to
  stage (`EVERIFY`) — signature verification is mandatory, not optional;
- `zd_pkg_stage_signed` / `zd_pkg_install_signed` / `zd_pkg_upgrade_signed`
  require a `zeroos_verify_manifest_ref` whose signed descriptor is exactly
  the canonical package descriptor for the repository record's
  name/version/version_code (mismatch → `EINVAL`) and whose digest equals the
  record's artifact digest;
- a descriptor mismatch or a manifest digest differing from the record is
  tamper evidence against the record: it is audited and the record is
  quarantined, using the same `zd_pkg_quarantine_lift` path as before;
- an honest record is not quarantined by a forged or mis-signed manifest
  (digest matches, signature fails) — the manifest is rejected (`EVERIFY`)
  and the rejection is counted and audited;
- stale manifests fail with `EROLLBACK` and never lower the floor;
- package commit / abort / rollback / quarantine / quarantine-lift decisions
  are recorded in the bound trust audit chain.

## Enforcement in the update pipeline

`zd_update_bind_trust(u, trust)` binds a trust store to an update lifecycle.
With a trust store bound, a lifecycle can only pass the VERIFYING stage after
`zd_update_authorize(u, manifest, version_code, artifact_digest)` has
verified a signed manifest whose descriptor is the canonical update
descriptor for `u->version` and carries the artifact digest. Calling
`ZD_UPD_EV_VERIFY_OK` without an authorization fails closed: the lifecycle
moves to FAILED and counts a `signature_rejections` entry. Authorization is
cleared when the lifecycle starts, finishes, fails or is cancelled, so it
cannot be reused across lifecycles.

## Boot integration

`kernel/kernel.c` runs `zeroos_verify_core_self_test()` during early boot
and panics on failure (`Stage 6 verification core self-test failed`), right
after the ACPI power-core self-test. Success prints
`ZEROOS: verification core self-test passed.`, which is a boot-gate
milestone in `tools/boot_milestones.txt`. The verification core symbols
(`zeroos_verify_core_self_test`, `zeroos_ed25519_verify`,
`zeroos_verify_manifest`, `zeroos_verify_roots_add`,
`zeroos_verify_audit_verify`) are required to resolve in the linked kernel
image by `tools/stage6_security_update_recovery_cert.sh`.

## Tests and gates

- `tests/verify_core_test.c` (`make hardware-core-test`, binary
  `verify-core-test`): 208 checks — FIPS 180-4 SHA-256/SHA-512 vectors,
  RFC 8032 §7.1 Ed25519 vectors 1–3, tampered/forged/non-canonical rejects,
  trusted-root capacity and revocation, manifest accept/rollback/wrong-key/
  descriptor tamper cases, signed state anchors, audit chain tamper/reorder/
  truncation/capacity, and the built-in self-test.
- `userspace/desktop/tests/test_trust.c` (part of `make desktop-check`,
  binary `desktop-tests`): trusted-root provisioning/rotation/revocation,
  signed package install/upgrade, rollback replay rejection, descriptor
  mismatch, unknown/wrong key, digest tamper quarantine, audit chain
  capacity, signed update authorization and the fail-closed VERIFY_OK
  without authorization, and state-anchor rejection paths.
- `tools/test_verify_core_interop.py`: compiles a probe against
  `kernel/verify_core.c` and requires it to agree with the openssl 3 CLI —
  signatures are produced by openssl over the canonical manifest bytes and
  must verify in the core, and SHA-256 digests must match Python `hashlib`.
- `tools/test_package_lifecycle_cert.py`: source contract pinning the
  fail-closed signed staging paths and the audit-trail events.
- `tools/stage6_security_update_recovery_cert.sh`: source markers for the
  verification core and trust layer, linked-image symbol checks, and real
  test binaries (`verify-core-test`, `desktop-tests`, `crypto-core-test`).

All of the above are host/toolchain evidence. QEMU boot and physical G560
evidence remain CI-only; this document does not claim them.
