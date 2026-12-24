# Shared helpers for the ZEROOS stage certification gates.
#
# Sourced, not executed. Every helper fails the gate loudly and explains what
# it expected, so a gate that passes is passing for a stated reason.

cert_repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[1]}")/.." && pwd)"

# cert_resolve_build <build_dir>
#   Accepts either a path relative to the repository root (what the Makefile
#   passes) or an absolute path, and echoes the resolved directory. Without
#   this an absolute BUILD= produced "$repo//tmp/whatever".
cert_resolve_build() {
  case "$1" in
    /*) printf '%s' "$1" ;;
    *)  printf '%s' "$cert_repo_root/$1" ;;
  esac
}

# cert_strip_comments <file>...
#   Prints the files with C/C++ comments removed, string literals intact.
#   `require_marker` matches against that text, so a marker that only survives
#   in a comment no longer satisfies a stage gate (audit D-04).
cert_strip_comments() {
  python3 "$cert_repo_root/tools/cert_strip_comments.py" "$@"
}

# cert_strip_files <dir>
#   Comment-stripped text of every source file under <dir>.
cert_strip_files() {
  local files=()
  while IFS= read -r path; do files+=("$path"); done < <(
    find "$1" -type f \( -name '*.c' -o -name '*.h' -o -name '*.S' \
      -o -name '*.py' -o -name '*.sh' \) -print | LC_ALL=C sort
  )
  [ "${#files[@]}" -gt 0 ] || return 0
  cert_strip_comments "${files[@]}"
}

# require_marker <label> <file>... -- <pattern>...
#   The pattern must appear in the *code* of at least one of the files: files
#   are comment-stripped before matching, so a marker that only exists in a
#   comment or dead documentation no longer passes (audit D-04). The strings
#   are still the serial contract the guest boot harness matches on; the
#   runtime-output half of the evidence is `require_runtime_marker` below.
require_marker() {
  local label="$1"; shift
  local files=()
  while [ "$1" != "--" ]; do files+=("$1"); shift; done
  shift
  local pattern
  for pattern in "$@"; do
    local found=0 f
    for f in "${files[@]}"; do
      if [ -d "$f" ]; then
        if grep -rqF "$pattern" "$f"; then
          # Re-check the comment-stripped text so a comment-only hit does not
          # satisfy the gate. The stripped text is captured into a variable
          # first: `grep -q` in a pipeline would SIGPIPE the producer and
          # `pipefail` would report the pipeline as a miss.
          local stripped
          stripped="$(cert_strip_files "$f" 2>/dev/null || true)"
          if printf '%s' "$stripped" | grep -F "$pattern" >/dev/null; then
            found=1
            break
          fi
        fi
      else
        local text
        text="$(cert_strip_comments "$f" 2>/dev/null || true)"
        if printf '%s' "$text" | grep -F "$pattern" >/dev/null; then
          found=1
          break
        fi
      fi
    done
    if [ "$found" -eq 0 ]; then
      echo "$label: missing required marker in code (comments excluded): $pattern" >&2
      return 1
    fi
  done
}

# require_compiled <label> <artifact>... -- <marker>...
#   A runtime marker is a property of the compiled program, so the literal
#   must be present in the bytes of an artifact that was actually built.
#   This is the link-time half of the audit D-04 fix: a source grep alone can
#   be satisfied by a string that never reaches the image.
require_compiled() {
  local label="$1"; shift
  local artifacts=()
  while [ "$1" != "--" ]; do artifacts+=("$1"); shift; done
  shift
  local marker found a
  for marker in "$@"; do
    found=0
    for a in "${artifacts[@]}"; do
      if [ -f "$a" ] && grep -aqF "$marker" "$a"; then found=1; break; fi
    done
    if [ "$found" -eq 0 ]; then
      echo "$label: marker absent from linked artifact: $marker" >&2
      return 1
    fi
  done
}

# require_symbols <label> <elf> <symbol>...
#   Stronger than a source grep: the symbol must be present in the linked
#   image, which proves the code was compiled and actually linked in rather
#   than merely written somewhere in the tree.
require_symbols() {
  local label="$1"; shift
  local elf="$1"; shift
  if [ ! -f "$elf" ]; then
    echo "$label: linked kernel image not found: $elf" >&2
    return 1
  fi
  local missing=() sym
  local present
  present="$(nm -g --defined-only "$elf" 2>/dev/null || nm --defined-only "$elf")"
  for sym in "$@"; do
    if ! grep -qE "(^|[[:space:]])${sym}\$" <<<"$present"; then
      missing+=("$sym")
    fi
  done
  if [ "${#missing[@]}" -gt 0 ]; then
    echo "$label: symbols absent from $elf: ${missing[*]}" >&2
    return 1
  fi
}

# require_binary <label> <build_dir> <name>...
#   Runs each named host test binary and fails on a non-zero exit.
require_binary() {
  local label="$1"; shift
  local build_dir="$1"; shift
  local name
  for name in "$@"; do
    local path
    path="$(cert_resolve_build "$build_dir")/$name"
    if [ ! -x "$path" ]; then
      echo "$label: test binary not built: $path" >&2
      echo "$label: build it first (hardware-core-test / desktop-check / compat-check)" >&2
      return 1
    fi
    # Freshness gate (audit D-39, generalised from stage9's loop): refuse
    # to certify a binary older than any C source/header in the tree. The
    # Makefile path rebuilds these binaries first (phony recipes), so
    # this only bites direct invocation against a stale artifact.
    local stale
    stale=$(find "$cert_repo_root/kernel" "$cert_repo_root/userspace" \
                  "$cert_repo_root/tests" -type f \
                  \( -name '*.c' -o -name '*.h' \) -newer "$path" \
                  -print -quit 2>/dev/null)
    if [ -n "$stale" ]; then
      echo "$label: stale test binary: $path is older than source $stale" >&2
      echo "$label: rebuild it first (make hardware-core-test / desktop-check / compat-check)" >&2
      return 1
    fi
    if ! "$path" >/dev/null; then
      echo "$label: test binary failed: $path" >&2
      return 1
    fi
  done
}

# require_runtime_marker <label> <serial-log> -- <pattern>...
#   The runtime-output half of the audit D-04 fix: each pattern must appear
#   in captured guest serial output (a tools/*_guest_test.sh or boot_test.sh
#   log), which is an execution property no source-text or artifact-bytes
#   check can substitute. A missing log is a failure, never a pass.
require_runtime_marker() {
  local label="$1" log_file="$2"; shift 2
  while [ "$1" = "--" ]; do shift; done
  if [ ! -f "$log_file" ]; then
    echo "$label: runtime serial log not found: $log_file" >&2
    return 1
  fi
  local pattern
  for pattern in "$@"; do
    if ! grep -Fq "$pattern" "$log_file"; then
      echo "$label: runtime marker absent from serial log $log_file: $pattern" >&2
      return 1
    fi
  done
}
