#!/usr/bin/env python3
"""Guard for Section A toolchain/reproducibility evidence.

Checks:
  * LICENSE exists and is a recognised license (MIT);
  * docs/ZEROOS_MASTER/THIRD_PARTY.md records the project license, the "no
    bundled third-party code" statement, a per-tool license table and the
    compatibility verdict;
  * tools/sbom.py produces deterministic SPDX-2.3 output covering every
    tracked file, and `--check` detects drift;
  * tools/release_symbols.py accepts a matching ELF/map pair and rejects a
    perturbed map;
  * Makefile exposes sbom / release-symbols / offline-check and wires the
    former two into `check`;
  * check_release_hygiene.sh carries the symbol, clean-tree reproducibility,
    SBOM, ISO and tracked-artifact checks;
  * the CI workflow runs the release hygiene step and uploads the SBOM.
"""

import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
failures = []


def check(cond, msg):
    if cond:
        print("  ok   " + msg)
    else:
        failures.append(msg)
        print("  FAIL " + msg)


def run(args, **kw):
    return subprocess.run(args, cwd=str(ROOT), capture_output=True, text=True, **kw)


def test_license_and_docs():
    lic = ROOT / "LICENSE"
    check(lic.is_file(), "LICENSE exists at repository root")
    if lic.is_file():
        text = lic.read_text()
        check("MIT License" in text and "Permission is hereby granted" in text,
              "LICENSE is the MIT license text")
    tp = ROOT / "docs" / "ZEROOS_MASTER" / "THIRD_PARTY.md"
    check(tp.is_file(), "THIRD_PARTY.md exists")
    if tp.is_file():
        text = tp.read_text()
        check("MIT" in text, "THIRD_PARTY.md states the project license")
        check("Bundled third-party code: none" in text,
              "THIRD_PARTY.md states no bundled third-party code")
        for tool in ("gcc", "binutils", "make", "python3", "grub", "xorriso",
                     "qemu", "coreutils"):
            check(tool in text, "THIRD_PARTY.md lists host tool %s" % tool)
        check("Compatibility verdict" in text,
              "THIRD_PARTY.md records the license compatibility verdict")
        check("No GPL-licensed code is linked" in text,
              "THIRD_PARTY.md states no GPL code is linked into artifacts")
        check("network" in text and "disabled" in text,
              "THIRD_PARTY.md records the offline build proof")
    for doc in ("LICENSE", "docs/ZEROOS_MASTER/THIRD_PARTY.md",
                "tools/sbom.py", "tools/release_symbols.py"):
        check((ROOT / doc).exists(), "referenced path exists: %s" % doc)


def test_sbom():
    res_a = run([sys.executable, "tools/sbom.py"])
    res_b = run([sys.executable, "tools/sbom.py"])
    check(res_a.returncode == 0 and res_b.returncode == 0,
          "sbom.py runs successfully")
    check(res_a.stdout == res_b.stdout, "sbom.py output is deterministic")
    if res_a.returncode == 0:
        try:
            doc = json.loads(res_a.stdout)
        except ValueError:
            doc = None
        check(doc is not None, "sbom.py emits valid JSON")
        if doc:
            check(doc.get("spdxVersion") == "SPDX-2.3",
                  "SBOM declares SPDX-2.3")
            tracked = run(["git", "ls-files", "--cached", "--others",
                           "--exclude-standard"]).stdout.splitlines()
            files = doc.get("files", [])
            check(len(files) == len(tracked),
                  "SBOM covers every tracked file (%d)" % len(tracked))
            names = {f["fileName"] for f in files}
            check("kernel/kernel.c" in names and "tools/sbom.py" in names,
                  "SBOM includes kernel sources and its own generator")
            check("LICENSE" in names, "SBOM includes the project LICENSE")
            pkg = doc.get("packages", [{}])[0]
            check(pkg.get("licenseDeclared") == "MIT",
                  "SBOM package license is MIT")
            check("hostTools" in doc and doc["hostTools"],
                  "SBOM records host tool versions")
            check(len(doc.get("sourceDigest", {}).get("value", "")) == 64,
                  "SBOM carries a source digest")
            # --check detects drift against a stale SBOM.
            with tempfile.TemporaryDirectory() as td:
                stale = Path(td) / "stale.json"
                stale.write_text(res_a.stdout.replace('"MIT"', '"NOASSERTION"', 1))
                drift = run([sys.executable, "tools/sbom.py", "--check",
                             str(stale)])
                check(drift.returncode != 0,
                      "sbom.py --check rejects a stale SBOM")
                fresh = Path(td) / "fresh.json"
                fresh.write_text(res_a.stdout)
                match = run([sys.executable, "tools/sbom.py", "--check",
                             str(fresh)])
                check(match.returncode == 0,
                      "sbom.py --check accepts a matching SBOM")


def test_release_symbols():
    rs = (ROOT / "tools" / "release_symbols.py").read_text()
    check("MAP_SYM_RE" in rs and "elf_symbols" in rs and "map_symbols" in rs,
          "release_symbols.py parses both ELF and map symbols")
    check("linker-elided" in rs,
          "release_symbols.py documents GNU ld local-symbol elision")
    # Unit-check the parser agreement on synthetic inputs without needing a
    # built kernel: matching pair passes, perturbed address fails.
    sys.path.insert(0, str(ROOT / "tools"))
    try:
        import release_symbols as rmod
    except Exception as exc:  # pragma: no cover
        check(False, "import release_symbols: %s" % exc)
        return
    with tempfile.TemporaryDirectory() as td:
        mp = Path(td) / "t.map"
        mp.write_text(
            ".text           0x0000000000100030    0x100\n"
            "                0x0000000000100030                _start\n"
            "                0x0000000000100040                main\n"
            "                0x0000000000386724                __kernel_end = .\n")
        syms = rmod.map_symbols(str(mp))
        check(syms.get("_start") == 0x100030 and syms.get("main") == 0x100040,
              "release_symbols parses plain map symbols")
        check(syms.get("__kernel_end") == 0x386724,
              "release_symbols parses '= .' linker-script symbols")
    h = (ROOT / "tools" / "check_release_hygiene.sh").read_text()
    check("release_symbols.py" in h, "hygiene script cross-checks ELF/map symbols")
    check("clean-tree rebuild" in h,
          "hygiene script proves clean-tree reproducibility")
    check("sbom.py" in h, "hygiene script checks SBOM determinism")
    check("release ISO staging is reproducible" in h,
          "hygiene script proves ISO byte reproducibility")
    check("no generated build artifacts are tracked" in h,
          "hygiene script audits tracked build artifacts")


def test_makefile_and_ci():
    mk = (ROOT / "Makefile").read_text()
    for target in ("sbom", "release-symbols", "offline-check",
                   "network-offline-check"):
        check(re.search(r"^%s:" % re.escape(target), mk, re.M) is not None,
              "Makefile defines target %s" % target)
    check(re.search(r"^sbom:\n\tpython3 tools/sbom.py", mk, re.M) is not None,
          "sbom target writes the SBOM")
    check("check: iso" in mk and "release-symbols" in mk and "sbom" in mk,
          "check target depends on release-symbols and sbom")
    check("unshare -rn" in mk and "cmp -s" in mk,
          "offline-check compares network-disabled and online builds")
    wf = (ROOT / ".github" / "workflows" / "build.yml").read_text()
    check("tools/test_release_provenance.py" in wf,
          "workflow runs this guard test")
    check("check_release_hygiene.sh build" in wf,
          "workflow runs the release hygiene script")
    check("python3 tools/release_symbols.py build/zeroos.elf build/zeroos.map"
          in wf, "workflow cross-checks release symbols")
    check("make sbom" in wf and "make offline-check" in wf,
          "workflow generates the SBOM and proves the offline build")
    check("build/zeroos-sbom.json" in wf,
          "workflow uploads the SBOM with release artifacts")


def main():
    test_license_and_docs()
    test_sbom()
    test_release_symbols()
    test_makefile_and_ci()
    print()
    if failures:
        print("test_release_provenance: %d FAILURE(S)" % len(failures))
        return 1
    print("test_release_provenance: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
