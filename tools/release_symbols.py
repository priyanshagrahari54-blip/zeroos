#!/usr/bin/env python3
"""Cross-check the release ELF symbol table against the link map.

A release ships ``zeroos.elf`` together with ``zeroos.map``. This tool proves
the two describe the same binary under GNU ld's map rules:

* every symbol recorded in the map must exist in the ELF at the same address;
* every global (externally visible) symbol in the ELF must appear in the map
  at the same address;
* the ELF may contain additional *local* symbols (lowercase ``t/b/r/d/a``)
  that GNU ld elides from the map — they are counted and reported, never
  treated as a mismatch.

A stale map (or a stripped/edited ELF shipped beside the wrong map) fails the
check.

Usage:
    python3 tools/release_symbols.py ELF MAP [--quiet]
"""

import argparse
import re
import subprocess
import sys

# Linker-map symbol line: 16-hex address, optional size, symbol name, and an
# optional `= .` suffix for symbols assigned directly in the linker script.
MAP_SYM_RE = re.compile(
    r"^\s+0x([0-9a-fA-F]{16})\s+(?:0x[0-9a-fA-F]+\s+)?"
    r"([A-Za-z_.$][\w.$@]*)\s*(?:=\s*\.\s*)?$")

# Map section/header lines carry a symbol-looking second token; these are the
# names the linker prints for sections and synthetic markers, not ELF symbols.
MAP_IGNORE = {
    "LOAD", "Discarded", "input", "sections", "section", "output", "Memory",
    "Configuration", "Linker", "script", "and", "memory", "map",
}

NM_LINE_RE = re.compile(r"^([0-9a-fA-F]+)\s+([A-Za-z])\s+(\S+)$")


def elf_symbols(elf):
    """Return ({global: addr}, {local: addr}) parsed from ``nm -n``."""
    res = subprocess.run(["nm", "-n", elf], capture_output=True, text=True)
    if res.returncode != 0:
        raise SystemExit("release_symbols: nm failed: " + res.stderr.strip())
    glob, loc = {}, {}
    for line in res.stdout.splitlines():
        m = NM_LINE_RE.match(line.strip())
        if not m:
            continue  # undefined ('U') lines
        addr = int(m.group(1), 16)
        kind, name = m.group(2), m.group(3)
        if kind == "U":
            continue
        if kind.isupper():
            glob[name] = addr
        else:
            loc[name] = addr
    return glob, loc


def map_symbols(map_path):
    """Return {name: address} for every symbol the link map records."""
    out = {}
    with open(map_path, "r", errors="replace") as fh:
        for line in fh:
            m = MAP_SYM_RE.match(line.rstrip("\n"))
            if not m:
                continue
            name = m.group(2)
            if name in MAP_IGNORE:
                continue
            out[name] = int(m.group(1), 16)
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description="Compare ELF symbols with link map")
    ap.add_argument("elf")
    ap.add_argument("map")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args(argv)

    glob, loc = elf_symbols(args.elf)
    map_map = map_symbols(args.map)
    if not map_map:
        sys.stderr.write("release_symbols: no symbols parsed from %s\n" % args.map)
        return 1

    ok = True

    # 1. Map -> ELF: every map symbol must exist at the same address.
    missing_in_elf = [(n, a) for n, a in map_map.items()
                      if n not in glob and n not in loc]
    if missing_in_elf:
        ok = False
        print("FAIL: %d map symbols absent from the ELF (first 10):" %
              len(missing_in_elf))
        for name, addr in sorted(missing_in_elf)[:10]:
            print("  %016x %s" % (addr, name))

    addr_mismatch = []
    for name, addr in map_map.items():
        elf_addr = glob.get(name, loc.get(name))
        if elf_addr is not None and elf_addr != addr:
            addr_mismatch.append((name, addr, elf_addr))
    if addr_mismatch:
        ok = False
        print("FAIL: %d symbols differ in address (first 10):" %
              len(addr_mismatch))
        for name, map_addr, elf_addr in sorted(addr_mismatch)[:10]:
            print("  %s: map=%016x elf=%016x" % (name, map_addr, elf_addr))

    # 2. ELF global -> map: a global symbol missing from the map means the map
    #    was produced from a different link.
    missing_in_map = [(n, a) for n, a in glob.items() if n not in map_map]
    if missing_in_map:
        ok = False
        print("FAIL: %d ELF global symbols absent from the map (first 10):" %
              len(missing_in_map))
        for name, addr in sorted(missing_in_map)[:10]:
            print("  %016x %s" % (addr, name))

    elided_local = sorted(n for n in loc if n not in map_map)

    if ok:
        if not args.quiet:
            print("release_symbols: PASS (%d map symbols match the ELF at the "
                  "same address; %d ELF globals all present; %d linker-elided "
                  "locals)" % (len(map_map), len(glob), len(elided_local)))
        return 0
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
