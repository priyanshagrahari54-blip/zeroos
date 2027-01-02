#!/usr/bin/env python3
"""Regression for TLS 1.3 EC-leaf certificate metadata.

The fixture has an EC subject key signed by an RSA root.  key_is_ec
describes the subject public key; sig_alg describes the certificate
signature made by the issuer.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "userspace/desktop/tests/test_ztls13.c").read_text(encoding="utf-8")
expected = "ZD_CHECK(leaf.key_is_ec == 1 && leaf.sig_alg == ZX509_SIG_RSA_PKCS1_SHA256);"
if expected not in source:
    raise SystemExit("FAIL: EC leaf test does not assert RSA issuer signature metadata")
if "leaf.sig_is_ecdsa" in source:
    raise SystemExit("FAIL: test references removed zx509_cert.sig_is_ecdsa member")
print("PASS: EC subject key and RSA certificate signature metadata are distinguished")
