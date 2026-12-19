#!/usr/bin/env python3
"""Generate a deterministic SPDX-2.3-style SBOM for ZEROOS.

Hashes every tracked repository file (and any not-yet-staged source file,
excluding gitignored build outputs) and records the host tool versions used
to build the release, so a shipped artifact's provenance can be re-derived.

Determinism: output is sorted and timestamp-free apart from the ISO-8601
rendering of the HEAD commit timestamp, so two runs on the same revision
produce byte-identical output. ``--digest-only`` prints the source digest
(SHA-256 over the sorted path/hash pairs) for quick comparison.

Usage:
    python3 tools/sbom.py [--output PATH] [--check PATH] [--digest-only]
"""

import argparse
import hashlib
import json
import os
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# Host tools whose presence/version shapes the build output.
HOST_TOOLS = ("gcc", "ld", "as", "objcopy", "objdump", "readelf", "nm",
              "strings", "python3", "make", "sha256sum")

# Tracked paths that are documentation/assets rather than build inputs; still
# hashed (provenance covers the whole tree) — nothing is excluded.
NS_BASE = "https://github.com/priyanshagrahari54-blip/zeroos/spdx"


def run(args, cwd=ROOT):
    return subprocess.run(args, cwd=str(cwd), capture_output=True, text=True)


def tracked_files():
    res = run(["git", "ls-files", "-z", "--cached", "--others",
               "--exclude-standard"])
    if res.returncode != 0:
        raise SystemExit("sbom: git ls-files failed: " + res.stderr.strip())
    paths = [p for p in res.stdout.split("\0") if p]
    return sorted(paths)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def revision():
    res = run(["git", "rev-parse", "HEAD"])
    return res.stdout.strip() if res.returncode == 0 else "unknown"


def commit_time():
    res = run(["git", "log", "-1", "--format=%ct", "HEAD"])
    try:
        ts = int(res.stdout.strip())
    except ValueError:
        ts = 0
    return datetime.fromtimestamp(ts, tz=timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def host_tools():
    out = []
    for tool in HOST_TOOLS:
        res = run(["sh", "-c", "command -v %s >/dev/null 2>&1" % tool])
        if res.returncode != 0:
            out.append({"name": tool, "version": "absent"})
            continue
        ver = run([tool, "--version"])
        first = (ver.stdout.splitlines() or [""])[0].strip()
        out.append({"name": tool, "version": first or "unknown"})
    return out


def build_document():
    rev = revision()
    files = []
    digest = hashlib.sha256()
    for idx, rel in enumerate(tracked_files(), start=1):
        full = ROOT / rel
        if not full.exists():
            # Deleted-but-tracked working-tree drift: record explicitly.
            h = "0" * 64
        else:
            h = sha256_file(full)
        digest.update(rel.encode("utf-8") + b"\0" + h.encode("ascii") + b"\n")
        files.append({
            "SPDXID": "SPDXRef-File-%04d" % idx,
            "fileName": rel,
            "checksums": [{"algorithm": "SHA256", "checksumValue": h}],
            "licenseConcluded": "MIT",
            "copyrightText": "NOASSERTION",
        })
    pkg_id = "SPDXRef-Package-zeroos"
    doc = {
        "spdxVersion": "SPDX-2.3",
        "dataLicense": "CC0-1.0",
        "SPDXID": "SPDXRef-DOCUMENT",
        "name": "zeroos-%s" % rev[:12],
        "documentNamespace": "%s/%s" % (NS_BASE, rev),
        "creationInfo": {
            "created": commit_time(),
            "creators": ["Tool: tools/sbom.py"],
        },
        "documentDescribes": [pkg_id],
        "packages": [{
            "SPDXID": pkg_id,
            "name": "zeroos",
            "versionInfo": rev,
            "downloadLocation": "NOASSERTION",
            "filesAnalyzed": True,
            "licenseConcluded": "MIT",
            "licenseDeclared": "MIT",
            "copyrightText": "NOASSERTION",
            "comment": "Bundled third-party components: none. "
                       "See docs/ZEROOS_MASTER/THIRD_PARTY.md.",
        }],
        "relationships": [{
            "spdxElementId": "SPDXRef-DOCUMENT",
            "relationshipType": "DESCRIBES",
            "relatedSpdxElement": pkg_id,
        }],
        "files": files,
        "hostTools": host_tools(),
        "sourceDigest": {
            "algorithm": "SHA256",
            "value": digest.hexdigest(),
            "scope": "sorted '<path>\\0<sha256>\\n' over all tracked files",
        },
    }
    return doc


def render(doc):
    return json.dumps(doc, indent=2, sort_keys=True, ensure_ascii=True) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description="Generate ZEROOS SBOM")
    ap.add_argument("--output", help="write SBOM JSON to this path")
    ap.add_argument("--check", help="compare against an existing SBOM file")
    ap.add_argument("--digest-only", action="store_true",
                    help="print only the source digest")
    args = ap.parse_args(argv)

    doc = build_document()
    text = render(doc)

    if args.digest_only:
        print(doc["sourceDigest"]["value"])
        return 0

    if args.check:
        existing = Path(args.check).read_text()
        if existing != text:
            sys.stderr.write("sbom: %s does not match current tree\n" % args.check)
            return 1
        print("sbom: %s matches current tree (%d files, digest %s)" % (
            args.check, len(doc["files"]), doc["sourceDigest"]["value"]))
        return 0

    if args.output:
        out = Path(args.output)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(text)
        print("sbom: wrote %s (%d files, digest %s)" % (
            out, len(doc["files"]), doc["sourceDigest"]["value"]))
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
