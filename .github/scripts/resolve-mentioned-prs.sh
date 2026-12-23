#!/usr/bin/env bash
# Resolve PR mentions in a PR description to "repo <space> PR-number" pairs.
#
# Reads the description on stdin and prints every unique hyprwm PR link it
# contains as "<repo> <number>" (sorted, deduplicated).
#
# Rules:
# - Only links whose owner is exactly `hyprwm` count; links to forks or other
#   orgs are ignored.
# - A link only counts when its line also carries a requirement keyword
#   (require/need/depend/prerequisite/blocked by/...) anywhere on that line,
#   case-insensitive. Bare references ("Closes ...", "See also ...", a plain
#   link with no requirement wording) are ignored.
#   "based on" is deliberately NOT a keyword: it is descriptive ("This PR is
#   based on #X"), not a build requirement.
#
# Environment:
#   MENTION_ORGS   space-separated list of allowed owners (default: hyprwm)
set -euo pipefail

orgs_pattern="${MENTION_ORGS:-hyprwm}"
alternation=$(printf '%s\n' $orgs_pattern | paste -sd'|' -)

# Print "repo <number>" for every unique qualifying PR link; nothing when the
# description mentions none (grep's no-match exit status is tolerated).
{
  # Keep only lines that carry a requirement keyword, then extract the
  # owner-restricted PR links from them.
  grep -iE 'requir|need|depend|prerequisit|blocked[ _-]?(by|on)|waiting[ _-]?(for|on)|must (be )?(merged|landed|applied)|only (works|builds|compiles)|until .*(merged|landed|applied)' \
    | grep -oE "https://github\.com/(${alternation})/[A-Za-z0-9._-]+/pull/[0-9]+" \
    | sed -E 's|^https://github\.com/||; s|/pull/| |' \
    | awk '{print $1, $2}' \
    | sort -u
} || true