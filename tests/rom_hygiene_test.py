#!/usr/bin/env python3
"""Guard the publishing rule: no cartridge image may be tracked by git.

The working tree may contain local dumps under `roms/` (they are ignored), and
the tests may skip when they are absent. What must never happen again is a dump
entering the repository, which is how the original checkout ended up with 81
tracked ROMs. This test is cheap and checks both the index and the ignore rule.
"""
from __future__ import annotations

import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

DUMP_SUFFIXES = (".nes", ".unf", ".unif", ".fds", ".sfc", ".smc", ".gb", ".gbc")
# Genesis dumps use .md, which is also Markdown. Only these trees can hold them.
ROM_TREES = ("roms/", "ROMs/", "Planned_ROMs/")
ALLOWED_ROM_TREE_FILES = {"roms/README.md"}


def git(*args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True)


def main() -> int:
    probe = git("rev-parse", "--is-inside-work-tree")
    if probe.returncode != 0:
        print("rom-hygiene: not a git checkout; skipped")
        return 0
    tracked = [p for p in git("ls-files", "-z").stdout.split("\0") if p]
    if not tracked:
        print("rom-hygiene: empty index; skipped")
        return 0

    failures: list[str] = []

    dumps = [p for p in tracked if p.lower().endswith(DUMP_SUFFIXES)]
    dumps += [
        p for p in tracked
        if p.startswith(ROM_TREES) and p.lower().endswith(".md")
        and p not in ALLOWED_ROM_TREE_FILES
    ]
    if dumps:
        failures.append(f"{len(dumps)} cartridge image(s) are tracked, e.g. {dumps[:3]}")

    rom_files = [p for p in tracked if p.startswith("roms/")]
    unexpected = [p for p in rom_files if p not in ALLOWED_ROM_TREE_FILES]
    if unexpected:
        failures.append(f"unexpected tracked file(s) under roms/: {unexpected}")

    ignored = git("check-ignore", "-q", "roms/nes/catalog/example.nes")
    if ignored.returncode != 0:
        failures.append("roms/nes/catalog/example.nes is not ignored")
    kept = git("check-ignore", "-q", "roms/README.md")
    if kept.returncode == 0:
        failures.append("roms/README.md is ignored; the structure doc would not ship")

    ignore_text = (ROOT / ".gitignore").read_text()
    for needle in ("/roms/*", "!/roms/README.md"):
        if needle not in ignore_text:
            failures.append(f".gitignore lost the rule {needle!r}")

    if failures:
        for failure in failures:
            print(f"rom-hygiene: FAIL: {failure}", file=sys.stderr)
        return 1
    print("rom-hygiene: no cartridge images tracked; roms/ is ignored except its README")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
