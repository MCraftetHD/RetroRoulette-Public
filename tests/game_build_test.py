#!/usr/bin/env python3
"""Contract tests for the Game Boy build helper and its catalogue.

`scripts/build_gb.py` is the only thing standing between a user's cartridge and
a working native build, and its failure modes are quiet: a stale SHA-256 in the
title table would make every build refuse, and a mismatch between the table and
`src/rom_catalog.cpp` would mean the launcher accepts a ROM the builder then
rejects. Neither shows up in the other suites.

So this test checks, without needing gbcllr or a compiler:

  * every title in the build table exists in the C++ catalogue, with the same
    SHA-1, size and console;
  * the SHA-256 recorded for each title matches the local cartridge, when present,
    so the two fingerprints agree about which file is meant;
  * no profile name is one of gbcllr's qualified profiles, which would demand
    game-specific DX assets the build helper cannot produce;
  * the title list is stable, and each entry is complete.

The ROM files are local-only in roms/gb/catalog/ (see roms/README.md). If they
are absent (a public checkout) the hash checks are skipped rather than failed.
"""

from __future__ import annotations

import hashlib
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FAILURES: list[str] = []


def check(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


def load_titles() -> dict:
    """Read GB_TITLES straight out of the source text.

    Importing the module would go through sys.modules and __pycache__, and a
    cached copy once validated an edited table -- the test passed while the file
    on disk was wrong. Executing only the literal keeps this a check of what is
    actually on disk.
    """
    import ast

    source = (ROOT / "scripts" / "build_gb.py").read_text(encoding="utf-8")
    tree = ast.parse(source)
    for node in tree.body:
        if isinstance(node, ast.Assign) and any(
                getattr(target, "id", None) == "GB_TITLES" for target in node.targets):
            return ast.literal_eval(node.value)
    raise AssertionError("GB_TITLES not found in scripts/build_gb.py")


def catalogue_gb_entries() -> list[dict]:
    """Parse the GB block out of src/rom_catalog.cpp.

    The catalogue is a C++ aggregate-initialiser list, so a regex over the
    "GB" entries is the least invasive way to read it. Each entry ends with the
    console string and optionally a CRC, exactly like the other consoles.
    """
    source = (ROOT / "src" / "rom_catalog.cpp").read_text(encoding="utf-8")
    entries = []
    # Match: {"Title", "Revision", size, "sha1", difficulty, "Publisher",
    #         "Series", year, {"Genre", ...}, "GB", 0xCRC}
    pattern = re.compile(
        r'\{"([^"]+)",\s*"([^"]*)",\s*(\d+),\s*"([0-9a-f]{40})",\s*(\d+),\s*'
        r'"([^"]+)",\s*"([^"]+)",\s*(\d+),\s*\{([^}]*)\},\s*"GB",\s*(0x[0-9A-Fa-f]+)u\}'
    )
    for match in pattern.finditer(source):
        entries.append({
            "title": match.group(1),
            "revision": match.group(2),
            "size": int(match.group(3)),
            "sha1": match.group(4),
            "difficulty": int(match.group(5)),
            "publisher": match.group(6),
            "series": match.group(7),
            "year": int(match.group(8)),
            "crc32": int(match.group(10), 16),
        })
    return entries


def sha1_of(path: pathlib.Path) -> str:
    digest = hashlib.sha1()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def find_rom(title: str, size: int) -> pathlib.Path | None:
    """Locate a local cartridge by content, not by filename.

    Filenames carry region tags the catalogue title does not, and the whole
    point of hashing is that the name does not matter.
    """
    for path in sorted((ROOT / "roms" / "gb" / "catalog").glob("*.gb")):
        if path.stat().st_size != size:
            continue
        if sha1_of(path) == find_rom.sha1_by_title.get(title):
            return path
    return None


find_rom.sha1_by_title = {}


def main() -> int:
    catalogue = catalogue_gb_entries()
    titles = load_titles()

    check(len(catalogue) == len(titles),
          f"catalogue has {len(catalogue)} GB entries but the build table has {len(titles)}")

    by_title = {entry["title"]: entry for entry in catalogue}
    for title, spec in titles.items():
        entry = by_title.get(title)
        if entry is None:
            FAILURES.append(f"{title}: in the build table but not in src/rom_catalog.cpp")
            continue
        check(spec["slug"].islower() and " " not in spec["slug"],
              f"{title}: slug {spec['slug']!r} is not a plain lowercase token")
        check(len(spec["sha256"]) == 64,
              f"{title}: sha256 is not 64 hex characters")
        check(all(c in "0123456789abcdef" for c in spec["sha256"]),
              f"{title}: sha256 is not lowercase hex")
        check(spec["model"] in ("dmg", "cgb"), f"{title}: unexpected model {spec['model']!r}")
        check(isinstance(spec["fallback"], bool), f"{title}: fallback flag is not a bool")

        # Qualified profiles need assets this helper cannot generate. Naming one
        # would make every build of that cartridge refuse to configure.
        check(spec["slug"] not in ("sml2", "mm1", "mm2", "mm3", "mm4", "mm5"),
              f"{title}: slug {spec['slug']!r} selects a gbcllr profile that needs "
              "generated DX/colour assets")

        find_rom.sha1_by_title[title] = entry["sha1"]

    # Catalogue sanity that mirrors the C++ suite's intent.
    for entry in catalogue:
        check(entry["sha1"].islower(), f"{entry['title']}: SHA-1 must be lowercase")
        check(entry["size"] > 16, f"{entry['title']}: implausible size")
        check(1 <= entry["difficulty"] <= 5, f"{entry['title']}: difficulty outside 1..5")
        check(entry["crc32"] != 0, f"{entry['title']}: CRC-32 must be recorded")
        check(entry["year"] >= 1980, f"{entry['title']}: implausible year")

    # The two fingerprints must agree about which file is meant.
    rom_dir = ROOT / "roms" / "gb" / "catalog"
    if not rom_dir.is_dir() or not any(rom_dir.glob("*.gb")):
        print("game_build_test: no local GB dumps; hash agreement skipped")
    else:
        for title, spec in titles.items():
            entry = by_title.get(title)
            if entry is None:
                continue
            rom = find_rom(title, entry["size"])
            if rom is None:
                FAILURES.append(f"{title}: no local cartridge matches SHA-1 {entry['sha1']}")
                continue
            actual = hashlib.sha256(rom.read_bytes()).hexdigest()
            check(actual == spec["sha256"],
                  f"{title}: build table SHA-256 {spec['sha256']} does not match "
                  f"{rom.name} ({actual})")

    if FAILURES:
        for failure in FAILURES:
            print(f"FAIL {failure}")
        print(f"game_build_test: {len(FAILURES)} failure(s)")
        return 1
    print("game build ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
