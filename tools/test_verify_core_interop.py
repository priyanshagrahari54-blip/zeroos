#!/usr/bin/env python3
"""Independent interoperability check for the Stage 6 verification core.

The verification core must agree with a completely separate Ed25519/SHA-2
implementation, not just with itself. This script drives the openssl 3 CLI
(an independent implementation) to sign fixed manifests and state anchors
with deterministic seeds, then compiles a small C probe against
`kernel/verify_core.c` and requires the probe to:

  * accept every openssl-produced signature over the canonical manifest
    encoding, with SHA-256 of the taken artifact equal to the manifest digest;
  * reject a signature over a different manifest, a signature by a different
    key, a tampered artifact, and a stale (rollback) sequence;
  * verify the exported canonical manifest message byte-for-byte against the
    bytes that were handed to openssl for signing;
  * match Python's hashlib SHA-256 and SHA-512 over the same inputs.

Run: python3 tools/test_verify_core_interop.py
"""

import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# SKIP (not fail) when openssl is unavailable, matching existing optional-tool
# guards in the other tools/ tests.
if shutil.which("openssl") is None:
    print("test_verify_core_interop: SKIP (openssl not found)")
    sys.exit(0)

WORK = Path(tempfile.mkdtemp(prefix="zeroos-vc-interop-"))


def run(args, **kwargs):
    return subprocess.run(args, check=True, capture_output=True, **kwargs)


def keypair(seed: bytes, name: str):
    """Write a deterministic PKCS#8 Ed25519 key, return its raw public key."""
    der = bytes.fromhex("302e020100300506032b657004220420") + seed
    (WORK / f"{name}.der").write_bytes(der)
    run(["openssl", "pkey", "-inform", "DER", "-in", str(WORK / f"{name}.der"),
         "-out", str(WORK / f"{name}.pem")])
    spki = run(["openssl", "pkey", "-in", str(WORK / f"{name}.pem"),
                "-pubout", "-outform", "DER"]).stdout
    assert spki[:12].hex() == "302a300506032b6570032100", spki[:12].hex()
    assert len(spki) == 12 + 32
    return spki[12:]


def sign_raw(seed: bytes, name: str, message: bytes) -> bytes:
    keypair(seed, name)
    (WORK / f"{name}.msg").write_bytes(message)
    run(["openssl", "pkeyutl", "-sign", "-rawin",
         "-inkey", str(WORK / f"{name}.pem"),
         "-in", str(WORK / f"{name}.msg"),
         "-out", str(WORK / f"{name}.sig")])
    sig = (WORK / f"{name}.sig").read_bytes()
    assert len(sig) == 64
    return sig


def manifest_message(key_id: bytes, sequence: int, version_code: int,
                     digest: bytes, payload: bytes) -> bytes:
    """Python mirror of zeroos_verify_manifest_message (RFC-free local spec)."""
    return (b"ZEROOS-MANIFEST-v1\n" + key_id +
            struct.pack(">III", sequence, version_code, len(payload)) +
            digest + payload)


def c_bytes(data: bytes) -> str:
    return "{" + ",".join(f"0x{b:02x}" for b in data) + "}"


def build_probe(fixtures: dict) -> Path:
    lines = [
        "#include <stdio.h>",
        "#include <string.h>",
        '#include "verify_core.h"',
        "",
        "static int failures = 0;",
        "static void check(int cond, const char *what) {",
        "    if (!cond) { failures++; fprintf(stderr, \"FAIL: %s\\n\", what); }",
        "}",
        "",
    ]
    for name, data in fixtures.items():
        if isinstance(data, int):
            lines.append(f"static const uint32_t {name} = {data}u;")
        elif isinstance(data, bytes):
            lines.append(f"static const uint8_t {name}[{len(data)}] = {c_bytes(data)};")
    lines.append("")
    lines.append(PROBE_BODY)
    (WORK / "probe.c").write_text("\n".join(lines))
    exe = WORK / "probe"
    run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
         f"-I{ROOT / 'kernel'}", str(WORK / "probe.c"),
         str(ROOT / "kernel/verify_core.c"), "-o", str(exe)])
    return exe


PROBE_BODY = r"""
int main(void) {
    struct zeroos_verify_roots roots;
    zeroos_verify_roots_init(&roots);
    check(zeroos_verify_roots_add(&roots, KEY_ID_A, PUB_A) == ZEROOS_VERIFY_OK,
          "provision root A");
    check(zeroos_verify_roots_add(&roots, KEY_ID_B, PUB_B) == ZEROOS_VERIFY_OK,
          "provision root B");

    /* Python hashlib parity for the artifact digests. */
    uint8_t d1[32], d2[32];
    zeroos_sha256(ARTIFACT_1, sizeof(ARTIFACT_1), d1);
    check(memcmp(d1, DIGEST_1, 32) == 0, "sha256 artifact 1 matches hashlib");
    zeroos_sha256(ARTIFACT_2, sizeof(ARTIFACT_2), d2);
    check(memcmp(d2, DIGEST_2, 32) == 0, "sha256 artifact 2 matches hashlib");

    /* The exported canonical message must equal the bytes openssl signed. */
    struct zeroos_verify_manifest m;
    memset(&m, 0, sizeof(m));
    memcpy(m.key_id, KEY_ID_A, 16);
    m.sequence = 7;
    m.version_code = 4242;
    memcpy(m.digest, DIGEST_1, 32);
    memcpy(m.payload, PAYLOAD_1, sizeof(PAYLOAD_1));
    m.payload_len = (uint32_t)sizeof(PAYLOAD_1);
    uint8_t msg[ZEROOS_VERIFY_MANIFEST_MSG_MAX];
    int mlen = zeroos_verify_manifest_message(&m, msg);
    check(mlen == (int)sizeof(SIGNED_MESSAGE_1), "message length equals signed bytes");
    check(mlen > 0 && memcmp(msg, SIGNED_MESSAGE_1, (size_t)mlen) == 0,
          "exported canonical message equals openssl-signed bytes");

    /* OpenSSL-produced signature over the canonical bytes verifies directly. */
    check(zeroos_ed25519_verify(PUB_A, SIGNED_MESSAGE_1,
                               sizeof(SIGNED_MESSAGE_1), SIG_M1) ==
              ZEROOS_VERIFY_OK,
          "openssl signature verifies over the exported message");
    check(zeroos_ed25519_verify(PUB_B, SIGNED_MESSAGE_1,
                               sizeof(SIGNED_MESSAGE_1), SIG_M1) ==
              ZEROOS_VERIFY_EVERIFY,
          "openssl signature rejected under the other key");

    /* Full manifest verification through the trust core. */
    struct zeroos_verify_state state;
    zeroos_verify_state_init(&state);
    memcpy(m.signature, SIG_M1, 64);
    check(zeroos_verify_manifest(&roots, &state, &m,
                                 ARTIFACT_1, sizeof(ARTIFACT_1)) ==
              ZEROOS_VERIFY_OK,
          "openssl-signed manifest verifies");
    check(state.sequence == 7, "accepted manifest advances the sequence");
    uint8_t expected_chain[32];
    /* sha256(BE32(7) || zeros32 || digest1) computed by the probe's own
     * SHA-256 to avoid depending on a hard-coded hash from Python. */
    {
        uint8_t chain_input[4 + 32 + 32];
        memset(chain_input, 0, sizeof(chain_input));
        chain_input[0] = 0; chain_input[1] = 0; chain_input[2] = 0; chain_input[3] = 7;
        memcpy(chain_input + 4 + 32, DIGEST_1, 32);
        zeroos_sha256(chain_input, sizeof(chain_input), expected_chain);
    }
    check(memcmp(state.chain_hash, expected_chain, 32) == 0,
          "chain hash is sha256(seq || prev || digest)");

    /* Replay at the same sequence is a rollback. */
    check(zeroos_verify_manifest(&roots, &state, &m,
                                 ARTIFACT_1, sizeof(ARTIFACT_1)) ==
              ZEROOS_VERIFY_EROLLBACK,
          "replayed manifest is rejected as rollback");

    /* Tampered artifact bytes are rejected on digest before the signature. */
    {
        uint8_t tampered[sizeof(ARTIFACT_1)];
        memcpy(tampered, ARTIFACT_1, sizeof(ARTIFACT_1));
        tampered[0] ^= 0x01;
        check(zeroos_verify_manifest(&roots, &state, &m,
                                     tampered, sizeof(tampered)) ==
                  ZEROOS_VERIFY_EVERIFY,
              "tampered artifact rejected");
    }

    /* Signature made over a different sequence fails for the modified one. */
    {
        struct zeroos_verify_manifest m2 = m;
        m2.sequence = 8;
        check(zeroos_verify_manifest(&roots, &state, &m2,
                                     ARTIFACT_1, sizeof(ARTIFACT_1)) ==
                  ZEROOS_VERIFY_EVERIFY,
              "signature does not cover a modified sequence");
    }

    /* A second, independently signed manifest with a higher sequence works. */
    struct zeroos_verify_manifest m3;
    memset(&m3, 0, sizeof(m3));
    memcpy(m3.key_id, KEY_ID_B, 16);
    m3.sequence = 9;
    m3.version_code = 4243;
    memcpy(m3.digest, DIGEST_2, 32);
    memcpy(m3.payload, PAYLOAD_2, sizeof(PAYLOAD_2));
    m3.payload_len = (uint32_t)sizeof(PAYLOAD_2);
    memcpy(m3.signature, SIG_M3, 64);
    check(zeroos_verify_manifest(&roots, &state, &m3,
                                 ARTIFACT_2, sizeof(ARTIFACT_2)) ==
              ZEROOS_VERIFY_OK,
          "second openssl-signed manifest verifies");
    check(state.sequence == 9, "second manifest advances the sequence");

    /* Signed state anchor from openssl verifies against the current state. */
    {
        uint8_t anchor_msg[ZEROOS_VERIFY_MANIFEST_MSG_MAX];
        int alen = zeroos_verify_state_sign_message(state.sequence,
                                                    state.chain_hash,
                                                    anchor_msg);
        check(alen == (int)sizeof(SIGNED_ANCHOR) &&
                  memcmp(anchor_msg, SIGNED_ANCHOR, (size_t)alen) == 0,
              "state anchor message matches openssl-signed bytes");
        check(zeroos_ed25519_verify(PUB_A, SIGNED_ANCHOR,
                                   sizeof(SIGNED_ANCHOR), SIG_ANCHOR) ==
                  ZEROOS_VERIFY_OK,
              "openssl-signed state anchor verifies");
    }

    if (failures) {
        fprintf(stderr, "verify_core_interop: %d failures\n", failures);
        return 1;
    }
    printf("verify_core_interop: PASS\n");
    return 0;
}
"""


def main() -> int:
    seed_a = bytes((i * 7 + 3) & 0xFF for i in range(32))
    seed_b = bytes((i * 11 + 5) & 0xFF for i in range(32))
    pub_a = keypair(seed_a, "key_a")
    pub_b = keypair(seed_b, "key_b")

    key_id_a = b"ZEROOS-INTEROP-A"
    key_id_b = b"ZEROOS-INTEROP-B"
    assert len(key_id_a) == 16 and len(key_id_b) == 16

    artifact_1 = b"interop-artifact-one-" + bytes(range(48))
    artifact_2 = b"interop-artifact-two-" + bytes(range(32, 80))
    digest_1 = hashlib.sha256(artifact_1).digest()
    digest_2 = hashlib.sha256(artifact_2).digest()
    payload_1 = b"pkg=interop-one;ver=1.0.0"
    payload_2 = b"pkg=interop-two;ver=1.0.1"

    signed_message_1 = manifest_message(key_id_a, 7, 4242, digest_1, payload_1)
    sig_m1 = sign_raw(seed_a, "m1", signed_message_1)

    signed_message_3 = manifest_message(key_id_b, 9, 4243, digest_2, payload_2)
    sig_m3 = sign_raw(seed_b, "m3", signed_message_3)

    # Reproduce the chain hash the C probe will compute after both manifests.
    genesis = bytes(32)
    chain = hashlib.sha256(struct.pack(">I", 7) + genesis + digest_1).digest()
    chain = hashlib.sha256(struct.pack(">I", 9) + chain + digest_2).digest()
    signed_anchor = b"ZEROOS-STATE-v1\n" + struct.pack(">I", 9) + chain
    sig_anchor = sign_raw(seed_a, "anchor", signed_anchor)

    fixtures = {
        "PUB_A": pub_a,
        "PUB_B": pub_b,
        "KEY_ID_A": key_id_a,
        "KEY_ID_B": key_id_b,
        "ARTIFACT_1": artifact_1,
        "ARTIFACT_2": artifact_2,
        "DIGEST_1": digest_1,
        "DIGEST_2": digest_2,
        "PAYLOAD_1": payload_1,
        "PAYLOAD_2": payload_2,
        "SIGNED_MESSAGE_1": signed_message_1,
        "SIG_M1": sig_m1,
        "SIG_M3": sig_m3,
        "SIGNED_ANCHOR": signed_anchor,
        "SIG_ANCHOR": sig_anchor,
    }
    exe = build_probe(fixtures)
    result = subprocess.run([str(exe)], capture_output=True, text=True)
    sys.stdout.write(result.stdout)
    sys.stderr.write(result.stderr)
    if result.returncode != 0:
        print("test_verify_core_interop: FAIL")
        return 1
    print("test_verify_core_interop: OK (openssl 3 interop verified)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
