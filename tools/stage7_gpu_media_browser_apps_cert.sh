#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=cert_lib.sh
source "$repo_root/tools/cert_lib.sh"

# Build tree to certify; passed by the Makefile so BUILD= overrides are honored.
build_dir="${1:-build}"
build_root="$(cert_resolve_build "$build_dir")"

required_patterns=(
  "zd_compositor_present"
  "zd_compositor_damage"
  "zd_browser_open"
  "zd_browser_event"
  "zd_media_init"
  "zd_perf_center_assess"
  "zd_term_write"
  "zd_fm_init"
  "zd_notes_init"
  "zd_pdf_open"
  "zd_study_init"
  "zd_capsule_post"
  "zd_cc_select_section"
  "zd_bp_background_begin_work"
  "zd_bp_background_work_step"
  "zd_bp_background_suspend"
  "zd_bp_background_resume"
  "zd_bp_background_cancel"
  "zd_bp_background_work_query"
)

for pattern in "${required_patterns[@]}"; do
  if ! grep -rnF "$pattern" "$repo_root/userspace/desktop" >/dev/null; then
    echo "stage7-gpu-media-cert: missing required marker: $pattern" >&2
    exit 1
  fi
done

# A grep only proves the name appears in a source file (audit D-61): a comment
# or dead declaration would satisfy it. Every marker must also be a defined
# symbol in the desktop test binary that is actually executed below.
desktop_tests="$build_root/desktop-tests"
require_symbols "stage7-gpu-media-cert" "$desktop_tests" "${required_patterns[@]}"

# Run desktop display / audio / input core test binaries
require_binary "stage7-gpu-media-cert" "$build_dir" display-core-test audio-core-test input-core-test

# Guest proof for cancellable/suspendable background work: the
# in-guest session self-test and its boot milestone must exist (the
# CI boot gate asserts the milestone in QEMU).
grep -F "session background work cancellable passed" "$repo_root/userspace/session/session.c" >/dev/null || {
  echo "stage7-gpu-media-cert: session guest test missing: background work cancellable" >&2
  exit 1
}
grep -F "session background work cancellable passed" "$repo_root/tools/boot_milestones.txt" >/dev/null || {
  echo "stage7-gpu-media-cert: boot milestone missing: background work cancellable" >&2
  exit 1
}

echo "stage7-gpu-media-browser-apps-cert: source/host checks PASS (GPU/media/browser hardware certification not awarded)"
