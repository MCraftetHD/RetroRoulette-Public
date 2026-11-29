#!/usr/bin/env python3
"""Report what the launcher needs to know about a SNES image.

The catalog in ``src/rom_catalog.cpp`` accepts an image by its exact file size
and SHA-1, so a new SNES title cannot be imported until those two numbers are
known for the file the user actually has. This prints them together with the
internal header, the mapping and the coprocessor the cartridge carries, and a
``SupportedRom`` line ready to paste into the catalog.

Super FX matters for this project: the runner emulates the GSU, but the
framework has only qualified Star Fox on that cartridge type, so the report
says so rather than letting a build fail thirty steps later.

    python3 scripts/snes_rom_report.py "ROMs/finished/snes/Super Mario World 2 - Yoshi's Island (USA) (Rev 1).sfc"

Run from the repository root; the path is taken as given.
"""

from __future__ import annotations

import argparse
import hashlib
import pathlib
import sys

# Coprocessor per internal cartridge-type byte, the same table the SNESRecomp
# project wizard uses (third_party/snesrecomp/tools/new_project/probe_rom.py).
COPROCESSORS = {
    0x00: "none",
    0x01: "none",                      # ROM + RAM + battery
    0x02: "none",                      # ROM + RAM + battery + RTC
    0x03: "DSP", 0x04: "DSP", 0x05: "DSP",
    0x13: "SuperFX", 0x14: "SuperFX", 0x15: "SuperFX", 0x1A: "SuperFX",
    0x34: "SA-1", 0x35: "SA-1",
    0x43: "Cx4", 0x45: "S-DD1",
    0xE3: "SGB",
}
SUPERFX_TYPES = {0x13, 0x14, 0x15, 0x1A}

REGIONS = {
    0x00: "Japan", 0x01: "USA / Canada", 0x02: "Europe / Oceania / Asia",
    0x03: "Sweden", 0x06: "France", 0x07: "Netherlands", 0x0A: "Denmark",
    0x0B: "France", 0x0D: "Asia", 0x0E: "Germany", 0x0F: "Italy",
    0x11: "Australia", 0x12: "Spain", 0x13: "Korea",
}


def load(path: pathlib.Path) -> tuple[bytes, bytes]:
    """Return (file bytes as delivered, ROM bytes without a copier header)."""
    raw = path.read_bytes()
    # A 512-byte copier header is not part of the cartridge; the catalog hashes
    # the file as it is, so both forms are reported.
    if len(raw) % 0x8000 == 512:
        return raw, raw[512:]
    return raw, raw


MAP_MODES = {
    0x20: "LoROM", 0x21: "HiROM", 0x22: "SDD-1", 0x23: "SA-1",
    0x25: "ExHiROM", 0x30: "LoROM + FastROM", 0x31: "HiROM + FastROM",
    0x32: "SDD-1 + FastROM", 0x35: "ExHiROM + FastROM",
}


def mapping_and_base(rom: bytes) -> tuple[str, int, int]:
    """Best-guess mapping, header offset and map-mode byte."""
    candidates = {"LoROM": 0x7FC0, "HiROM": 0xFFC0}
    if len(rom) > 0x400000:
        candidates["ExHiROM"] = 0x40FFC0

    def score(base: int) -> int:
        if base + 0x20 > len(rom):
            return -1
        points = 0
        if rom[base + 0x15] in MAP_MODES:      # a real map-mode byte decides it
            points += 8
        points += sum(1 for byte in rom[base:base + 21] if 0x20 <= byte <= 0x7E)
        if rom[base + 0x1C] in (0x00, 0xFF) and rom[base + 0x1D] in (0x00, 0xFF):
            points += 2                        # reserved words left blank
        return points

    base = max(candidates.values(), key=score)
    name = next(key for key, value in candidates.items() if value == base)
    mode = rom[base + 0x15] if base + 0x20 <= len(rom) else 0
    return MAP_MODES.get(mode, name), base, mode


def checksum_ok(rom: bytes, base: int) -> bool:
    """Super NES checksum: the byte sum with the checksum pair zeroed."""
    if base + 0x20 > len(rom):
        return False
    expected = rom[base + 0x1E] | (rom[base + 0x1F] << 8)
    complement = rom[base + 0x1C] | (rom[base + 0x1D] << 8)
    if expected == 0x0000 and complement == 0xFFFF:
        return True                            # deliberately blanked
    total = 0
    for offset, byte in enumerate(rom):
        if offset in (base + 0x1E, base + 0x1F):
            continue                           # the checksum itself counts as 0
        if offset in (base + 0x1C, base + 0x1D):
            total += 0xFF                      # the complement counts as 0xFFFF
            continue
        total += byte
    return (total & 0xFFFF) == expected


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rom", type=pathlib.Path)
    parser.add_argument("--title", help="catalog game title, e.g. \"Super Mario World 2: Yoshi’s Island\"")
    parser.add_argument("--revision", help="catalog revision, e.g. \"USA (Rev 1)\"")
    parser.add_argument("--difficulty", type=int, default=3, help="catalog difficulty 1-5")
    args = parser.parse_args()

    path = args.rom
    if not path.is_file():
        print(f"no such file: {path}", file=sys.stderr)
        return 2
    raw, rom = load(path)
    sha1 = hashlib.sha1(raw).hexdigest()
    mapping, base, mode = mapping_and_base(rom)
    header = rom[base:base + 0x20] if base + 0x20 <= len(rom) else b""

    title = header[:21].decode("ascii", "replace").rstrip() if header else ""
    cart_type = header[0x16] if header else 0
    rom_size = header[0x17] if header else 0
    sram_size = header[0x18] if header else 0
    region = header[0x19] if header else 0
    coprocessor = COPROCESSORS.get(cart_type, "unknown")

    print(f"file:         {path.name}")
    print(f"file size:    {len(raw)} bytes ({len(raw) // 1024} KiB)")
    print(f"sha1 (file):  {sha1}")
    if len(raw) != len(rom):
        print(f"copier header: present, {len(rom)} bytes of cartridge")
    print(f"internal title: {title!r}")
    print(f"mapping:      {mapping} (map mode 0x{mode:02X}, header at 0x{base:06X})")
    print(f"cart type:    0x{cart_type:02X}")
    print(f"coprocessor:  {coprocessor}")
    print(f"rom size:     {(1 << rom_size) if rom_size < 0x10 else 0} KiB")
    print(f"sram size:    {(1024 << sram_size) // 1024 if sram_size else 0} KiB")
    print(f"region:       {REGIONS.get(region, f'0x{region:02X} (unknown)')}")
    header_rom_size = (1 << rom_size) * 1024 if rom_size < 0x10 else 0
    if header_rom_size and header_rom_size != len(rom):
        print(f"              (the header claims {header_rom_size} bytes; the file has {len(rom)})")
    print(f"checksum:     {'ok' if checksum_ok(rom, base) else 'mismatch (patched or bad dump)'}")

    if cart_type in SUPERFX_TYPES:
        print("\nSuper FX cartridge: the runner emulates the GSU, but the pinned")
        print("framework has only qualified Star Fox on this cartridge type, so a")
        print("boot of this image is unproven and has to be tried before anything")
        print("else is built on top of it.")

    print("\nCatalog line for src/rom_catalog.cpp:")
    game_title = args.title or title.title().replace("'S", "’s")
    revision = args.revision or REGIONS.get(region, "unknown")
    print(f'        {{"{game_title}", "{revision}", {len(raw)}, "{sha1}", {args.difficulty},')
    print(f'         "Nintendo", "", 1995, {{"Action", "Platformer"}}, "SNES"}},')
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except OSError as exc:
        print(f"could not read the image: {exc}", file=sys.stderr)
        raise SystemExit(1)
