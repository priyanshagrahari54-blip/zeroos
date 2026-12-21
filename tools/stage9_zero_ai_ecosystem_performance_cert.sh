#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=cert_lib.sh
source "$repo_root/tools/cert_lib.sh"

# Build tree to certify; passed by the Makefile so BUILD= overrides are honored.
build_dir="${1:-build}"
build_root="$(cert_resolve_build "$build_dir")"

required_patterns=(
  "zd_ai_broker_init"
  "zd_ai_submit"
  "zd_ai_drain"
  "zd_ai_safety_init"
  "zd_ai_safety_lock_immutable"
  "zd_ai_safety_plan"
  "zd_ai_safety_execute"
  "zd_ai_safety_rollback"
  "zd_nlp_parse"
  "zd_nlp_command"
  "zd_nlp_drive_update"
  "zd_automation_init"
  "zd_governor_init"
  "zd_metrics_init"
  "zd_fps_init"
  "zd_lifecycle_init"
)

for pattern in "${required_patterns[@]}"; do
  if ! grep -rnF "$pattern" "$repo_root/userspace/desktop" >/dev/null; then
    echo "stage9-ai-perf-cert: missing required marker: $pattern" >&2
    exit 1
  fi
done

# A grep only proves the name appears in a file. The local intent engine is
# claimed to run without an injected backend, so require it to actually be
# linked into the desktop test binary that desktop-check executes.
desktop_tests="$build_root/desktop-tests"
if [ ! -x "$desktop_tests" ]; then
  echo "stage9-ai-perf-cert: missing required binary: $desktop_tests" >&2
  exit 1
fi
# A gate that reads a stale artifact is not a gate. When this script is run
# through `make check` the desktop-check prerequisite guarantees freshness,
# but it is also run directly, so refuse to certify a binary older than the
# sources and headers it is supposed to contain (audit D-61).
for src in "$repo_root"/userspace/desktop/src/*.c \
           "$repo_root"/userspace/desktop/include/zeroos/desktop/*.h \
           "$repo_root"/userspace/include/zeroos/*.h; do
  if [ "$src" -nt "$desktop_tests" ]; then
    echo "stage9-ai-perf-cert: $desktop_tests is older than $src; rebuild it" >&2
    exit 1
  fi
done

# Symbol names must match whole symbols, not a prefix sibling (audit D-60):
# the shared helper anchors the probe at both ends of the nm line.
require_symbols "stage9-ai-perf-cert" "$desktop_tests" \
  zd_nlp_parse zd_nlp_plan zd_nlp_command zd_nlp_drive_update \
  zd_ai_safety_init zd_ai_safety_plan zd_ai_safety_execute \
  zd_ai_safety_rollback

# Run resource core and scheduler stress verification
require_binary "stage9-ai-perf-cert" "$build_dir" resource-core-test

echo "stage9-zero-ai-ecosystem-performance-cert: PASS"
