#!/usr/bin/env python3
"""Regression: X.509 RSA-PSS parameter comparison must be grouped explicitly.

GCC's -Wparentheses treats the ungrouped && within || as an error under
ZEROOS's -Werror policy. The grouping also makes the intended rule clear:
the salt-length comparison applies only to the two RSA-PSS algorithms.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "userspace/desktop/src/zx509.c").read_text(encoding="utf-8")
start = source.index("if (inner_alg != out->sig_alg ||")
end = source.index("return -ZD_EINVAL;", start + len("if (inner_alg != out->sig_alg ||"))
condition = source[start:end]
expected = """if (inner_alg != out->sig_alg ||
            ((inner_alg == ZX509_SIG_RSA_PSS_SHA256 ||
              inner_alg == ZX509_SIG_RSA_PSS_SHA384) &&
             inner_salt != out->pss_salt_len))"""
if expected not in condition:
    raise SystemExit("FAIL: RSA-PSS salt comparison is not explicitly grouped")
if "inner_alg != out->sig_alg ||\n            (inner_alg ==" in condition:
    raise SystemExit("FAIL: ambiguous &&/|| grouping returned")
print("PASS: X.509 RSA-PSS signature algorithm and salt checks are explicitly grouped")
