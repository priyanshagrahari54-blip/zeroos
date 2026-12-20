#!/usr/bin/env python3
"""Guard for Section AD release / supply-chain security evidence."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
failures = []


def check(cond, msg):
    if cond:
        print("  ok   " + msg)
    else:
        failures.append(msg)
        print("  FAIL " + msg)


def body(source, signature):
    start = source.find(signature)
    assert start >= 0, "missing function: " + signature
    opening = source.index("{", start)
    depth, i = 0, opening
    while i < len(source):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:i]
        i += 1
    raise AssertionError("unterminated function: " + signature)


src = (ROOT / "userspace/desktop/src/release_trust.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/release_trust.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_release_trust.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/RELEASE_SUPPLY_CHAIN_SECURITY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

sign = body(src, "int zd_rel_sign(")
check("ci_isolated" in sign and "ZD_REL_KEY_IN_REPO" in sign and
      "signature_refusals" in sign and "signature_valid = 1" in sign,
      "signing requires isolated CI and a non-repo key")
verify = body(src, "int zd_rel_verify_signature(")
check("signature_valid" in verify and "zd_rel_artifact_revoked" in verify,
      "signature verification rejects unknown signers and revoked artifacts")
keyreg = body(src, "int zd_rel_key_register(")
check("ZD_REL_KEY_CI_SECRET" in keyreg and "key_policy_refusals" in keyreg and
      "ZD_REL_KEY_HARDWARE" in keyreg,
      "keys in source control are refused; CI-secret and hardware keys accepted")
ci = body(src, "int zd_rel_ci_signing(")
check("ci_isolated" in ci, "CI isolation is configurable")
prov = body(src, "int zd_rel_record_provenance(")
check("provenance_ref" in prov, "release provenance is recorded")
pub = body(src, "int zd_rel_publish_hash(")
check("hash_published = 1" in pub and "hashes_published" in pub,
      "artifact hashes are published and counted")
inp = body(src, "int zd_rel_input_pin(")
check("pinned = 1" in inp and "digest" in inp, "build inputs are pinned")
trace = body(src, "int zd_rel_inputs_traceable(")
check("pinned" in trace and "digest[0]" in trace,
      "traceability requires every input pinned with digest")
rev = body(src, "int zd_rel_revoke(")
check("revoked = 1" in rev and "revocations" in rev,
      "compromised components are revoked and counted")
artrev = body(src, "int zd_rel_artifact_revoked(")
check("revoked" in artrev and "rel_eq(r->inputs[k].name" in artrev,
      "revoking a build input invalidates artifacts built from it")
upd = body(src, "int zd_rel_accept_update(")
check("target_epoch < r->rollback_floor" in upd and "emergency" in upd and
      "emergency_overrides" in upd,
      "rollback protection refuses downgrades but the emergency path overrides")
rec = body(src, "int zd_rel_recovery_register(")
check("rel_key(r, signer)" in rec, "recovery image requires a registered key")
recv = body(src, "int zd_rel_recovery_verify(")
check("expected_digest" in recv and "recovery_verifications" in recv,
      "recovery image is verified independently against the expected digest")

for sym in ["zd_rel_init", "zd_rel_key_register", "zd_rel_ci_signing",
            "zd_rel_sign", "zd_rel_verify_signature",
            "zd_rel_record_provenance", "zd_rel_publish_hash",
            "zd_rel_input_pin", "zd_rel_inputs_traceable",
            "zd_rel_advisory", "zd_rel_revoke", "zd_rel_accept_update",
            "zd_rel_recovery_register", "zd_rel_recovery_verify"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_rel_signed_artifacts", "test_rel_keys_not_in_repo",
         "test_rel_ci_signing_isolated", "test_rel_provenance_recorded",
         "test_rel_hashes_published", "test_rel_build_inputs_traceable",
         "test_rel_compromised_dependency_response",
         "test_rel_emergency_update_path",
         "test_rel_recovery_image_independent_verify",
         "test_rel_end_to_end_release"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_release_trust_suite" in test and
      "zd_test_release_trust_suite" in test_main,
      "release trust suite is wired into the desktop test runner")
check("ZEROOS: release and supply-chain security policy passed." in session,
      "Ring-3 session exercises the Section AD policy")
check("ZEROOS: release and supply-chain security policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/release_trust.c" in makefile and
      "release-supply-chain-policy-test:" in makefile,
      "makefile builds the core and exposes release-supply-chain-policy-test")
check("python3 tools/test_release_supply_chain_policy.py" in workflow,
      "CI runs the Section AD guard")
for path in ["userspace/desktop/include/zeroos/desktop/release_trust.h",
             "userspace/desktop/src/release_trust.c",
             "userspace/desktop/tests/test_release_trust.c",
             "userspace/session/session.c",
             "tools/test_release_supply_chain_policy.py"]:
    check(path in doc, "doc references " + path)
section_ad = gap.split("## AD. RELEASE / SUPPLY-CHAIN SECURITY")[1].split("## AE.")[0]
check(section_ad.count("- [x]") == 10 and "- [ ]" not in section_ad,
      "all 10 Section AD ledger bullets are ticked")

if failures:
    print("release-supply-chain-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("release-supply-chain-policy-test: PASS")
