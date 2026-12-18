# ZEROOS STAGE 6 — SECURITY, PACKAGES, UPDATES & RECOVERY

Status: PARTIAL — host-tested security/update primitives; NOT production-certified. The Stage 6 exit gate remains open.

Current evidence: the hosted crypto and desktop suites exercise strict Ed25519 verification, signed package/update envelopes, mandatory package digest checks, immutable authenticated-payload delivery, fixed-size update checkpoints, and recovery against an injected A/B backend. The backend used by tests is a test double; this repository still has no production A/B slot writer, boot-slot selector, durable checkpoint storage implementation, or boot-time update-recovery integration. The Stage 6 certificate target is a source/host regression gate, not proof of the Stage 6 product exit criteria. Do not describe the stage as complete or certified.

## Current implementation boundaries — 2026-12-17 candidate

Verified host-side behavior in this candidate:
- Ed25519 checks enforce canonical `S`, canonical/main-subgroup encodings for both signature `R` and public key `A`, and a bounded message length; RFC 8032 and malformed-input vectors run in the crypto suite.
- Package install/upgrade require a trusted manifest signature and a caller-supplied digest matching the signed hash; the caller remains responsible for measuring the exact payload bytes. Failed candidates quarantine. Package rollback restores one previous metadata record and accounting only, not package files.
- Update `VERIFY_OK` requires a signed envelope, and the immutable verified bytes are passed to an injected A/B stage hook. Payload and signature are copied before verification; a hosted test mutates the original buffers during real Ed25519 verification and checks that only authenticated bytes are staged. The update object itself requires externally serialized access. Accepted transitions use a fixed-size CRC checkpoint when a durable journal hook is supplied; checkpoint failure latches the current object against new work until durable rollback or fresh-object recovery. A fresh object does not automatically load storage; its caller must recover before beginning. Recovery aborts pre-activation work or retries rollback.
- An experimental A/B storage backend implements stage-to-inactive, flush/readback, persistent transaction intent, selector callbacks, commit/finalize and idempotent rollback through separately injected slot, selector and journal interfaces. A startup service now loads and recovers the checkpoint before accepting operations, with explicit opt-in for blank newly provisioned media. A kernel slot adapter forwards bounded, aligned I/O to two explicitly supplied disjoint partitions; hosted integration tests connect that adapter to the backend using mocked block I/O, drive real Ed25519 verification, recreate objects after simulated interruptions, and exercise selector/write failures. Neither adapter is provisioned by the OS and the backend is not bound to a bootloader, physical partitions or a trusted production selector. Its payload limit remains 4 KiB, and CRC metadata offers no adversarial rollback or tamper protection.
- The hosted A/B test double exercises payload bytes, slot alternation, activation, abort, commit/finalize ordering, checkpoint failure, and reboot recovery. It is test evidence for the contract, not a production block-storage backend.
- A two-sector journal component provides generation selection, CRC, flush and readback. A kernel block adapter is linked and forwards operations to `block_rw`/`block_flush` for an explicitly supplied partition and two reserved LBAs; no partition is provisioned or selected automatically. Hosted tests exercise the adapter with mocked block I/O, update checkpoint/recovery integration, simulated torn writes, I/O errors, bit corruption and host-file persistence across processes. It fails closed on a nonblank corrupt sector; an erased sector, replay or malicious replacement cannot be distinguished safely by this format. Neither the adapter nor the journal is wired to the OS updater or boot recovery, and the tests do not establish real-device power-loss safety.
- A bounded random syscall now uses CPUID-gated RDRAND, with no fallback when the hardware source is unavailable or fails. Hosted tests cover partial-source failure and bounds; a Ring-3 probe is compiled but has not been boot-tested. This source relies solely on hardware and is not an independently seeded OS CSPRNG. Randomness alone does not guarantee nonce uniqueness across restarts.
- Vault writes require an injected nonce source and reject collisions with live entries; malformed ciphertext lengths are rejected and key clearing uses volatile stores. A counter provider reserves a nonce before use through two journal sectors, requires a shared lock, fails closed on missing/corrupt redundancy and detects counter exhaustion. The kernel now contains a singleton block-backed provider with sleeping locks and a root-only, syscall-mask-gated reservation endpoint; the vault can explicitly attach that endpoint. Hosted tests exercise the kernel wiring with mocked block I/O, concurrency and failed flushes. **No boot path configures or provisions this service**: it returns `ENOSYS` until a trusted kernel integrator supplies a reserved partition, namespace and key policy. No anti-rollback hardware or protected storage is established, and the endpoint does not provide a complete multi-principal key service. Do not use it as production secret-storage evidence.
- A candidate process syscall mask and filesystem path restriction is compiled into the kernel. Hosted tests execute the real process policy with scheduler/VMM stubs, checking inheritance, monotonic restriction, denial counts and root narrowing, and exercise lexical traversal and prefix-boundary negatives. Source-contract checks also pass. No guest boot, full sandbox escape or race tests have validated the boundary; lexical tests do not cover descriptors, mount changes or filesystem aliases. This is not evidence of the complete Stage 6 sandbox architecture.

Still unsupported / not certified:
- No production implementation of `resolve_slots`, A/B payload writes/readback, boot-selector flip, durable transaction metadata, or atomic protected journal storage is wired into the OS build. `zd_snapshots_bind_update` fails closed when the backend is absent.
- The CRC detects torn/corrupt records, not a maliciously rewritten checkpoint. Platform storage must protect update state and trust policy; secure boot/key provenance, rotation/revocation, and a persistent trust store are absent.
- Vendored Ed25519 arithmetic previously triggered UndefinedBehaviorSanitizer on signed left shifts. Carry and packing operations were adjusted; deterministic sanitizer tests and OpenSSL differential cases now pass. This is not an exhaustive proof: signed right shifts remain implementation-defined, and independent cryptographic review, constant-time analysis and broader fuzzing remain necessary before certification.
- Package bytes/files are not owned or installed by the package manager; callers supply the measured digest. Persistent package database/quarantine/recovery are absent.
- Boot-time updater recovery is not integrated with an independent recovery environment. Real power-cut/fault-injection across update phases has not been run.
- The OS does not provision or configure the kernel vault nonce service, and no protected key lifecycle or persistent secret store exists. Writes fail without an available provider. Live-entry collision detection and CRC journal redundancy cannot ensure uniqueness across restored or cloned storage.

The certification target name is retained for CI compatibility, but its evidence is limited to host/source regressions and the linked kernel build; it does not satisfy the Stage 6 product exit gate.

## Mission
Turn security policy and recovery design into real enforcement at the OS boundaries. Stage 6 must be production architecture from the first implementation: no toy sandbox, fake permission dialog, simulated firewall, or throwaway updater.

## 6.1 Security model
- Define principal, credential, capability, permission, security-context and object-ownership models.
- Establish kernel/user boundary and least privilege.
- Every privileged operation must have a real enforcement point.
- Capability handles must be unforgeable and lifetime-bound.
- Credentials must not be trusted merely because a caller claims them.
- Permission checks must occur at the resource boundary, not only in UI.

## 6.2 Memory and execution hardening
- NX where supported.
- W^X for executable mappings.
- ASLR for eligible user processes.
- stack canaries/guards.
- CFI/hardening where compatible with the native toolchain.
- syscall validation and argument sanitization.
- user-pointer validation and TOCTOU-aware design.
- fault isolation so malformed user input cannot panic the kernel.

## 6.3 Sandbox
Create a real policy-enforcement architecture covering filesystem, IPC, devices, network, process creation, memory-sensitive operations and privileged services. Default deny where a capability is absent. Sandboxed processes must receive explicit denial errors and diagnostics.

## 6.4 Firewall
Bind firewall decisions to the actual packet path. Define stateful rules, interface/profile scope, inbound/outbound policy, service identity, logging and fail-safe behavior. A UI rule that does not affect packets is not considered implemented.

## 6.5 Package security
Define package identity, metadata, dependency graph, signature, trusted roots, revocation, version policy, quarantine and uninstall cleanup. Verify before activation. Never execute unverified package payloads as trusted system code.

## 6.6 Transactional updates
Required state machine:
DISCOVER -> DOWNLOAD -> VERIFY -> STAGE -> PREFLIGHT -> SNAPSHOT -> ACTIVATE -> HEALTH-CHECK -> COMMIT
Failure path:
FAIL -> ISOLATE -> ROLLBACK -> VERIFY-RECOVERY -> REPORT
Updates must be resumable, cancellable and power-loss safe.
Snapshot replacement must preserve the active rollback point until the new
snapshot is captured and verified. Rollback must restore the exact snapshot
bound to that update, not whichever user snapshot happens to be newest.

## 6.7 Recovery
Recovery environment must operate without normal desktop services and provide:
- boot diagnosis
- filesystem check/repair
- snapshot selection
- update rollback
- driver disable
- package quarantine
- network recovery
- recovery terminal
- logs/support bundle
- reset/reinstall boundaries

## 6.8 Privacy/secrets
Secret storage must have explicit key lifecycle, access control, zeroization where applicable, and no plaintext secrets in logs. Camera/microphone/location/device access must be permissioned and auditable.

## 6.9 Security testing
Required classes: unit, negative, privilege-boundary, fuzz, malformed input, race, fault injection, power loss, rollback, replay/wrong-key, package tampering, sandbox escape, network policy and long-duration soak.

## 6.10 Resource contract
Security must not create permanent polling. Verification, scanning, telemetry and policy evaluation are event-driven, batched and cancellable. Dormant protection services must sleep until events require work.

## Exit gate
Stage 6 is complete only when real enforcement, signed transactional updates, deterministic rollback, recovery outside the normal desktop, and security evidence are all present. Documentation alone cannot pass the gate.
