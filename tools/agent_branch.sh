#!/usr/bin/env bash
# Lets several agents work in one checkout (for example one Codespace), each on
# its own branch in its own folder, without disturbing each other.
#
#   bash tools/agent_branch.sh list               recent branches on GitHub
#   bash tools/agent_branch.sh open <branch>      folder for an existing branch
#   bash tools/agent_branch.sh new  <branch>      new branch from the latest main
#   bash tools/agent_branch.sh test <branch|PR>   build and boot what is on GitHub
#   bash tools/agent_branch.sh close <branch>     remove the folder, keep the branch
#
# Folders are created in .worktrees/ in the main checkout, which Git ignores.
set -euo pipefail

usage() { sed -n '5,9s/^# *//p' "${BASH_SOURCE[0]}" >&2; exit 2; }
die() { echo "agent_branch: $*" >&2; exit 1; }

# The first worktree is always the main checkout, also when run from another.
root=$(git worktree list --porcelain | sed -n '1s/^worktree //p')
trees="$root/.worktrees"
cd "$root"

cmd=${1:-}
name=${2:-}
case "$cmd" in
  list) ;;
  open|new|test|close) [ $# -eq 2 ] && [ -n "$name" ] || usage ;;
  *) usage ;;
esac
if [ "$cmd" != list ]; then
  git check-ref-format --branch "$name" >/dev/null 2>&1 || die "invalid branch name: $name"
fi
dir="$trees/${name//\//__}"

make_trees() {
  mkdir -p "$trees"
  echo '*' > "$trees/.gitignore"  # works on old branches too
}

fetch_branch() {
  git fetch -q origin "+refs/heads/$name:refs/remotes/origin/$name" ||
    die "branch '$name' is not on GitHub, or GitHub cannot be reached"
}

[ "$cmd" = list ] || make_trees
case "$cmd" in
  list)
    git fetch -q --prune origin '+refs/heads/*:refs/remotes/origin/*'
    git for-each-ref --count=30 --sort=-committerdate \
      --format='%(committerdate:short)  %(refname:lstrip=3)  %(subject)' \
      refs/remotes/origin | grep -v '^[^ ]*  HEAD  '
    ;;
  open)
    [ ! -e "$dir" ] || die "already open: $dir"
    if git show-ref --verify --quiet "refs/heads/$name"; then
      # The branch may exist only here, for example when it was never pushed.
      git worktree add -q "$dir" "$name"
      if (fetch_branch) && ! git -C "$dir" merge -q --ff-only "origin/$name"; then
        echo "agent_branch: local and GitHub commits differ; merge them before you push." >&2
      fi
    else
      fetch_branch
      git worktree add -q --track -b "$name" "$dir" "origin/$name"
    fi
    echo "$dir"
    ;;
  new)
    [ ! -e "$dir" ] || die "already open: $dir"
    git show-ref --verify --quiet "refs/heads/$name" && die "branch exists: use open"
    # Exit code 2 means "no such branch"; anything else is not a free name.
    rc=0
    git ls-remote --exit-code --heads origin "refs/heads/$name" >/dev/null || rc=$?
    [ "$rc" -ne 0 ] || die "branch exists on GitHub: use open"
    [ "$rc" -eq 2 ] || die "GitHub cannot be reached"
    git fetch -q origin '+refs/heads/main:refs/remotes/origin/main'
    git worktree add -q --no-track -b "$name" "$dir" origin/main
    echo "$dir"
    echo "First push: git push -u origin $name" >&2
    ;;
  test)
    for tool in grub-mkrescue xorriso qemu-system-x86_64; do
      command -v "$tool" >/dev/null || die "$tool is missing; run: bash .devcontainer/setup.sh"
    done
    # A separate throwaway folder, so uncommitted work can never be tested by
    # mistake or be damaged by the test.
    if [[ "$name" =~ ^[0-9]+$ ]]; then
      git fetch -q origin "refs/pull/$name/head" || die "PR #$name was not found"
    else
      git fetch -q origin "refs/heads/$name" || die "branch '$name' was not found"
    fi
    commit=$(git rev-parse FETCH_HEAD)
    tmp=$(mktemp -d "$trees/test.XXXXXX")
    trap 'git worktree remove --force "$tmp"' EXIT
    git worktree add -q --detach "$tmp" "$commit"
    log="$trees/test-${name//\//__}.log"
    echo "Testing $name at ${commit:0:7}. Full log: $log"
    if (cd "$tmp" && make -j"$(nproc)" check && make boot-test) >"$log" 2>&1; then
      echo "PASS  $name ${commit:0:7}: host gates and QEMU boot"
    else
      # Parallel make prints the cause far above the end of the log.
      grep -nE '\*\*\*|error:|FAIL|PANIC|missing' "$log" | head -20 || true
      echo "--- end of log"
      tail -15 "$log"
      echo "FAIL  $name ${commit:0:7}" >&2
      exit 1
    fi
    ;;
  close)
    [ -d "$dir" ] || die "not open: $dir"
    # Without --force git refuses when there is uncommitted work.
    git worktree remove "$dir"
    echo "Removed $dir. The branch and its commits are kept."
    ;;
esac
