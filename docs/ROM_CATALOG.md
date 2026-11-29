# Supported ROM fingerprint reference

Retro Roulette accepts only exact catalogued images. The launcher validates full-file size and SHA-1 before importing. Filenames are not part of validation; use the title and revision to identify the catalog entry.

## NES catalog

| Game | Bytes | SHA-1 checked by launcher | NESRecomp mapper |
| --- | ---: | --- | ---: |
| Pac-Man | 24592 | `e7d818e128593109b5c480497a050facc0744f1b` | 0 (NROM) |
| Wario’s Woods | 524304 | `f0ba657b91d96062d9dbfbaea81bf6ad4b3e5023` | 4 (MMC3) |
| Yoshi’s Cookie | 196624 | `f766507accc0976202c0124d991ddac182cd1aa8` | 4 (MMC3) |
| Dr. Mario (Europe) | 65552 | `5911a6fe7a20a514f130fbca3b9ef5e8481fd9f2` | 1 (MMC1) |
| Super Mario Bros. (Europe alternate 1) | 40976 | `353bc2203f8626c5a52cf1e47264acad07503c01` | 0 (NROM) |
| Mario & Yoshi (Europe) | 163856 | `9ca35258a3637b43c45ef7f17a75c7b32ea969a8` | 1 (MMC1) |
| Mike Tyson’s Punch-Out!! (Europe PRG 1) | 262160 | `fad710ce737b489b35834aaf43d6660fc3a6b79f` | 9 (MMC2) |
| Zelda II: The Adventure of Link (Europe PRG 2) | 262160 | `354577d85f6cdaf105b708013b20ac936dc32fa1` | 1 (MMC1) |
| The Adventures of Bayou Billy (USA) | 262160 | `7ebcfdc5cebfcd64bb371ede1af42e1b36a7e3e1` | 1 (MMC1) |
| Kirby’s Adventure (USA PRG 1) | 786448 | `f324e7c8c3ad102ecdcca011ecc494f6f345d768` | 4 (MMC3) |
| Mega Man (USA) | 131088 | `f0cc04fbebb2552687309da9af94750f7161d722` | 2 (UxROM; private legacy-header cleanup) |
| Mega Man 2 (USA) | 262160 | `6b5b9235c3f630486ed8f07a133b044eaa2e22b2` | 1 (MMC1) |
| Mega Man 3 (USA) | 393232 | `53197445e137e47a73fd4876b87e288ed0fed5c6` | 4 (MMC3) |
| Mega Man 4 (USA) | 524304 | `2ae9a049dafc8c7577584b4b9256f7ef8932b29c` | 4 (MMC3) |
| Mega Man 5 (USA) | 524304 | `1748e9b6ecff0c01dd14ecc7a48575e74f88b778` | 4 (MMC3) |
| Mega Man 6 (USA) | 524304 | `32774f6a0982534272679ac424c4191f1be5f689` | 4 (MMC3) |
| Ninja Gaiden (USA alternate 2) | 262288 | `82e8d9e63a2f7cdaefc89ca3a8946b793b15db76` | 1 (MMC1) |
| Tetris (USA) | 49168 | `a99f922e9da20b2a27e4398348505d2e9d15271b` | 1 (MMC1) |

## SNES catalog

| Game / catalog revision | Bytes | SHA-1 checked by launcher | SNES mapping |
| --- | ---: | --- | --- |
| Donkey Kong Country (USA Rev 2) | 4194304 | `cd606e77ab2034438e06891cd2d067dad69b4d1a` | HiROM |
| Super Mario World (USA) | 524288 | `6b47bb75d16514b6a476aa0c73a683a2a4c18765` | LoROM |
| Super Mario World 2: Yoshi’s Island (USA Rev 1) | 2097152 | `34612a93741f156d6e497462ab7f253cb8a959a0` | LoROM (SuperFX) |
| Teenage Mutant Ninja Turtles IV: Turtles in Time (USA) | 1048576 | `4f8fc0f45023e0339e501054b253c33f479a001a` | LoROM |

The SNES mapping and checksum data were confirmed with the pinned SNESRecomp ROM probe.

## Sega Genesis catalog

| Game / catalog revision | Bytes | CRC-32 checked by launcher | Target |
| --- | ---: | --- | --- |
| Sonic the Hedgehog (World, REV00) | 524288 | `0xF9394E97` | `SonicTheHedgehogRecomp` |
| Sonic the Hedgehog 2 (World Rev A / REV01) | 1048576 | `0x7B905383` | `SonicTheHedgehog2Recomp` |
| Knuckles in Sonic 2 (World) | 3407872 | `0x2AC1E7C6` | `SonicTheHedgehog2Recomp` (Knuckles solo) |
| Sonic 3 & Knuckles (World) | 4194304 | `0x63522553` | `Sonic3KRecomp` |
| Sonic 3 & Knuckles (Sega Classics Steam) | 4194304 | `0x0C06AA82` | `Sonic3KRecomp` |
| Sonic the Hedgehog 3 (USA) | 2097152 | `0x9BC192CE` | `Sonic3Recomp` |
| Sonic & Knuckles (World) | 2097152 | `0x0658F691` | `SonicAndKnucklesRecomp` |

Importing a verified Sonic & Knuckles lock-on image (`0xE01F6ED5` for S&K + Sonic 1, `0x2AC1E7C6` for Knuckles in Sonic 2, or `0x63522553` for Sonic 3 & Knuckles) also extracts and CRC-verifies its embedded standalone Sonic 1 REV00, Sonic 2 Rev A, Sonic 3, and Sonic & Knuckles slices automatically.

