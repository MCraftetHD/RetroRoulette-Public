# Retro Roulette ROMs Directory

ROMs in this repository are organized by integration status and console:

```text
ROMs/
├── finished/
│   ├── nes/       # Catalogued NES ROMs accepted by the launcher
│   ├── snes/      # Catalogued SNES ROMs accepted by the launcher
│   ├── genesis/   # Catalogued Sega Genesis ROMs accepted by the launcher
│   └── gb/        # Catalogued Game Boy ROMs accepted by the launcher
└── experimental/
    ├── nes/       # Uncatalogued / WIP / alternate-region NES ROMs
    ├── snes/      # Uncatalogued / WIP SNES ROMs
    ├── genesis/   # Uncatalogued / unsupported-revision Sega Genesis ROMs
    └── gb/        # Uncatalogued / WIP Game Boy ROMs
```

## Finished vs. Experimental

- **`ROMs/finished/`**: Verified cartridge images whose exact SHA-1 / CRC-32 fingerprints are registered in `src/rom_catalog.cpp` (28 ROMs currently checked in: 17 NES, 7 SNES, 4 Genesis).
- **`ROMs/experimental/`**: Work-in-progress, uncatalogued, or alternate-revision test images kept for research and bringing up new titles (20 ROMs currently checked in: 12 NES, 6 SNES, 2 Genesis).

## Promoting a ROM from `experimental/` to `finished/`

1. Verify the ROM's stage selection, startup patching, and clear detection in the launcher (`src/rom_catalog.cpp`, `src/roulette_core.cpp`, `src/game_completion.hpp`, and `src/main.cpp`).
2. Document its fingerprint in `docs/ROM_CATALOG.md`.
3. Move the file with `git mv` from `ROMs/experimental/<console>/` into `ROMs/finished/<console>/`.
