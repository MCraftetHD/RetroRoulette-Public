# Retro Roulette ROMs Directory

ROMs in this repository are organized by integration status and console:

```text
ROMs/
├── finished/
│   ├── nes/       # Catalogued NES ROMs accepted by the launcher
│   ├── snes/      # Catalogued SNES ROMs accepted by the launcher
│   └── genesis/   # Catalogued Sega Genesis ROMs accepted by the launcher
└── experimental/
    ├── nes/       # Uncatalogued / WIP / alternate-region NES ROMs
    ├── snes/      # Uncatalogued / WIP SNES ROMs
    └── genesis/   # Uncatalogued / unsupported-revision Sega Genesis ROMs
```

## Finished vs. Experimental

- **`ROMs/finished/`**: Verified cartridge images whose exact SHA-1 / CRC-32 fingerprints are registered in `src/rom_catalog.cpp` or directly unlock verified lock-on component builds (26 ROMs currently checked in: 18 NES, 4 SNES, 4 Genesis; together the 4 Genesis images provide all 6 buildable Sonic Genesis titles via lock-on component extraction).
- **`ROMs/experimental/`**: Work-in-progress, uncatalogued, or alternate-revision test images kept for research and bringing up new titles (14 ROMs currently checked in: 11 NES, 1 SNES, 2 Genesis).

## Promoting a ROM from `experimental/` to `finished/`

1. Verify the ROM's stage selection, startup patching, and clear detection in the launcher (`src/rom_catalog.cpp`, `src/roulette_core.cpp`, `src/game_completion.hpp`, and `src/main.cpp`).
2. Document its fingerprint in `docs/ROM_CATALOG.md`.
3. Move the file with `git mv` from `ROMs/experimental/<console>/` into `ROMs/finished/<console>/`.
