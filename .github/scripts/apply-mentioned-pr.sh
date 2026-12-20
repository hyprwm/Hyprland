#!/usr/bin/env bash
# Check out a pull-request branch of a cloned dependency, if the PR's
# description mentions one.
#
# Usage: apply-mentioned-pr.sh <cloned-repo-directory>
#
# Reads the environment variable MENTIONED_PR_REFS: a space-separated list of
# "<repo-name>=<pull-request-number>" pairs (e.g. "aquamarine=305"), as
# produced by the mentioned-PR gate workflow. If an entry matches the basename
# of <cloned-repo-directory>, the corresponding refs/pull/<number>/head ref is
# fetched and checked out inside the clone, so the dependency is built against
# the PR the Hyprland PR description depends on.
set -euo pipefail

dir="${1:?usage: apply-mentioned-pr.sh <cloned-repo-directory>}"
name=$(basename "$dir")

refs="${MENTIONED_PR_REFS:-}"
if [ -z "$refs" ]; then
  exit 0
fi

for pair in $refs; do
  [ -n "$pair" ] || continue
  repo=${pair%%=*}
  num=${pair##*=}
  if [ "$repo" = "$name" ]; then
    echo "Mentioned PR ${repo}#${num}: checking out refs/pull/${num}/head in ${name}"
    git -C "$dir" fetch --depth 1 origin "refs/pull/${num}/head:mentioned-pr-${num}"
    git -C "$dir" checkout "mentioned-pr-${num}"
    # The dependency may have been cloned with --recursive; make sure the
    # submodules match the checked-out PR revision.
    git -C "$dir" submodule update --init --recursive 2>/dev/null || true
  fi
done