#!/usr/bin/env python3
"""Source-contract regression for audit D-59, D-60 and D-61.

The stage certification scripts were the weakest link in the evidence chain:

  * D-59: stages 6-10 joined `$repo_root/$build_dir` by hand, so an absolute
    `BUILD=` produced a doubled path and every stage failed to find its
    binaries when invoked directly (stages 1-5 already used the shared
    `cert_resolve_build` helper).
  * D-60: stage9 proved a linked symbol with `grep -F " T $symbol"`, an
    unanchored substring match that also accepts a prefixed sibling such as
    `zd_nlp_parse_ex`.
  * D-61: stages 6-8 accepted a raw source-text grep as proof that an
    enforcement point exists (a comment or dead declaration satisfied it),
    and stage9's freshness gate compared only against `.c` sources, so a
    header change could certify a stale binary.

The fix routes every stage through `cert_lib.sh`, uses the anchored
`require_symbols` helper, and requires the markers to be linked into the
binaries the stage actually executes.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

STAGES = {
    6: ROOT / "tools/stage6_security_update_recovery_cert.sh",
    7: ROOT / "tools/stage7_gpu_media_browser_apps_cert.sh",
    8: ROOT / "tools/stage8_windows_android_gaming_cert.sh",
    9: ROOT / "tools/stage9_zero_ai_ecosystem_performance_cert.sh",
    10: ROOT / "tools/stage10_certification_release.sh",
}
texts = {n: p.read_text(encoding="utf-8") for n, p in STAGES.items()}

# --- D-59: every stage resolves the build directory via cert_lib ----------
for n, text in texts.items():
    assert 'source "$repo_root/tools/cert_lib.sh"' in text, (
        "stage%d must source the shared cert helpers (D-59)" % n)
    assert ('build_root="$(cert_resolve_build "$build_dir")"' in text or
            '$(cert_resolve_build "$build_dir")' in text), (
        "stage%d must resolve BUILD= through cert_resolve_build (D-59)" % n)
    assert '$repo_root/$build_dir' not in text, (
        "stage%d must not join the repo root and BUILD= by hand (D-59)" % n)

# --- D-60: stage9 anchors its linked-symbol probe -------------------------
nine = texts[9]
assert 'grep -F " T $symbol"' not in nine, (
    "stage9's unanchored symbol grep must be replaced (D-60)")
assert 'require_symbols "stage9-ai-perf-cert" "$desktop_tests"' in nine, (
    "stage9 must prove symbols with the anchored helper (D-60)")
assert "zd_nlp_parse" in nine

# --- D-61: markers must be linked, and freshness covers headers ------------
for n in (6, 7, 8):
    assert "require_symbols " in texts[n], (
        "stage%d must prove marker symbols at link time (D-61)" % n)
seven = texts[7]
assert 'require_symbols "stage7-gpu-media-cert" "$desktop_tests"' in seven
assert '"${required_patterns[@]}"' in seven, (
    "stage7 must require every marker as a linked symbol, not a sample")
eight = texts[8]
assert 'require_symbols "stage8-compat-cert" "$compat_tests"' in eight
assert "zpe_validate zpe_parse_imports zpe_bind_imports" in eight
assert "zcompat_thread_create zcompat_thread_suspend" in eight
six = texts[6]
assert "net_fw_check_ipv6" in six and "sandbox_enforce_all" in six
assert "zd_update_verify_payload" in six
# stage 9's staleness loop must include headers as well as sources
assert 'userspace/desktop/include/zeroos/desktop/*.h' in nine, (
    "stage9's freshness gate must cover headers (D-61)")
assert 'userspace/include/zeroos/*.h' in nine

# --- the shared helper is still anchored (the D-60 root cause) -------------
cert_lib = (ROOT / "tools/cert_lib.sh").read_text(encoding="utf-8")
assert 'grep -qE "(^|[[:space:]])${sym}\\$"' in cert_lib, (
    "cert_lib.require_symbols lost its anchored symbol match")

print("stage cert evidence-strength contract: PASS")
