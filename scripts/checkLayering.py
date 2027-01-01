#!/usr/bin/env python3
"""
Checks that includes in src/ only point to the same or a lower layer.

Existing violations are recorded in the baseline. New ones fail the check, and so do baseline entries
that got fixed, so the baseline can only shrink.

  scripts/checkLayering.py               check against the baseline
  scripts/checkLayering.py --update      drop fixed violations from the baseline
  scripts/checkLayering.py --accept-new  also add new violations to the baseline
  scripts/checkLayering.py --report      summarize the current violations
"""

import argparse
import collections
import os
import re
import subprocess
import sys

# Lowest to highest. A path belongs to the layer of its longest matching prefix, relative to src/.
LAYERS = [
    ("base", [
        "helpers", "macros", "macros.hpp", "SharedDefs.hpp", "defines.hpp", "includes.hpp", "version.h", "pch",
        "debug/log", "debug/crash", "debug/TracyDefines.hpp", "i18n", "token",
    ]),
    ("runtime", [
        "core", "eventLoop", "event", "config/ConfigValue.hpp", "config/ConfigValue.cpp", "config/values", "config/shared/complex",
        "config/shared/Types.hpp", "config/shared/ConfigErrors.hpp", "config/shared/parserUtils", "config/shared/rounding",
    ]),
    ("platform", ["devices", "gpu", "protocols", "seat", "xwayland"]),
    ("model", ["desktop", "workspace", "output", "state"]),
    ("policy", ["layout", "fullscreen", "lifecycle", "input", "keybinds", "hotkeys", "sessionLock", "permissions", "pointer", "animation"]),
    ("presentation", ["render", "errorOverlay", "notification", "debug", "screenshare", "hyprtoolkit", "anr", "bell"]),
    ("frontend", ["actions", "config", "ipc", "plugins", "init", "nag", "protocols/frontend", "Compositor.hpp", "Compositor.cpp", "main.cpp"]),
]

SOURCE_EXTENSIONS = (".cpp", ".hpp")
INCLUDE_RE        = re.compile(r'^\s*#\s*include\s+"([^"]+)"')
ROOT              = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
BASELINE          = os.path.join(ROOT, "scripts", "layering-baseline.txt")

BASELINE_HEADER = """\
# Includes that violate the layering in scripts/checkLayering.py.
# Don't edit by hand: fix the include and run `scripts/checkLayering.py --update`.
"""


def layer_of(path: str) -> tuple[int, str] | None:
    """Returns (rank, name) for a path relative to src/, or None if unmapped."""
    best = None
    for rank, (name, prefixes) in enumerate(LAYERS):
        for prefix in prefixes:
            if (path == prefix or path.startswith(prefix + "/")) and (best is None or len(prefix) > len(best[0])):
                best = (prefix, rank, name)

    return (best[1], best[2]) if best else None


def tracked_files() -> set[str]:
    """Files in src/ that aren't git-ignored, relative to src/. Generated files are ignored, so the result is the same everywhere."""
    cmd = ["git", "-C", ROOT, "ls-files", "--cached", "--others", "--exclude-standard", "src"]
    out = subprocess.run(cmd, capture_output=True, text=True, check=True).stdout
    return {os.path.relpath(path, "src") for path in out.splitlines() if os.path.isfile(os.path.join(ROOT, path))}


def resolve(includer: str, include: str, files: set[str]) -> str | None:
    """Resolves a quoted include like the compiler: next to the including file first, then from src/."""
    for candidate in (os.path.join(os.path.dirname(includer), include), include):
        candidate = os.path.normpath(candidate)
        if candidate in files:
            return candidate

    return None


def find_violations() -> tuple[dict[str, tuple[str, int, str, str]], set[str]]:
    """Returns ({"src/a -> src/b": (file, line, from_layer, to_layer)}, unmapped paths)."""
    files      = tracked_files()
    violations = {}
    unmapped   = set()

    for path in sorted(files):
        if not path.endswith(SOURCE_EXTENSIONS):
            continue

        from_layer = layer_of(path)
        if not from_layer:
            unmapped.add(path)
            continue

        with open(os.path.join(ROOT, "src", path), encoding="utf-8", errors="replace") as f:
            for line_no, line in enumerate(f, 1):
                match = INCLUDE_RE.match(line)
                if not match:
                    continue

                target = resolve(path, match.group(1), files)
                if not target:
                    continue

                to_layer = layer_of(target)
                if not to_layer:
                    unmapped.add(target)
                    continue

                if to_layer[0] > from_layer[0]:
                    violations.setdefault(f"src/{path} -> src/{target}", (f"src/{path}", line_no, from_layer[1], to_layer[1]))

    return violations, unmapped


def read_baseline() -> set[str]:
    if not os.path.exists(BASELINE):
        return set()

    with open(BASELINE, encoding="utf-8") as f:
        return {line.strip() for line in f if line.strip() and not line.startswith("#")}


def write_baseline(entries: set[str]) -> None:
    with open(BASELINE, "w", encoding="utf-8") as f:
        f.write(BASELINE_HEADER)
        for entry in sorted(entries):
            f.write(entry + "\n")


def module_of(path: str) -> str:
    parts = path.split("/")
    return parts[1] if len(parts) > 2 else parts[-1]


def report(violations: dict[str, tuple[str, int, str, str]]) -> None:
    by_layer  = collections.Counter((v[2], v[3]) for v in violations.values())
    by_module = collections.Counter((module_of(edge.split(" -> ")[0]), module_of(edge.split(" -> ")[1])) for edge in violations)

    print(f"{len(violations)} violating includes\n")
    print("by layer:")
    for (from_layer, to_layer), count in by_layer.most_common():
        print(f"  {count:5}  {from_layer} -> {to_layer}")

    print("\nby module:")
    for (from_module, to_module), count in by_module.most_common():
        print(f"  {count:5}  {from_module} -> {to_module}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Checks the include layering of src/ against the baseline.")
    group  = parser.add_mutually_exclusive_group()
    group.add_argument("--update", action="store_true", help="drop fixed violations from the baseline")
    group.add_argument("--accept-new", action="store_true", help="drop fixed violations and add new ones to the baseline")
    group.add_argument("--report", action="store_true", help="summarize the current violations")
    args = parser.parse_args()

    violations, unmapped = find_violations()

    if unmapped:
        print("These paths aren't mapped to a layer, add them to LAYERS in scripts/checkLayering.py:", file=sys.stderr)
        for path in sorted(unmapped):
            print(f"  src/{path}", file=sys.stderr)
        return 2

    if args.report:
        report(violations)
        return 0

    baseline = read_baseline()
    current  = set(violations)
    new      = current - baseline
    fixed    = baseline - current

    if args.accept_new:
        write_baseline(current)
        print(f"Baseline updated: {len(new)} added, {len(fixed)} removed, {len(current)} total.")
        return 0

    if args.update:
        write_baseline(baseline - fixed)
        print(f"Baseline updated: {len(fixed)} removed, {len(baseline - fixed)} total.")
        if new:
            print(f"{len(new)} new violations were not added, run `scripts/checkLayering.py` to see them.")
        return 0

    if new:
        print("New includes that point to a higher layer:\n")
        for edge in sorted(new):
            path, line_no, from_layer, to_layer = violations[edge]
            print(f"  {path}:{line_no}: includes {edge.split(' -> ')[1]} ({from_layer} -> {to_layer})")
        print("\nRemove the dependency (forward declare, move the code, or invert it with a signal / event).")
        print("If it's really needed, add it to the baseline with `scripts/checkLayering.py --accept-new`.\n")

    if fixed:
        print("Violations in the baseline that are fixed now, nice! Run `scripts/checkLayering.py --update` to drop them:\n")
        for edge in sorted(fixed):
            print(f"  {edge}")
        print()

    if new or fixed:
        return 1

    print(f"Layering OK ({len(current)} known violations in the baseline).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
