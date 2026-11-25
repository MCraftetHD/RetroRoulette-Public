# Supported ROM fingerprint reference

Retro Roulette accepts only exact catalogued images. The launcher validates full-file size and SHA-1 before importing. Filenames are not part of validation; use the title and revision to identify the catalog entry.

## NES catalog

| Game | Bytes | SHA-1 checked by launcher | NESRecomp mapper |
| --- | ---: | --- | ---: |
| Pac-Man | 24592 | `e7d818e128593109b5c480497a050facc0744f1b` | 0 (NROM) |
| Yoshi’s Cookie | 196624 | `f766507accc0976202c0124d991ddac182cd1aa8` | 4 (MMC3) |
| Wario’s Woods | 524304 | `f0ba657b91d96062d9dbfbaea81bf6ad4b3e5023` | 4 (MMC3) |
| Dr. Mario (Europe) | 65552 | `5911a6fe7a20a514f130fbca3b9ef5e8481fd9f2` | 1 (MMC1) |
| Super Mario Bros. (Europe alternate 1) | 40976 | `353bc2203f8626c5a52cf1e47264acad07503c01` | 0 (NROM) |
| Excitebike (Europe) | 24592 | `406542b9f2bd1b88ed6f3cfc58b6d55bbbbae2da` | 0 (NROM) |
| Mario & Yoshi (Europe) | 163856 | `9ca35258a3637b43c45ef7f17a75c7b32ea969a8` | 1 (MMC1) |
| Metroid (Europe) | 131088 | `3fee66db182cfcf38249815abacf579b933896cb` | 1 (MMC1) |
| Mike Tyson’s Punch-Out!! (Europe PRG 1) | 262160 | `fad710ce737b489b35834aaf43d6660fc3a6b79f` | 9 (MMC2) |
| Teenage Mutant Hero Turtles (Europe) | 262160 | `1975dcab8a9ef18439fe7633b718ae283afcdd10` | 1 (MMC1) |
| Zelda II: The Adventure of Link (Europe PRG 2) | 262160 | `354577d85f6cdaf105b708013b20ac936dc32fa1` | 1 (MMC1) |
| The Adventures of Bayou Billy (USA) | 262160 | `7ebcfdc5cebfcd64bb371ede1af42e1b36a7e3e1` | 1 (MMC1) |
| Castlevania (USA PRG 1) | 131088 | `0d6e5910d09cba12fb8b61123e6f3087a90f503c` | 2 (UxROM) |
| Contra (USA) | 131088 | `c9ea66bb7cb30ad5343f1721b1d4d3219859319b` | 2 (UxROM) |
| Donkey Kong Classics (USA) | 65552 | `c44b17be729ab8dbfa534d92d931503bb42e56d4` | 0 (NROM; private legacy-header cleanup) |
| Ghosts’n Goblins (USA) | 131088 | `1e7e0147dd9275737ca2143de2047cbc9bb12698` | 2 (UxROM) |
| Kirby’s Adventure (USA PRG 1) | 786448 | `f324e7c8c3ad102ecdcca011ecc494f6f345d768` | 4 (MMC3) |
| Lemmings (USA) | 262160 | `62e587ce49ff641fac3be1e6268d21038212d0fa` | 1 (MMC1) |
| Mega Man (USA) | 131088 | `f0cc04fbebb2552687309da9af94750f7161d722` | 2 (UxROM; private legacy-header cleanup) |
| Mega Man 2 (USA) | 262160 | `6b5b9235c3f630486ed8f07a133b044eaa2e22b2` | 1 (MMC1) |
| Mega Man 3 (USA) | 393232 | `53197445e137e47a73fd4876b87e288ed0fed5c6` | 4 (MMC3) |
| Mega Man 4 (USA) | 524304 | `2ae9a049dafc8c7577584b4b9256f7ef8932b29c` | 4 (MMC3) |
| Mega Man 5 (USA) | 524304 | `1748e9b6ecff0c01dd14ecc7a48575e74f88b778` | 4 (MMC3) |
| Mega Man 6 (USA) | 524304 | `32774f6a0982534272679ac424c4191f1be5f689` | 4 (MMC3) |
| Metroid (USA) | 131088 | `166a5b1344b17f98b6b18794094f745f8a7435b8` | 1 (MMC1) |
| Ninja Gaiden (USA alternate 2) | 262288 | `82e8d9e63a2f7cdaefc89ca3a8946b793b15db76` | 1 (MMC1) |
| Teenage Mutant Ninja Turtles (USA) | 262160 | `6e4cd6fa5c1b2df9ea78f85b95599bc4585ce9bb` | 1 (MMC1) |
| Tetris (USA) | 49168 | `a99f922e9da20b2a27e4398348505d2e9d15271b` | 1 (MMC1) |

## SNES catalog

| Game / catalog revision | Bytes | SHA-1 checked by launcher | SNES mapping |
| --- | ---: | --- | --- |
| Donkey Kong Country (USA Rev 2) | 4194304 | `cd606e77ab2034438e06891cd2d067dad69b4d1a` | HiROM |
| Super Mario World (USA) | 524288 | `6b47bb75d16514b6a476aa0c73a683a2a4c18765` | LoROM |
| Super Metroid (USA/Europe Virtual Console image) | 3145728 | `754bfab196c40799a74a79d2bf51dbb850163334` | LoROM; header region code is JPN |

The SNES mapping and checksum data were confirmed with the pinned SNESRecomp ROM probe.
