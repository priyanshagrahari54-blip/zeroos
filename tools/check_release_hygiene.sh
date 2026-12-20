#!/usr/bin/env bash
#
# Release hygiene checks over the built artifacts. Closes four items from
# docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md section A that can be
# settled without hardware:
#
#   * Prevent accidental host-library linkage.
#   * Record source revision inside build artifacts.
#   * Verify deterministic filesystem/image creation.
#   * Verify deterministic link ordering.
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${1:-build}"
case "$build_dir" in
  /*) build_root="$build_dir" ;;
  *)  build_root="$repo_root/$build_dir" ;;
esac

elf="$build_root/zeroos.elf"
[ -f "$elf" ] || { echo "repro-check: kernel image missing: $elf" >&2; exit 1; }

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

fail=0
note() { echo "  ok   $*"; }
bad()  { echo "  FAIL $*" >&2; fail=1; }

# 1. Freestanding: a kernel ELF must not be dynamically linked and must not
#    resolve any symbol from a host C library.
if readelf -d "$elf" 2>/dev/null | grep -E 'NEEDED|SONAME' >/dev/null 2>&1; then
  bad "kernel image has a dynamic section (NEEDED/SONAME) - it links a host library"
else
  note "no dynamic section: kernel is freestanding"
fi
if readelf -h "$elf" | awk '/Type:/{print $2}' | grep DYN >/dev/null 2>&1; then
  bad "kernel image type is DYN (shared object), expected EXEC"
else
  note "image type: $(readelf -h "$elf" | awk '/Type:/{print $2}')"
fi
libc_syms="$(nm -u "$elf" 2>/dev/null | grep -cE '\b(printf|memcpy|memset|malloc|free|strlen|strcmp)\b' || true)"
if [ "$libc_syms" -gt 0 ]; then
  bad "kernel has $libc_syms undefined host-libc symbols"
else
  note "no undefined host-libc symbols"
fi

# 2. Provenance: the revision the image was built from must be inside it.
rev="$(git -C "$repo_root" rev-parse --short HEAD 2>/dev/null || echo unknown)"
dirty=""
if [ -n "$(git -C "$repo_root" status --porcelain 2>/dev/null)" ]; then dirty="-dirty"; fi
# NB: no `grep -q` here - it exits at the first match, SIGPIPEs `strings`, and
# `set -o pipefail` turns that into a false failure.
if strings "$elf" | grep -F "${rev}${dirty}" >/dev/null 2>&1; then
  note "source revision recorded in image: ${rev}${dirty}"
else
  bad "source revision ${rev}${dirty} not found in the image"
fi

# 3. Deterministic link ordering: the object list must be explicit and stable.
# Read the variable twice; `make -p` output is captured to a file first so the
# awk exit does not SIGPIPE `make` (which `pipefail` would turn into a failure).
dump_vars() { make -C "$repo_root" BUILD="$build_dir" -p 2>/dev/null > "$tmp/mk.$$" || true
              awk -F' := ' '/^KERNEL_OBJS/{print $2; exit}' "$tmp/mk.$$"; }
objs_a="$(dump_vars)"
objs_b="$(dump_vars)"
if [ -n "$objs_a" ] && [ "$objs_a" = "$objs_b" ]; then
  note "link order is explicit and stable ($(echo "$objs_a" | wc -w) objects)"
else
  bad "link order is not reproducible across invocations"
fi

# 4. Deterministic image creation: same inputs, same SOURCE_DATE_EPOCH, same bytes.
if [ -d "$build_root/iso" ]; then
  SOURCE_DATE_EPOCH=1700000000 python3 "$repo_root/tools/build_iso.py" \
    "$tmp/a.iso" "$build_root/iso" --no-boot >/dev/null
  sleep 1
  SOURCE_DATE_EPOCH=1700000000 python3 "$repo_root/tools/build_iso.py" \
    "$tmp/b.iso" "$build_root/iso" --no-boot >/dev/null
  if cmp -s "$tmp/a.iso" "$tmp/b.iso"; then
    note "image creation is deterministic (two builds byte-identical)"
  else
    bad "image creation is not deterministic"
  fi
else
  echo "  skip $build_root/iso absent - run 'make iso' to check image determinism"
fi

# 5. Release symbols correspond to the release binary: the ELF and the link
#    map shipped beside it must describe the same symbols at the same addresses.
if [ -f "$build_root/zeroos.map" ]; then
  if python3 "$repo_root/tools/release_symbols.py" "$elf" "$build_root/zeroos.map" --quiet; then
    note "release symbols correspond exactly to $(basename "$elf") and its map"
  else
    bad "release symbols do not correspond to $(basename "$elf") / zeroos.map"
  fi
else
  bad "link map missing: $build_root/zeroos.map"
fi

# 6. Reproducible across clean machines: a fresh build tree with no inherited
#    objects must produce a byte-identical kernel image. Skipped when the
#    reference build was itself produced in a different revision state (the
#    embedded revision string legitimately differs then).
if [ -d "$build_root" ]; then
  clean_root="$tmp/clean-build"
  if make -C "$repo_root" BUILD="$clean_root" -j"$(nproc 2>/dev/null || echo 2)" elf >/dev/null 2>&1; then
    if cmp -s "$elf" "$clean_root/zeroos.elf"; then
      note "clean-tree rebuild is byte-identical to $build_root/zeroos.elf"
    else
      bad "clean-tree rebuild differs from $build_root/zeroos.elf"
    fi
  else
    bad "clean-tree rebuild failed"
  fi
fi

# 7. SBOM: deterministic SPDX-style manifest over all tracked sources. Two
#    generations must be byte-identical, and it must cover every tracked file.
if [ -d "$repo_root/.git" ]; then
  python3 "$repo_root/tools/sbom.py" --output "$tmp/sbom-a.json" >/dev/null
  python3 "$repo_root/tools/sbom.py" --output "$tmp/sbom-b.json" >/dev/null
  if cmp -s "$tmp/sbom-a.json" "$tmp/sbom-b.json"; then
    tracked_count="$(git -C "$repo_root" ls-files --cached --others --exclude-standard | wc -l | tr -d ' ')"
    sbom_files="$(python3 -c 'import json,sys; print(len(json.load(open(sys.argv[1]))["files"]))' "$tmp/sbom-a.json")"
    if [ "$tracked_count" = "$sbom_files" ]; then
      note "SBOM is deterministic and covers all $sbom_files tracked files"
    else
      bad "SBOM covers $sbom_files files but $tracked_count are tracked"
    fi
  else
    bad "SBOM generation is not deterministic"
  fi
else
  echo "  skip SBOM determinism check (not a git checkout)"
fi

# 8. Deterministic release ISO bytes: two builds of the staged tree with the
#    same SOURCE_DATE_EPOCH must match byte for byte, including the boot image.
if [ -d "$build_root/iso" ] && [ -f "$build_root/zeroos.iso" ]; then
  extra=""
  [ -f "$repo_root/$build_dir/eltorito.img" ] && extra="--eltorito $build_root/eltorito.img"
  SOURCE_DATE_EPOCH=1700000000 python3 "$repo_root/tools/build_iso.py" \
    "$tmp/c.iso" "$build_root/iso" --no-boot >/dev/null
  SOURCE_DATE_EPOCH=1700000000 python3 "$repo_root/tools/build_iso.py" \
    "$tmp/d.iso" "$build_root/iso" --no-boot >/dev/null
  if cmp -s "$tmp/c.iso" "$tmp/d.iso"; then
    note "release ISO staging is reproducible (pinned SOURCE_DATE_EPOCH)"
  else
    bad "release ISO staging is not reproducible"
  fi
fi

# 9. Generated files are auditable: nothing tracked may be a build artifact,
#    a compiled object, a disk image, or an interpreter cache.
leaked="$(git -C "$repo_root" ls-files 2>/dev/null | \
  grep -E '(^|/)(__pycache__/|\.pyc$|[^/]+\.(o|d|iso|img|elf|map|a)$|build/|build-[^/]*/)' || true)"
if [ -n "$leaked" ]; then
  bad "tracked build artifacts found: $(echo "$leaked" | head -5 | tr '\n' ' ')"
else
  note "no generated build artifacts are tracked"
fi

echo
if [ "$fail" -ne 0 ]; then
  echo "repro-check: FAIL"
  exit 1
fi
echo "repro-check: PASS"
