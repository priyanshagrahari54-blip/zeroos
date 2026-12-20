#!/usr/bin/env python3
"""Guard for Section AC documentation consistency evidence."""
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


src = (ROOT / "userspace/desktop/src/docledger.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/docledger.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_docledger.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/DOCUMENTATION_CONSISTENCY_LEDGER.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

back = body(src, "int zd_doc_back(")
check("evidence_strength > c->claimed" in back and "strength_refusals" in back,
      "evidence is clamped to the claim strength, over-claims counted")
strength = body(src, "int zd_doc_set_strength(")
check("overclaim_requests" in strength and "DOC_EPERM" in strength,
      "raising a claim above evidence is refused")
supported = body(src, "int zd_doc_claim_supported(")
check("c->backed >= c->claimed" in supported,
      "a claim is supported only when evidence meets its strength")
road = body(src, "int zd_doc_roadmap_agrees(")
check("roadmap_stage == d->code_stage" in road,
      "architecture/document stage agreement is checked")
dev = body(src, "uint32_t zd_doc_tested_devices(")
check("d->devices[i].tested" in dev, "only tested hardware devices are counted")
req = body(src, "int zd_doc_mark_requirement(")
check("c->certification" in req, "requirements and certification are mutually exclusive")
certm = body(src, "int zd_doc_mark_certification(")
check("c->requirement" in certm, "certification cannot be a bare requirement")
linked = body(src, "int zd_doc_certification_linked(")
check("c->certification" in linked and "ZD_DOC_CERTIFIED" in linked,
      "certification items require a certified evidence link")
perf = body(src, "int zd_doc_perf(")
check("workload" in perf and "hardware" in perf and "configuration" in perf and
      "DOC_EINVAL" in perf,
      "performance numbers require workload, hardware and configuration")
compat = body(src, "int zd_doc_compat_register(")
check("versioned" in compat and "DOC_EBUSY" in compat,
      "compatibility matrices are versioned and unique")
lim = body(src, "int zd_doc_security_limitation(")
check("security_limitations++" in lim, "security limitations recorded explicitly")
unsup = body(src, "int zd_doc_unsupported(")
check("unsupported_strength_violations" in unsup and "DOC_EPERM" in unsup,
      "an unsupported feature cannot also be claimed stronger")
retire = body(src, "int zd_doc_retire(")
check("historical = 1" in retire and "replaced_by" in retire,
      "retired designs are marked historical with a replacement")
cons = body(src, "int zd_doc_consistent(")
check("roadmap_stage != d->code_stage" in cons and
      "p->complete" in cons and "versioned" in cons,
      "whole-document consistency fails on any mismatch")

for sym in ["zd_doc_init", "zd_doc_claim", "zd_doc_back",
            "zd_doc_claim_supported", "zd_doc_set_strength", "zd_doc_roadmap",
            "zd_doc_roadmap_agrees", "zd_doc_device", "zd_doc_mark_requirement",
            "zd_doc_mark_certification", "zd_doc_certification_linked",
            "zd_doc_perf", "zd_doc_compat_register",
            "zd_doc_security_limitation", "zd_doc_unsupported",
            "zd_doc_retire", "zd_doc_consistent"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_doc_claim_strength", "test_doc_no_claim_stronger_than_evidence",
         "test_doc_architecture_code_agreement",
         "test_doc_hardware_tested_devices",
         "test_doc_requirements_vs_certification",
         "test_doc_perf_numbers_have_context",
         "test_doc_compat_versioned_matrix",
         "test_doc_security_limitations_explicit",
         "test_doc_unsupported_features_listed",
         "test_doc_retired_designs_historical", "test_doc_whole_consistency"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_docledger_suite" in test and
      "zd_test_docledger_suite" in test_main,
      "docledger suite is wired into the desktop test runner")
check("ZEROOS: documentation consistency ledger passed." in session,
      "Ring-3 session exercises the Section AC ledger")
check("ZEROOS: documentation consistency ledger passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/docledger.c" in makefile and
      "documentation-consistency-policy-test:" in makefile,
      "makefile builds the core and exposes documentation-consistency-policy-test")
check("python3 tools/test_documentation_consistency_policy.py" in workflow,
      "CI runs the Section AC guard")
for path in ["userspace/desktop/include/zeroos/desktop/docledger.h",
             "userspace/desktop/src/docledger.c",
             "userspace/desktop/tests/test_docledger.c",
             "userspace/session/session.c",
             "tools/test_documentation_consistency_policy.py"]:
    check(path in doc, "doc references " + path)
section_ac = gap.split("## AC. DOCUMENTATION CONSISTENCY")[1].split("## AD.")[0]
check(section_ac.count("- [x]") == 11 and "- [ ]" not in section_ac,
      "all 11 Section AC ledger bullets are ticked")

if failures:
    print("documentation-consistency-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("documentation-consistency-policy-test: PASS")
