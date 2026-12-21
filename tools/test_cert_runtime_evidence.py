#!/usr/bin/env python3
"""Source-contract regression for audit D-04: stage markers must be runtime evidence.

The stage certification gates used to prove a runtime property ("the self-test
printed X") with `grep -rqF X <sources>`, which is only a necessary condition:
a literal that survives in a comment, or in code that was never compiled into
the image, satisfied the gate. The fix has three parts:

  * `cert_lib.sh:require_marker` matches comment-stripped source, so a
    comment-only string no longer passes;
  * `cert_lib.sh:require_compiled` requires the literal to be present in the
    bytes of a linked artifact (the kernel ELF, or the embedded session probe
    image), so dead source text no longer passes;
  * the stages that own boot milestones pair the source markers with the
    `require_compiled` proof, and those same milestones are asserted against
    captured guest serial output by `tools/boot_test.sh`
    (`tools/boot_milestones.txt`) — the only gate that executes kernel code.

Run: python3 tools/test_cert_runtime_evidence.py
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
CERT_LIB = (ROOT / "tools/cert_lib.sh").read_text(encoding="utf-8")
STRIPPER = ROOT / "tools/cert_strip_comments.py"
BOOT = (ROOT / "tools/boot_milestones.txt").read_text(encoding="utf-8")
STAGE_FILES = sorted((ROOT / "tools").glob("stage*.sh"))

# --- the helper changes -----------------------------------------------------
assert STRIPPER.exists(), "cert_strip_comments.py helper is missing"
assert "cert_strip_comments" in CERT_LIB
assert "cert_strip_files" in CERT_LIB
assert "require_compiled()" in CERT_LIB, "require_compiled helper missing"
# require_marker must strip comments before matching, and must not run `grep -q`
# in a pipeline (pipefail would report the SIGPIPE as a missing marker).
assert "cert_strip_comments" in CERT_LIB[CERT_LIB.index("require_marker()"):]
assert "grep -qF \"$pattern\" <(" not in CERT_LIB
# require_compiled must search the artifact bytes, not the sources.
compiled = CERT_LIB[CERT_LIB.index("require_compiled()"):]
assert 'grep -aqF "$marker"' in compiled

# --- the stripper actually strips comments and keeps string literals -------
import subprocess, sys, tempfile
sample = 'char *u = "http://x/*y*/"; // marker_here\n/* marker_block */\nint k;\n'
with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as fh:
    fh.write(sample)
    sample_path = fh.name
out = subprocess.run([sys.executable, str(STRIPPER), sample_path],
                     capture_output=True, text=True, check=True).stdout
assert "marker_here" not in out, "line comment was not stripped"
assert "marker_block" not in out, "block comment was not stripped"
assert "http://x/*y*/" in out, "string literal was damaged by comment stripping"
Path(sample_path).unlink()

# --- every stage pairs its markers with compiled-artifact + runtime gate ----
# Boot milestones are BRE/ERE lines matched against the guest serial log, so a
# marker can be covered by a regex line (e.g. an alternation for a degraded
# path) rather than by an exact literal.
BOOT_LINES = [l.strip() for l in BOOT.splitlines()
              if l.strip() and not l.strip().startswith("#")
              and not l.strip().startswith("never:")]


def covered_by_boot_gate(marker):
    for line in BOOT_LINES:
        pattern = line[3:] if line.startswith("re:") else line
        # boot_test.sh greps milestones as BRE, where "(" is a literal, so an
        # exact literal match is the common case.
        if marker in pattern or pattern in marker:
            return True
        try:
            if re.search(pattern, marker):
                return True
        except re.error:
            continue
    return False


def markers_of(text):
    out = []
    for m in re.finditer(
        r'require_marker\s+("[^"]*")\s+((?:[^\\]|\\\n)*?)\s*--\s*'
        r'((?:(?:[^\\]|\\\n)*?))(?=\n\n|\n#|\nrequire|\necho|\nfor|\nif)',
        text, re.S):
        out += re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(3))
    return out


def compiled_markers(text):
    out = []
    for m in re.finditer(r'require_compiled\s+"[^"]*"\s+(?:(?:[^\\]|\\\n)*?)\s*--\s*'
                         r'((?:(?:[^\\]|\\\n)*?))(?=\n\n|\n#|\necho)', text, re.S):
        out += re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))
    return out


# Stages that own guest-visible boot milestones must prove them at link time.
STAGES_REQUIRING_COMPILED = {
    "stage1_scheduler_cert.sh", "stage2_userspace_cert.sh",
    "stage3_storage_cert.sh", "stage4_hardware_cert.sh",
    "stage5_desktop_cert.sh", "stage6_security_update_recovery_cert.sh",
}
seen = set()
for path in STAGE_FILES:
    if path.name not in STAGES_REQUIRING_COMPILED:
        continue
    seen.add(path.name)
    text = path.read_text(encoding="utf-8")
    compiled_markers_list = compiled_markers(text)
    assert compiled_markers_list, (
        "%s: no require_compiled runtime evidence (audit D-04)" % path.name)
    for marker in compiled_markers_list:
        assert "ZEROOS" in marker, (
            "%s: compiled marker is not a guest-visible milestone: %r"
            % (path.name, marker))
        # ...and the same milestone must be asserted against captured serial
        # output by the boot gate, otherwise the pair proves nothing runtime.
        assert covered_by_boot_gate(marker), (
            "%s: compiled marker is not asserted by tools/boot_test.sh: %r"
            % (path.name, marker))
        assert markers_of(text), (
            "%s: require_compiled without any source marker" % path.name)
assert seen == STAGES_REQUIRING_COMPILED, (
    "missing stage cert scripts: %s" % (STAGES_REQUIRING_COMPILED - seen))

# --- require_marker now rejects a comment-only marker at runtime ------------
assert "comments excluded" in CERT_LIB, (
    "require_marker no longer reports that comment-only markers are rejected")

print("stage cert runtime-evidence contract: PASS")
