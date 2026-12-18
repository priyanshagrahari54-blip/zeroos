#!/usr/bin/env python3
"""Source-level invariants for Stage 6 signature/update authorization.

Runtime behavior is covered by crypto_test and desktop-tests. These small
checks pin the fail-closed boundaries that must remain adjacent to the
verification implementations during future refactors.
"""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FAILURES: list[str] = []


def need(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


def main() -> int:
    ed = (ROOT / "kernel/ed25519.c").read_text()
    package = (ROOT / "userspace/desktop/src/package.c").read_text()
    update = (ROOT / "userspace/desktop/src/update.c").read_text()
    snapshot = (ROOT / "userspace/desktop/src/snapshot.c").read_text()
    nlp = (ROOT / "userspace/desktop/src/nlp.c").read_text()
    package_h = (ROOT / "userspace/desktop/include/zeroos/desktop/package.h").read_text()

    verify = ed[ed.index("int zeroos_ed25519_verify("):]
    need("scalar_is_canonical(signature + 32)" in verify,
         "Ed25519 verifier must reject S >= L before the reference equation")
    need("point_is_strict(signature)" in verify and
         "point_is_strict(public_key)" in verify,
         "Ed25519 verifier must strictly decode both R and public key A")
    need("ge_double_scalarmult_vartime(&l_a, ed25519_order" in ed,
         "strict main-subgroup point test missing")
    need("message_len > ZEROOS_ED25519_MAX_MESSAGE_LEN" in verify,
         "Ed25519 verification must have a fixed work bound")

    install = package[package.index("int zd_pkg_install("):]
    upgrade = package[package.index("int zd_pkg_upgrade("):]
    need("!expected_hash" in package and "zp_signature_valid(pm, pkg)" in package,
         "package install/upgrade must require measured hash and trusted signature")
    need("zp_auth_candidate(pm, repo_pkg, expected_hash)" in install,
         "install path bypasses the common authentication gate")
    need("zp_auth_candidate(pm, repo_pkg, expected_hash)" in upgrade,
         "upgrade path bypasses the common authentication gate")
    need("zd_pkg_manifest_encode" in package_h and
         "signature[ZD_PKG_SIGNATURE_LEN]" in package_h,
         "signed canonical package-manifest API/field missing")

    verify_ok = update[update.index("case ZD_UPD_EV_VERIFY_OK:"):]
    need("!u->payload_verified" in verify_ok and
         "u->verified_payload_len == 0" in verify_ok,
         "VERIFY_OK must be gated by a successful signed payload check")
    need("u->ops.stage_apply(u->ops.ctx, u->verified_payload" in update,
         "stage hook must receive the exact stored verified payload")
    need("zeroos_ed25519_verify(signature_copy, message, message_len" in update,
         "update envelope must use detached Ed25519 verification")
    need("upd_crc32(record, UPD_JOURNAL_CRC_OFF)" in update,
         "journal must checksum its fixed record before recovery")
    need("case ZD_UPD_ACTIVATING:" in update and
         "case ZD_UPD_ROLLING_BACK:" in update and
         "u->ops.rollback(u->ops.ctx)" in update,
         "crash recovery must retry rollback after possible activation")
    need("static int upd_checkpoint(struct zd_update *u)" in update and
         "zd_update_journal_save(u, u->ops.journal_store, u->ops.ctx)" in update and
         "return upd_checkpoint(u);" in update,
         "accepted update transitions must checkpoint through the persistent hook")
    need("case ZD_UPD_STAGING:" in update and
         "u->ops.abort_staged(u->ops.ctx)" in update,
         "crash recovery must discard any unactivated staged candidate")
    need("case ZD_UPD_DONE:" in update and
         "u->ops.finalize(u->ops.ctx)" in update,
         "boot recovery must finish cleanup after a durable DONE checkpoint")

    stage = snapshot[snapshot.index("static int sn_upd_stage("):]
    need("backend->stage(backend->ctx, active, inactive, payload, payload_len)" in stage,
         "A/B staging must forward exact authenticated payload bytes to backend")
    need("return -95; /* no persistent A/B backend: fail closed */" in stage,
         "update staging must fail closed without a real A/B backend")
    need("out->activate = sn_upd_activate;" in snapshot and
         "out->rollback = sn_upd_rollback;" in snapshot and
         "out->commit = sn_upd_commit;" in snapshot and
         "out->finalize = sn_upd_finalize;" in snapshot and
         "out->journal_store = sn_upd_journal_store;" in snapshot,
         "A/B activation, rollback, commit/finalize and journal hooks must be wired")

    drive = nlp[nlp.index("int zd_nlp_drive_update("):]
    need("return zd_update_begin(u, plan->version);" in drive,
         "NLP must only request an update, never fabricate later lifecycle events")
    need("ZD_UPD_EV_COMMIT_OK" not in drive,
         "NLP path must not synthesize a commit event")

    if FAILURES:
        print("test_stage6_signature_contract: FAIL", file=sys.stderr)
        for failure in FAILURES:
            print(f"  - {failure}", file=sys.stderr)
        return 1
    print("test_stage6_signature_contract: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
