#!/usr/bin/env bash
# Live repository status for whoever continues the work. Reads GitHub and git;
# changes no branch, no PR and no working-tree file. It only updates the
# remote-tracking refs refs/remotes/origin/{main,pr/*}.
#
# Usage: bash tools/ai_status.sh
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

echo "== Fetching main and pull request heads"
# Merge analysis needs the common ancestors, which a shallow clone lacks.
fetch() {
  git fetch -q "$@" && return
  echo "ai_status: cannot fetch from origin; check the network and GitHub login." >&2
  exit 1
}
if [ "$(git rev-parse --is-shallow-repository)" = true ]; then
  fetch --unshallow origin
fi
fetch --prune origin \
  '+refs/heads/main:refs/remotes/origin/main' \
  '+refs/pull/*/head:refs/remotes/origin/pr/*'
main=refs/remotes/origin/main

echo
echo "== main"
git log -1 --format='%h  %cs  %s' "$main"
echo "current branch: $(git branch --show-current)  behind main: $(git rev-list --count "HEAD..$main")"

if ! command -v gh >/dev/null 2>&1 || ! gh auth status >/dev/null 2>&1; then
  echo
  echo "gh is missing or not logged in: CI and open-PR status NOT checked." >&2
  echo "Install the GitHub CLI and run 'gh auth login', then run this again." >&2
  exit 1
fi

echo
echo "== CI for the current main commit"
runs=$(gh run list --commit "$(git rev-parse "$main")" --json workflowName,status,conclusion,url \
  --jq '.[] | "\(.workflowName): \(.status) \(.conclusion)  \(.url)"')
echo "${runs:-no workflow runs found}"

echo
echo "== Open pull requests, newest first"
echo "IN_MAIN   merging changes nothing: the content is already in main"
echo "CLEAN     merges without conflicts (this is not proof that it is correct)"
echo "CONFLICT  needs conflict resolution"
echo "PART_OF   every commit is already contained in the named open PR"
echo "SAME_AS   identical patch to the named newer PR"
echo
prs=$(gh pr list --limit 500 --json number,title --jq '.[] | "\(.number)\t\(.title)"')
declare -A first_with_patch=()
numbers=$(cut -f1 <<<"$prs")
while IFS=$'\t' read -r n title; do
  [ -n "$n" ] || continue
  head=refs/remotes/origin/pr/$n
  base=$(git merge-base "$main" "$head")
  notes=""
  # merge-tree exits 0 for a clean merge and 1 for conflicts; more is an error.
  rc=0
  merged=$(git merge-tree --write-tree --name-only --no-messages "$main" "$head") || rc=$?
  if [ "$rc" -gt 1 ]; then
    state=ERROR
  elif [ "$rc" -eq 1 ]; then
    state=CONFLICT
    notes=" [$(($(wc -l <<<"$merged") - 1)) files]"
  elif git diff --quiet "$main" "$merged"; then
    state=IN_MAIN
  else
    state=CLEAN
  fi
  patch=$(git diff "$base" "$head" | git patch-id --stable | cut -d' ' -f1)
  if [ -n "$patch" ]; then
    if [ -n "${first_with_patch[$patch]:-}" ]; then
      notes+=" SAME_AS #${first_with_patch[$patch]}"
    else
      first_with_patch[$patch]=$n
    fi
  fi
  for other in $numbers; do
    if [ "$other" != "$n" ] &&
       [ "$(git rev-parse "$head")" != "$(git rev-parse "refs/remotes/origin/pr/$other")" ] &&
       git merge-base --is-ancestor "$head" "refs/remotes/origin/pr/$other"; then
      notes+=" PART_OF #$other"
    fi
  done
  printf '#%-4s %-9s %s%s\n' "$n" "$state" "$title" "$notes"
done <<<"$prs"

echo
echo "== Open tasks in WORK_QUEUE.md"
grep -nE '^### \[ \]' docs/ZEROOS_MASTER/WORK_QUEUE.md || echo "none"
