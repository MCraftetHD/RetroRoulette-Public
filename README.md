# Retro Roulette

Retro Roulette is a native Qt 6/C++ desktop launcher for Linux and Windows. The launcher can be built natively on either OS; Linux can also cross-compile a portable Windows x64 build with MinGW-w64 and vcpkg. NESRecomp is included as a pinned Git submodule. This private development checkout contains 23 exact test ROMs under `ROMs/` and the repository root; public builds and packages must not distribute ROM images.

The app imports only legally obtained, exact ROM revisions in its built-in hash catalog. Build products and imported ROMs stay in per-user application data. NESRecomp is beta static-recompilation software: a catalog match does not guarantee a complete playthrough.

## Build from source

Platform prerequisites, Linux and Windows build steps, Linux-to-Windows cross-compilation, packaging, and development tests are in the [Build Instructions](docs/BUILDING.md).

Quick start from a fresh checkout:

```sh
git clone --recurse-submodules https://github.com/MCraftetHD/retro-roulette.git
cd retro-roulette
python3 scripts/build.py --target native
```

## Add a game and build it

1. Obtain a ROM you are legally allowed to use and choose **Add ROMs**. The launcher checks file size plus the full SHA-1 against the built-in catalog. Unknown, modified, and unlisted revisions are rejected before being copied.
2. A verified match is assigned its catalog title and fixed 1–5-star normal-difficulty indicator. The player cannot edit this rating or the matched title.
3. Use **Decompile Only** to generate and open the game-specific C output, or enable native builds in General Settings and choose **Build Native** beside the game. The launcher configures `third_party/nesrecomp/runner/cyc/project`, passes the verified local ROM as `NESRECOMP_ROM` (or a private derived copy for game-specific startup/header compatibility), builds into a per-game app-data folder, and remembers the resulting native executable. The next build of that game is a rebuild.
4. After a successful build, select the game and spin up a roulette run. The game runs as a native process; the always-on-top Retro Roulette panel tracks the round and global hearts.

The first build requires CMake, Python 3.11+, a C/C++ compiler and SDL2 development files. If SDL2 is missing, NESRecomp can fall back to a headless build; Retro Roulette detects that and asks you to install SDL2 rather than treating it as a playable game. Unsupported mapper/board, malformed images, and other code-generation/build errors are shown in the build log.

### Verbose launch diagnostics (Linux)

To run the launcher from a terminal and capture native-game stdout/stderr as well as launcher output, use:

```bash
scripts/run-verbose.sh [path/to/retro-roulette]
```

The path is optional when `retro-roulette` is on `PATH` or the launcher is in the checkout's `build/` directory. The script prints output to the terminal and saves a copy to `~/retro-roulette-verbose.log` (override the destination with `RR_VERBOSE_LOG=/path/to/log`). Reproduce the issue, close the launcher, then share that log. This verbose mode is opt-in and does not change normal launches.

## Controller input

Native game windows use NESRecomp’s SDL GameController layer. SDL-mapped controllers are read on game startup and detected on hot-plug; no controller is required to use the keyboard. The standard mapping is **D-pad or left stick** for directions, controller **A** for NES A, **X** for NES B, **Start** for Start, and **Back** for Select. The right trigger fast-forwards (the launcher also supports **Tab**). The launcher-built runner enables SDL background controller events so input continues while the always-on-top run panel has focus. A controller must be recognized by SDL as a GameController; some generic devices may need an SDL mapping. Physical-device testing depends on the player’s OS/device and was not possible in the headless development environment.

## Supported ROM catalog and reference ratings

This test catalog contains **only the 23 exact ROM files already in this repository**. The launcher checks exact file size and full-file SHA-1; renamed files do not bypass the check, and an alternate dump, modified image, or unlisted game is rejected. These fingerprints are calculated directly from the checked-in test files and mirrored in `src/rom_catalog.cpp`.

The difficulty stars are fixed normal-game reference indicators, not player settings. Each imported game also has an editable relative selection weight; the stars do not influence how frequently the planner selects it.

| Supported game | Catalog star reference | ROM file in this private test checkout |
| --- | --- | --- |
| Pac-Man | ★☆☆☆☆ | `ROMs/Pac-Man (U) (Namco).nes` |
| Yoshi’s Cookie | ★★☆☆☆ | `ROMs/Yoshi's Cookie (U).nes` |
| Wario’s Woods | ★★★☆☆ | `ROMs/Wario's Woods (U).nes` |
| Dr. Mario | ★★★★☆ | `ROMs/Dr Mario (E).nes` |
| Super Mario Bros. | ★★★☆☆ | `ROMs/Super Mario Bros (E) [a1].nes` |
| Excitebike | ★★☆☆☆ | `ROMs/Excitebike (E).nes` |
| Mario & Yoshi | ★★☆☆☆ | `ROMs/Mario & Yoshi (E) [!].nes` |
| Metroid | ★★★★☆ | `ROMs/Metroid (E) [!].nes` |
| Mike Tyson’s Punch-Out!! | ★★★★☆ | `ROMs/Mike Tyson's Punch-Out!! (E) (PRG 1) [!].nes` |
| Teenage Mutant Hero Turtles | ★★★★☆ | `ROMs/Teenage Mutant Hero Turtles (E).nes` |
| Zelda II: The Adventure of Link | ★★★★★ | `ROMs/Zelda 2 - The Adventure of Link (E) (PRG 2).nes` |
| The Adventures of Bayou Billy | ★★★☆☆ | `Adventures of Bayou Billy, The (U).nes` |
| Castlevania | ★★★★☆ | `Castlevania (U) (PRG 1).nes` |
| Contra | ★★★★☆ | `Contra (U).nes` |
| Donkey Kong Classics | ★★☆☆☆ | `Donkey Kong Classics (U).nes` |
| Ghosts’n Goblins (USA) | ★★★★★ | `Ghosts'n Goblins (U).nes` |
| Kirby’s Adventure | ★★☆☆☆ | `Kirby's Adventure (U) (PRG 1) [!].nes` |
| Lemmings | ★★★☆☆ | `Lemmings (U).nes` |
| Metroid (USA) | ★★★★☆ | `Metroid (U).nes` |
| Ninja Gaiden | ★★★★☆ | `Ninja Gaiden (U) [a2].nes` |
| Teenage Mutant Ninja Turtles | ★★★★☆ | `Teenage Mutant Ninja Turtles (U).nes` |
| Tetris | ★★☆☆☆ | `Tetris (U) [!].nes` |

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
| Metroid (USA) | 131088 | `166a5b1344b17f98b6b18794094f745f8a7435b8` | 1 (MMC1) |
| Ninja Gaiden (USA alternate 2) | 262288 | `82e8d9e63a2f7cdaefc89ca3a8946b793b15db76` | 1 (MMC1) |
| Teenage Mutant Ninja Turtles (USA) | 262160 | `6e4cd6fa5c1b2df9ea78f85b95599bc4585ce9bb` | 1 (MMC1) |
| Tetris (USA) | 49168 | `a99f922e9da20b2a27e4398348505d2e9d15271b` | 1 (MMC1) |

Uncatalogued ROMs are rejected; there is no fallback rating or “try anyway” path. Donkey Kong Classics is catalogued by its original hash; its obsolete `DiskDude!` iNES header tail is cleared in a private derived file, and its damaged mapper field is repaired to mapper 3 (CNROM), required for the cartridge's four CHR banks. The imported original is never modified. The Library tools settings include a clearly marked **Experimental** section: sequential (default) or simultaneous (up to two games at once) native builds, plus an opt-in auto-advance detector. The latter samples stable major image changes in every supported game; it can mistake room/menu/death transitions for completion, so it is off by default and remains experimental. Public releases must remove the private test ROM files; CMake installs only the launcher and NESRecomp source, not the ROMs.

## Roulette rules

- Default goal: **30 levels**; configurable from 1 to 100.
- Default shared life pool: **3 hearts**; configurable from 1 to 9.
- Per-game weights are **off by default**, so every selected game has equal odds. Enable them in General Settings to edit a saved relative weight from **0% to 500%**: **100%** is baseline, higher weights make a game more common, and **0%** removes it from roulette selection without removing it from the library. Weights—not catalog stars—determine game frequency when enabled; the fixed 1–5-star rating is reference only.
- Ramp pace can be **Steady**, **Gentle** (slow start), **Fast** (hard early), or **No ramp**. It shapes pressure and supported games’ level progression. A player-entered seed reproduces the same game order and level selections. Super Mario Bros. samples all 32 starts (World 1-1 through 8-4); Contra's eight stages and Tetris' 0–19 starting speeds are randomized with later, harder starts favored as the run ramps. Excitebike starts its default A-selection challenge race on track 1; Mario & Yoshi starts in its default game-A setting.
- With equal positive weights, the same game is not selected twice in a row when another weighted game is available; unequal weights use the requested relative chances directly and may produce consecutive picks. Donkey Kong Classics samples all four title-menu modes: Donkey Kong or Donkey Kong Jr, each with Game A (easier) or Game B (harder); a finite input schedule selects the mode and starts play. Pac-Man levels advance with each roulette level. Yoshi’s Cookie gets a seeded random round/stage (all 100 combinations are eligible on every level), Wario’s Woods gets a seeded round from 1–104, Dr. Mario gets a seeded level from 0–20, Metroid samples its five area-entry rooms, Punch-Out samples its 14 standard opponents, the supported US Ghosts’n Goblins ROM selects among 11 verified starts (1A, 1B, 1C, 2A, 2B, 2C, 3A, 3B, 4A, 5 and 6), Ninja Gaiden selects among 22 stages (1-1 through 6-5), Contra selects among eight stages, Nintendo Tetris selects a starting speed from levels 0–19, and Zelda II plans the opening area plus six palaces. These selection sets are seeded and progression-biased; Zelda II's planned palace choice and Lemmings' 120-level route are not yet applied by startup injection. Lemmings remains on its title/menu flow; its password/state path still needs implementation. Automation support is game-specific and documented below.
- **Save Blind Seed** writes a shareable `.rrseed` file with the seed, run settings, ordered eligible game fingerprints, and their selection weights—never ROM data. **Open Blind Seed** checks that every exact supported ROM and current native build is present before starting. The shared run uses the sender’s game order, weights, ramp, length, and hearts; the run panel labels it “BLIND SEED” instead of showing the seed or previewing the upcoming game order. The current game is revealed when its level starts. The file is a portable run recipe, not an encrypted secret; the blind behavior keeps the itinerary out of the app’s run panel. Recipients must separately import and build the same ROMs; see the [Blind Seed Sharing Guide](docs/BLIND_SEED_GUIDE.md) for both sides of the workflow.
- **Next Game · Level Cleared** advances to the next native game. **Lose a Heart** spends one global heart and retries the current level; zero hearts ends the run. If a game window is closed unexpectedly, **Reopen Game** appears beside the heart counter to restart the current level.
- **Full Pause** freezes guest emulation and pauses audio; the run timer stops until resumed. Each manually cleared level saves a runner state plus run metadata in app data. **Resume Saved Level** in the launcher restores the latest checkpoint; clear the restored level again to continue. Current native runners are required.
- **Custom Soundboard** lets players add, preview, replace, or clear their own sounds for level clears and lost lives. No sounds are bundled or assigned by default. The launcher imports and stores user-selected files in app data; common WAV, MP3, OGG, FLAC, M4A, AAC, AIFF, and WMA formats are offered, with decoding dependent on the Qt Multimedia codecs available on the system.
- Startup button schedules are finite and release back to live SDL controller input; automated ROM edits are hash-checked and written to private copies, leaving imported images unchanged. Donkey Kong Classics’ four-mode menu selection and automatic start were exercised in headless runs. Its catalogued dump advertises mapper 0 despite containing four switchable CHR banks; with mapper 0 the title/menu and gameplay tiles are visibly corrupted. The private runtime copy now clears the legacy `DiskDude!` tail and sets CNROM mapper 3. Headless native runs show the title/menu and both Donkey Kong / Donkey Kong Jr modes rendering with the expected graphics; all four Game A/B mode schedules remain supported. The US Ghosts’n Goblins ROM uses a private stage-selector patch and runtime selector byte to pick among 11 verified starts; three documented codes (2D, 4B and 7) produced blank screens in this runner and are excluded. The Europe ROM has been removed from the supported catalog for now. Contra's `$0030` stage selector and Nintendo Tetris' `$0047` starting-speed byte are now held during their title/menu start schedules, but those startup routes still need native end-to-end verification. Experimental auto-advance samples rendered frames for stable major scene changes across all supported games. Its generic heuristic may misinterpret room/menu/death transitions as clears; it is off by default, ignores the first stable scene transition for startup calibration, and has not been end-to-end validated across the catalog. Ninja Gaiden holds its current-stage byte during its normal title/Act startup; stage 4-4 and 6-5 were confirmed headlessly, and its level list is seeded and ramp-biased. Metroid retains its five area-entry starts; the run panel frames each as a room traversal challenge (reach the exit), with the existing manual level-clear control used after crossing. Metroid’s per-area patch and Norfair start were confirmed headlessly. When native builds are enabled, Metroid and Punch-Out!! compile/cache the selected area/opponent variant on first use rather than blocking roulette startup on a missing variant. The Punch-Out!! patch itself remains runtime-unverified. Excitebike and Mario & Yoshi retain their tested default starts. Teenage Mutant Hero Turtles was manually entered into Area 1 gameplay, but the generated planner-selected stage route is unverified. Zelda II’s manual registration/start sequence entered AAA and reached North Palace; the new launcher schedule and save detection remain unverified. The roulette planner’s Zelda II palace choice is not applied yet.
- Hold **Tab** (or the controller’s right trigger) to fast-forward. Newly built runners keep audio audible in fast-forward while capping queued sound to about 100 ms to avoid growing latency; at high speed, excess audio frames may be dropped. Rebuild existing native games after updating the launcher to use this audio behavior, full-pause controls, background gamepad input while the run panel is on top, and cheat-only startup schedules that preserve live controller input; rebuild existing native games to receive these runner fixes.
- Automatic completion is experimental and opt-in in General Settings. The generic image-transition detector monitors all supported games and advances after a large scene change remains stable; it may mistake ordinary room/menu/death transitions for clears and has not been validated for every title. Turn it off to use **Next Game · Level Cleared** manually.
- Library filters cover genre, console, publisher, series, release-year range, minimum reference stars, native-build status, and run-pool state. Genre tags include sidescroller, platformer, beat ’em up, metroidvania, action-adventure, RPG, adventure, puzzle, and puzzle-adventure, plus arcade/action/maze/strategy. Filters only change row visibility; **USE** checkboxes decide run inclusion. Sorting is a separate control: reorder the complete library by title, publisher, console, series, release year, stars, run weight, or build status, ascending or descending. Sorting never hides games or changes roulette selection order. The 22 currently supported NES ROMs match the racing/sports/boxing/arcade/action/maze/platformer/side-scroller/puzzle/strategy/beat ’em up/run-and-gun/adventure tags; the other genre filters will be empty until matching games are catalogued. Release years mean first NES/Famicom release year; stars are reference difficulty, not roulette odds. The current build targets NES; other consoles are future work.
- ROMs, built executables, and settings are kept in per-user app-data directories.

## Randomized diagnostics and bug reports

With Python 3 installed and a native NESRecomp executable built for a game you own, open that game's **⋯** menu beside BUILD NATIVE and choose **TEST GAME · RANDOMIZED**. Set the run count, frames per run, and an optional reproducible seed; the dialog streams progress and opens the resulting ZIP report. The action is enabled for games with a current native build. The installed launcher bundles the harness under its support directory. You can also run the same smoke-test harness from a terminal:

```sh
python3 scripts/diagnose-game.py --runner /path/to/nes_game --rom "/path/to/your-game.nes" --runs 4 --frames 900
```

It generates seeded randomized controller schedules, runs each schedule through both native and interpreter-only execution, checks exits/timeouts and expected artifacts, then compares their per-frame state/trace logs and rendered screenshots. For the exact Donkey Kong Classics ROM it also cycles through the four Donkey Kong / Donkey Kong Jr and Game A/B menu combinations. It automatically writes `retro-roulette-diagnostics.zip` with a JSON/text summary, schedules, runner output, frame-hash logs, and screenshots. The ZIP does **not** include your ROM or executable; screenshots and memory-derived logs may still contain game content, so inspect them before sharing. Attach the ZIP to a bug report or paste its `README.txt` summary when asking for help. Use `--seed N` to reproduce a run and `--output PATH` to choose where the ZIP is saved. For example, `--runs 12 --frames 3600 --seed 1234` performs a longer randomized sweep.

The harness is an exploratory smoke test, not an emulator certification: inputs are randomized and may not reach gameplay in every title, and passing execution/parity checks cannot establish that graphics, controls, level selection, or game completion are correct. It compares native against interpreter-only behavior, so a bug shared by both paths can still pass. It recognizes the exact catalogued Donkey Kong Classics dump and applies its verified header/mapper repair to a temporary copy only; the source ROM is never changed.

## NESRecomp integration and compatibility

The app uses the pinned NESRecomp submodule's own `runner/cyc/project` CMake entry point rather than just running the standalone code generator. That entry point builds the host compiler, translates a user-selected ROM, links the generated code with the NES runtime, and produces a native game executable. See upstream [cycle backend project instructions](https://github.com/mstan/nesrecomp/blob/master/runner/cyc/PROJECTS.md), [mapper support](https://github.com/mstan/nesrecomp#mapper-support), and [license](https://github.com/mstan/nesrecomp/blob/master/LICENSE).

Pac-Man is useful for difficulty progression, but it does **not** provide a different maze layout for every level: its level counter changes difficulty, ghost behavior, and fruit progression while using the same basic maze. The checked-in ROM exposes the level at CPU RAM `$0068`; Retro Roulette holds that byte at the roulette level’s zero-based selection through the local debug interface. To skip the title wait without synthesizing input, the launcher verifies the original ROM hash, makes a user-data copy, and redirects the title-loop jump at file offset `$0501` (`JMP $C250`) to the ROM’s existing `$C4FD` Start-transition path. The ROM’s natural reset and initialization still run first; its original image is left untouched. An input-free headless run showed READY at frame 400 and an active maze/game scene by frame 850, with demo flag `$0048=00`; this verifies the startup bypass but is not a claim of full-playthrough testing. See the [Pac-Man NES RAM map](https://datacrystal.tcrf.net/wiki/Pac-Man_(NES,_Famicom_Disk_System)/RAM_map).

The exact supported Yoshi’s Cookie ROM exposes round `$040B`, stage `$040C`, and paired mode/transition bytes `$03D9/$03DA`. For every roulette level, the seeded planner independently samples a round/stage from all 100 combinations, using a soft probability bias toward later combinations as the run progresses rather than unlocking them linearly. Because the game resets these bytes during its natural boot path, the launcher holds the selected values from connection and confirms them by readback. After the title finishes initializing, paired RAM writes advance the mode/transition bytes (`$03D9/$03DA`) from the title state through the one-player setup and push-Start state (`$14`) into gameplay (`$02`), without touching controller input. The SDL runner keeps its window visible but holds the last complete title frame during those transitions, then resumes presentation after the selected-stage start screen is confirmed and has had time to settle. It releases the selection holds after confirming play. Exact-ROM headless runs confirmed Round 08 / Stage 07 survives startup and appears in the active game. See the [Yoshi’s Cookie NES RAM map](https://datacrystal.tcrf.net/wiki/Yoshi%27s_Cookie_(NES)/RAM_map).

Wario’s Woods supports randomized round starts on the exact catalogued US ROM. Holding `$6291` through the normal menu/startup path selects the corresponding zero-based round byte; sample rounds 1, 2, 5, 100, and 104 were confirmed in headless runs, including both boundaries. The launcher instead reads the original title/round-selection state at `$6292` and advances it with RAM writes (`$04`, `$07`, then `$17`) to enter Round Game; the selected value in `$6291` remains held throughout initialization. It releases that hold when the game reaches active state `$00`. No controller buttons or timed input route are used, so normal controller input remains available. The community [practice hack](https://github.com/SBDWolf/Warios-Woods-NES-Practice-Hack) was a research lead, not a dependency.

The Dr. Mario integration targets only the checked-in European dump (full-file SHA-1 above). I assembled the region-specific [Dr. Mario disassembly](https://github.com/Nostaljipi/dr-mario-disassembly) in its EU configuration and confirmed its complete output matches that ROM byte-for-byte. The verified option value is `$0316` (0–20); the private runtime patch at file offset `$1923` replaces the title loop's start-button test/back edge with the game's own mode-state increments, reaching its normal level-init path without modifying controller state. Input-free CYC runs confirmed displayed levels 0, 5, and 20 with the corresponding 4, 24, and 84 viruses, and confirmed that releasing the RAM hold after frame 100 preserves the selected level. This validates startup and the range boundaries, not full-game completion.

Super Mario Bros. targets only the checked-in 40,976-byte Europe alternate-1 image (full-file SHA-1 above). Its verified private patch at file offset `$025F` sets A to zero and jumps from the title-menu input check to the original new-game routine at `$82D8`, so the game's own initialization still runs and a held controller cannot select the continue-world path. A startup schedule holds the chosen zero-based world at `$075F`, area at `$0760`, and displayed level at `$075C` through initialization, then releases those RAM holds after 120 frames. The planner maps levels 0–31 to World 1-1 through 8-4 and biases later selections as the run progresses. This automated title/world-level path is specific to the exact catalogued image; the user's original ROM remains unchanged.

The catalog additions from the repository are Metroid (Europe, mapper 1), Mike Tyson’s Punch-Out!! (Europe PRG 1, mapper 9), Teenage Mutant Hero Turtles (Europe, mapper 1), and Zelda II (Europe PRG 2, mapper 1). Each unmodified exact dump passed a NESRecomp headless build. Metroid’s patch at file offset `$D3D` forces the `InArea` initialization value; Norfair was confirmed. Punch-Out’s patch at `$1AAFD` is implemented with an exact-byte check, but the patched ROM has not been recompiled or runtime-verified; opponent-specific starts remain experimental. Both patches are designed to use exact-ROM private copies and build/cache a native variant for the selected planner value. The US Ghosts’n Goblins runtime stage byte has been checked in native headless startup runs; the Europe revision has been removed from the catalog for now. Teenage Mutant Hero Turtles was manually started through its first map selection into Area 1 gameplay, but planner-selected stages and the launcher’s generated sequence are unverified. Zelda II’s manually tested registration sequence entered `AAA` and started North Palace. The new launcher schedule, save-file location/detection, and later palace selection remain unverified. These are headless startup checks, not full-game completion or physical controller testing.
