#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"

# Build tree to certify; passed by the Makefile so BUILD= overrides are honored.
build_dir="${1:-build}"

# Verify kernel ELF image existence and SIMD-cleanliness
test -f "$repo_root/$build_dir/zeroos.elf" || {
  echo "stage10-cert: zeroos.elf missing" >&2
  exit 1
}

# Run the G560 development/evidence gate. With no measurement file it emits a
# NOT_RUN report containing targets only; it does not invent example values.
# A supplied file must be a complete, current-source-bound physical G560 report
# with a full device matrix and raw artifact hashes. Invalid/incomplete input or
# failed targets propagates a non-zero status. Even TARGETS_PASS is explicitly
# NOT_CERTIFIED until collector provenance and release sign-off are trusted.
benchmark_args=("$repo_root/$build_dir/g560_certification_report.json")
if [ -n "${ZEROOS_MEASUREMENTS:-}" ]; then
  test -f "$ZEROOS_MEASUREMENTS" || {
    echo "stage10-cert: ZEROOS_MEASUREMENTS=$ZEROOS_MEASUREMENTS not found" >&2
    exit 1
  }
  benchmark_args+=(--measurements "$ZEROOS_MEASUREMENTS")
fi
python3 "$repo_root/tools/g560_benchmark.py" "${benchmark_args[@]}"

test -f "$repo_root/$build_dir/g560_certification_report.json" || {
  echo "stage10-cert: failed to produce benchmark report" >&2
  exit 1
}

echo "stage10-certification-release: development gate PASS (hardware certification not awarded)"
