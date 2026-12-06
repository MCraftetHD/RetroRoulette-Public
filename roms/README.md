# Local ROMs

This directory is the single place for the game dumps used while developing and
testing Retro Roulette. **Nothing in it is tracked by git** (except this README):
`.gitignore` ignores the directory's contents, so a public clone, source ZIP or
release never contains a cartridge image.

The launcher does not read this tree directly. Use **Add ROMs** or **Scan
folder** in the library; Retro Roulette verifies the dump against the hash
catalog in `src/rom_catalog.cpp` and copies the accepted image into its own
per-user data directory under a content-derived name.

## Layout

```text
roms/
├── nes/
│   ├── catalog/       # exact NES dumps registered in src/rom_catalog.cpp
│   └── candidates/    # alternates, WIP and planned NES titles
├── snes/
│   ├── catalog/       # exact SNES dumps registered in src/rom_catalog.cpp
│   └── candidates/    # alternates, WIP and planned SNES titles
├── genesis/
│   ├── catalog/       # exact Genesis dumps registered in src/rom_catalog.cpp
│   └── candidates/    # alternates, WIP and planned Genesis titles
└── gb/
    ├── catalog/       # exact Game Boy dumps registered in src/rom_catalog.cpp
    └── candidates/    # alternates, WIP and planned Game Boy titles
```

- **`catalog/`**: the dump's size and hash match an entry in
  `src/rom_catalog.cpp` (SHA-1, or CRC-32 for the Genesis lock-on images), so the
  launcher will accept it and offer a native build.
- **`candidates/`**: kept for research and bringing up new titles. A dump here
  is expected to be rejected by the current catalog, or to be an alternate
  region/revision. No build is guaranteed.

The directory names are guidance, not configuration: the launcher scans
recursively and recognises a dump by content, never by filename or location.

## Promoting a dump from `candidates/` to `catalog/`

1. Implement and verify the title (stage selection, startup patching, clear
   detection) in `src/rom_catalog.cpp`, `src/roulette_core.cpp`,
   `src/game_completion.hpp` and `src/main.cpp`.
2. Document its fingerprint in [docs/ROM_CATALOG.md](../docs/ROM_CATALOG.md).
3. Move the file into the matching `catalog/` folder. Files are local, so a
   plain `mv` is enough; do not `git add` it.

`.migration-manifest.tsv` records where every file came from when the old
`ROMs/finished`, `ROMs/experimental`, `ROMs/new` and `Planned_ROMs` trees were
merged into this layout. It is local-only and safe to delete.

## Legal

Only use cartridge images you dumped from media you own. Do not publish this
directory, a ZIP of it, or a build that embeds it.
