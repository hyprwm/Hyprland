#!/usr/bin/env bash
# Verify that a GitHub PR referenced from another PR's description is in a
# state that CI can build against.
#
# Usage: check-mentioned-pr.sh <owner/repo> <pull-request-number>
#
# Passes (exit 0) when the PR is open and not a draft (or already merged) and
# all of its check-runs/commit statuses are passing.
# Fails (exit 1) when the PR does not exist or is not accessible, is closed
# without merging, is a draft, or has failing checks or checks that never
# finish within the wait budget.
#
# Environment:
#   CHECK_WAIT_SECONDS   max seconds to wait for checks to finish (default 600)
#   CHECK_POLL_SECONDS   seconds between polls (default 30)
set -euo pipefail

repo="${1:?usage: check-mentioned-pr.sh <owner/repo> <number>}"
num="${2:?usage: check-mentioned-pr.sh <owner/repo> <number>}"

wait_seconds="${CHECK_WAIT_SECONDS:-600}"
poll_seconds="${CHECK_POLL_SECONDS:-30}"

# Check-run conclusions that count as passing. Anything else that completed counts as failing.
passing_conclusions=" success neutral skipped "

api() {
  # Retry transient failures a few times.
  # Capture stdout only: gh prints progress hints on stderr that would corrupt the JSON.
  local i out
  for i in 1 2 3; do
    if out=$(gh api "$@" 2>/dev/null); then
      printf '%s' "$out"
      return 0
    fi
    sleep 2
  done
  echo "gh api $* failed after 3 attempts" >&2
  return 1
}

pr_json=$(api "repos/${repo}/pulls/${num}") || {
  echo "::error::${repo}#${num}: could not be read via the GitHub API (not found, or not accessible with the current token)." >&2
  exit 1
}

state=$(jq -r '.state' <<<"$pr_json")
draft=$(jq -r '.draft' <<<"$pr_json")
merged=$(jq -r '.merged' <<<"$pr_json")
head_sha=$(jq -r '.head.sha' <<<"$pr_json")
title=$(jq -r '.title' <<<"$pr_json")

if [ "$draft" = "true" ]; then
  echo "::error::${repo}#${num} (${title}) is a draft pull request. Mark it ready for review first; CI cannot verify a draft PR." >&2
  exit 1
fi

if [ "$state" != "open" ] && [ "$merged" != "true" ]; then
  echo "::error::${repo}#${num} (${title}) is ${state} and was not merged, so the changes it carries are not available for this build." >&2
  exit 1
fi

if [ "$merged" = "true" ]; then
  echo "${repo}#${num}: OK (already merged; its changes are on the default branch)."
  exit 0
fi

# Open, non-draft PR: verify that the checks defined by that project pass on its head.
deadline=$(( $(date +%s) + wait_seconds ))

while :; do
  failed=0
  pending=0
  summary=""
  checks_found=0

  # Combine check-runs (possibly multiple paginated documents) into one JSON array.
  # jq -s already wraps the stream in an array, so index [][].check_runs directly.
  if runs_json=$(api "repos/${repo}/commits/${head_sha}/check-runs?per_page=100" --paginate 2>/dev/null); then
    runs=$(jq -s '[.[].check_runs[]?]' <<<"$runs_json" 2>/dev/null || true)
  fi
  [ -n "${runs:-}" ] || runs='[]'

  if status_json=$(api "repos/${repo}/commits/${head_sha}/status" 2>/dev/null); then
    status_list=$(jq -r '.statuses[]? | .context + "\u001f" + .state' <<<"$status_json" 2>/dev/null || true)
  else
    status_list=""
  fi

  while IFS=$'\x1f' read -r name run_status run_conclusion; do
    [ -n "$name" ] || continue
    checks_found=1
    if [ "$run_status" != "completed" ]; then
      pending=1
      summary+="${name}: in progress; "
    elif [[ "$passing_conclusions" == *" ${run_conclusion} "* ]]; then
      summary+="${name}: ${run_conclusion}; "
    else
      failed=1
      summary+="${name}: ${run_conclusion}; "
    fi
  done < <(jq -r '.[] | [.name, .status, (.conclusion // "")] | join("\u001f")' <<<"$runs")

  while IFS=$'\x1f' read -r name state_legacy; do
    [ -n "$name" ] || continue
    checks_found=1
    case "$state_legacy" in
      success)
        summary+="${name}: success; "
        ;;
      pending)
        pending=1
        summary+="${name}: pending; "
        ;;
      *)
        failed=1
        summary+="${name}: ${state_legacy}; "
        ;;
    esac
  done <<<"$status_list"

  if [ "$failed" = "1" ]; then
    echo "::error::${repo}#${num} (${title}) has failing checks on ${head_sha:0:12}: ${summary%. }" >&2
    exit 1
  fi

  if [ "$checks_found" != "1" ] && [ "$pending" != "1" ]; then
    # No check-runs or statuses reported yet. Checks may not have been
    # scheduled yet (the PR was just pushed); wait for them to appear rather
    # than passing blindly. If none ever appear, the project defines no
    # checks on this commit and there is nothing to fail on.
    if [ "$(date +%s)" -ge "$deadline" ]; then
      echo "${repo}#${num}: OK (open, not a draft). No checks reported on ${head_sha:0:12}."
      exit 0
    fi
    sleep "$poll_seconds"
    continue
  fi

  if [ "$pending" != "1" ]; then
    echo "${repo}#${num}: OK (open, not a draft). Checks: ${summary%. }"
    exit 0
  fi

  if [ "$(date +%s)" -ge "$deadline" ]; then
    echo "::error::${repo}#${num} (${title}) checks did not finish within ${wait_seconds}s: ${summary%. }" >&2
    exit 1
  fi

  sleep "$poll_seconds"
done