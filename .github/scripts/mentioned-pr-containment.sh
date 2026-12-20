#!/usr/bin/env bash
# For a referenced PR, determine whether the dependency versions that CI
# builds against already contain its changes.
#
# Usage: mentioned-pr-containment.sh <owner/repo> <pull-number> [flake-locked-rev]
#
# Prints key=value lines:
#   merged=<true|false|unknown>
#   in_default=<true|false|unknown>   # merge commit contained in the repo's default branch
#                                     # (what the CMake/setup_base build clones)
#   in_flake=<true|false|unknown>     # merge commit contained in [flake-locked-rev]
#                                     # (what the nix build evaluates); unknown if no rev given
#
# Containment test: GitHub's compare API on <version>...<merge_commit_sha>; a
# status of "behind" or "identical" means the merge commit is an ancestor of
# the version, i.e. its changes are included.
set -euo pipefail

repo="${1:?usage: mentioned-pr-containment.sh <owner/repo> <num> [flake-rev]}"
num="${2:?usage: mentioned-pr-containment.sh <owner/repo> <num> [flake-rev]}"
flake_rev="${3:-}"

pr=$(gh api "repos/${repo}/pulls/${num}" 2>/dev/null) || {
  echo "merged=unknown"
  echo "in_default=unknown"
  echo "in_flake=unknown"
  exit 0
}

merged=$(jq -r '.merged' <<<"$pr")
echo "merged=${merged}"

if [ "$merged" != "true" ]; then
  echo "in_default=n/a"
  echo "in_flake=n/a"
  exit 0
fi

mc=$(jq -r '.merge_commit_sha' <<<"$pr")

contained() {
  # $1 = version ref to test; prints true / false / unknown
  local ref="$1" status
  if [ -z "$ref" ]; then
    echo unknown
    return
  fi
  if ! status=$(gh api "repos/${repo}/compare/${ref}...${mc}" --jq .status 2>/dev/null); then
    echo unknown
    return
  fi
  case "$status" in
    behind | identical) echo true ;;
    ahead | diverged | none) echo false ;;
    *) echo unknown ;;
  esac
}

default_branch=$(gh api "repos/${repo}" --jq .default_branch 2>/dev/null) || default_branch=""

echo "in_default=$(contained "$default_branch")"
echo "in_flake=$(contained "$flake_rev")"