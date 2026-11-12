# Retro Roulette

Retro Roulette is a **native Qt/C++ desktop launcher**, not a browser game. The current app version is **0.13.0**. It builds for Linux and Windows and includes the source for [NESRecomp](https://github.com/mstan/nesrecomp) as a pinned Git submodule. This private development checkout contains the four ROMs listed below as test inputs; the install/package rules do not include ROMs, and public releases must omit them.

Import a legally obtained NES ROM, then use its build menu to generate game-specific C source with **Decompile Only** or, after enabling native builds in General Settings, compile a native SDL game executable for the current OS. **Only exact ROMs in the built-in hash catalog are admitted**—filenames and mapper headers alone never qualify a game. Build products and imported ROMs stay in the user's application-data directory; no prebuilt game executable needs to be supplied.

NESRecomp is beta static-recompilation software. Catalog membership means the dump is recognized and offered to the build pipeline; it does not promise a complete, bug-free playthrough.

The launcher uses the operating system's general UI sans-serif font with its native fallback, so it remains readable across Linux and Windows without requiring a separately installed font. Its flat, solid-color interface opens at 1280 × 720 by default; use the gear button's General Settings to choose 900p or maximized, adjust custom-cue volume, keep the run panel above the game, and optionally enable native builds or per-game weights. Both of those library features are off by default: roulette uses equal game odds until weights are enabled, and the per-game menu offers decompilation-only output without compiling an executable.

**Classic Hearts** remains the default run mode: complete the configured course and manage shared hearts. Enable **Softcore Medals** in the launcher’s gear-menu **General Settings** to switch to timed survival; the mode, target-time controls, and per-game medal column stay hidden while it is disabled. Softcore keeps one randomly selected game active and awards persistent per-game Bronze, Silver, and Gold medals for surviving one-third, two-thirds, and all of the chosen 1–180 minute target. Its timer advances only while the native game is running and unpaused; hearts remain as retries. General Settings also contains stage ramp pace, custom-cue volume, launcher window sizing, and live-panel always-on-top preferences.

## Clone and build the launcher

The NESRecomp source is a submodule. Clone recursively:

```sh
git clone --recurse-submodules https://github.com/MCraftetHD/retro-roulette.git
cd retro-roulette
```

For an existing checkout:

```sh
git submodule update --init --recursive
```

### Cachy OS / Arch Linux

Install the C++ toolchain, CMake, Ninja, Python 3.11+, Qt 6 Widgets and Multimedia modules, and SDL2 development files:

```sh
sudo pacman -S --needed base-devel cmake ninja python qt6-base qt6-multimedia sdl2
```

Build the launcher and its tests:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/retro-roulette
```

**Decompile Only** configures the upstream NESRecomp project, generates the game's C source, and opens that output folder without compiling an executable. Enable native builds in General Settings to expose **Build Native** / **Rebuild Native** in each game's menu; the first native build also builds NESRecomp's host compiler and can take a few minutes. Generated files and binaries live under Retro Roulette's per-user application data, not in the source checkout.

To install the app and the NESRecomp source needed by its build action:

```sh
cmake --install build --prefix "$HOME/.local"
```

The Linux app is a native ELF executable. Keep SDL2 and Qt 6 runtime libraries, including Qt Multimedia and a platform audio backend/codecs, available when launching it.

### Cross-build a Windows x64 release from Linux

The Windows launcher can be cross-compiled on a 64-bit Linux host with MinGW-w64 and Qt 6 from vcpkg. The scripts below build a MinGW/Qt Windows executable and assemble a portable ZIP containing its Qt DLLs/plugins and the installed NESRecomp support source. The first vcpkg Qt build is large and may take a while.

Install the Linux build prerequisites and bootstrap vcpkg. The first command is for Debian/Ubuntu; on Arch/CachyOS install the equivalent packages with `pacman` (including `mingw-w64-gcc` and `pkgconf`):

```sh
sudo apt-get install build-essential cmake ninja-build git curl zip unzip pkg-config mingw-w64

git clone https://github.com/microsoft/vcpkg.git "$HOME/vcpkg"
"$HOME/vcpkg/bootstrap-vcpkg.sh" -disableMetrics
export VCPKG_ROOT="$HOME/vcpkg"
```

Clone Retro Roulette with its pinned NESRecomp source, or initialize the submodules if you already have a checkout:

```sh
git clone --recurse-submodules https://github.com/MCraftetHD/retro-roulette.git
cd retro-roulette
```

```sh
git submodule update --init --recursive
```

From the repository root, build and package the portable Windows release ZIP:

```sh
scripts/build-windows-mingw.sh
scripts/package-windows-mingw.sh build-win64 "$VCPKG_ROOT" \
  release/RetroRoulette-windows-x64.zip
```

Upload `release/RetroRoulette-windows-x64.zip` as the Windows x64 release asset. It contains `RetroRoulette/bin/retro-roulette.exe`, its Qt runtime and plugins, and `RetroRoulette/share/retro-roulette/nesrecomp`; it contains no ROM images. This is a MinGW-built Windows app, not an MSVC build. The packaged launcher runs on Windows 10/11 x64; building a player's native game runners still requires the Windows-side CMake, Python, and MSVC tools described below. The ZIP is not code-signed.

### Windows 10/11 (x64)

For the complete least-setup path, portable-folder option, troubleshooting, and the blind-seed workflow, see the [Windows Guide](docs/WINDOWS_GUIDE.md). The steps below are the concise source-build reference.

1. Install **Visual Studio 2022** (or Build Tools) with the **Desktop development with C++** workload and the Windows 10/11 SDK. Install Git, CMake 3.21+, and Python 3.11+ as well.
2. Install a matching **Qt 6 MSVC 2022 64-bit** kit with the Qt Online Installer. The required Qt modules are **Core, Gui, Widgets, Network, and Multimedia**. Do not use a MinGW Qt kit with the MSVC compiler.
3. Clone this repository with its nested NESRecomp dependencies:

   ```powershell
   git clone --recurse-submodules https://github.com/MCraftetHD/retro-roulette.git
   cd retro-roulette
   ```

   For an existing checkout, open its directory and run `git submodule update --init --recursive`.

4. Open **Developer PowerShell for VS 2022** (x64) so `cl.exe` and the Windows SDK are on `PATH`. Set `$qtRoot` to the installed MSVC kit directory. The example assumes Qt 6.8.3; substitute your installed 6.x version if different:

   ```powershell
   $qtRoot = "C:/Qt/6.8.3/msvc2022_64"
   $env:CMAKE_PREFIX_PATH = $qtRoot
   cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
     -DCMAKE_PREFIX_PATH="$qtRoot"
   cmake --build build --config Release --parallel
   ctest --test-dir build -C Release --output-on-failure
   .\build\Release\retro-roulette.exe
   ```

   If CMake does not find Qt automatically, use this configure command instead:

   ```powershell
   cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
     -DQt6_DIR="$qtRoot/lib/cmake/Qt6"
   ```

The launcher is `build/Release/retro-roulette.exe`. For a deployable folder containing the launcher, the installed NESRecomp source, Qt runtime DLLs, and Qt plugins, run:

```powershell
cmake --install build --config Release --prefix dist
& "$qtRoot/bin/windeployqt.exe" --release --compiler-runtime `
  "dist/bin/retro-roulette.exe"
```

Run the packaged app from `dist/bin`. The recursive NESRecomp checkout includes its x64 Windows SDL2 development files for building the native game runners; keep the submodules initialized. The first **Build Native** action still needs CMake, Python 3.11+, and the MSVC toolchain available in the launching environment. The package intentionally contains no ROMs or prebuilt game binaries. NESRecomp is under its upstream PolyForm Noncommercial license; review the license and permissions before commercial use.

## Add a game and build it

1. Obtain a ROM you are legally allowed to use and choose **Add ROMs**. The launcher checks file size plus the full SHA-1 against the built-in catalog. Unknown, modified, and unlisted revisions are rejected before being copied.
2. A verified match is assigned its catalog title and fixed 1–5-star normal-difficulty indicator. The player cannot edit this rating or the matched title.
3. Select **Build Native**. The launcher configures `third_party/nesrecomp/runner/cyc/project`, passes the verified local ROM as `NESRECOMP_ROM` (or a private derived copy for Pac-Man’s startup bypass), builds into a per-game app-data folder, and remembers the resulting native executable. The next build of that game is a rebuild.
4. After a successful build, select the game and spin up a roulette run. The game runs as a native process; the always-on-top Retro Roulette panel tracks the round and global hearts.

The first build requires CMake, Python 3.11+, a C/C++ compiler and SDL2 development files. If SDL2 is missing, NESRecomp can fall back to a headless build; Retro Roulette detects that and asks you to install SDL2 rather than treating it as a playable game. Unsupported mapper/board, malformed images, and other code-generation/build errors are shown in the build log.

## Supported ROM catalog and reference ratings

This test catalog contains **only the four exact ROM files already in this repository**. The launcher checks exact file size and full-file SHA-1; renamed files do not bypass the check, and an alternate dump, modified image, or unlisted game is rejected. These fingerprints are calculated directly from the checked-in test files and mirrored in `src/rom_catalog.cpp`.

The difficulty stars are fixed normal-game reference indicators, not player settings. Each imported game also has an editable relative selection weight; the stars do not influence how frequently the planner selects it.

| Supported game | Catalog star reference | ROM file in this private test checkout |
| --- | --- | --- |
| Pac-Man | ★☆☆☆☆ | `Pac-Man (U) (Namco).nes` |
| Yoshi’s Cookie | ★★☆☆☆ | `Yoshi's Cookie (U).nes` |
| Wario’s Woods | ★★★☆☆ | `Wario's Woods (U).nes` |
| Dr. Mario | ★★★★☆ | `Dr Mario (E).nes` |

| Game | Bytes | SHA-1 checked by launcher | NESRecomp mapper |
| --- | ---: | --- | ---: |
| Pac-Man | 24592 | `e7d818e128593109b5c480497a050facc0744f1b` | 0 (NROM) |
| Yoshi’s Cookie | 196624 | `f766507accc0976202c0124d991ddac182cd1aa8` | 4 (MMC3) |
| Wario’s Woods | 524304 | `f0ba657b91d96062d9dbfbaea81bf6ad4b3e5023` | 4 (MMC3) |
| Dr. Mario (Europe) | 65552 | `5911a6fe7a20a514f130fbca3b9ef5e8481fd9f2` | 1 (MMC1) |

Uncatalogued ROMs are rejected; there is no fallback rating or “try anyway” path. The previous broader title list was not based on the user's supplied ROMs and is intentionally not part of this supported-game catalog. Public releases must remove the private test ROM files; CMake installs only the launcher and NESRecomp source, not the ROMs.

## Roulette rules

- Default goal: **30 levels**; configurable from 1 to 100.
- Default shared life pool: **3 hearts**; configurable from 1 to 9.
- Per-game weights are **off by default**, so every selected game has equal odds. Enable them in General Settings to edit a saved relative weight from **0% to 500%**: **100%** is baseline, higher weights make a game more common, and **0%** removes it from roulette selection without removing it from the library. Weights—not catalog stars—determine game frequency when enabled; the fixed 1–5-star rating is reference only.
- Ramp pace can be **Steady**, **Gentle** (slow start), **Fast** (hard early), or **No ramp**. It shapes pressure and the run’s Yoshi’s Cookie, Wario’s Woods, and Dr. Mario level progression. A player-entered seed reproduces the same game order and level selections.
- With equal positive weights, the same game is not selected twice in a row when another weighted game is available; unequal weights use the requested relative chances directly and may produce consecutive picks. Pac-Man levels advance with each roulette level. Yoshi’s Cookie gets a seeded random round/stage (all 100 combinations are eligible on every level), Wario’s Woods gets a seeded round from 1–104, and Dr. Mario gets a seeded level from 0–20; each is probability-biased toward later, harder starts as the run progresses.
- **Save Blind Seed** writes a shareable `.rrseed` file with the seed, run settings, ordered eligible game fingerprints, and their selection weights—never ROM data. **Open Blind Seed** checks that every exact supported ROM and current native build is present before starting. The shared run uses the sender’s game order, weights, ramp, length, and hearts; the run panel labels it “BLIND SEED” instead of showing the seed or previewing the upcoming game order. The current game is revealed when its level starts. The file is a portable run recipe, not an encrypted secret; the blind behavior keeps the itinerary out of the app’s run panel. Recipients must separately import and build the same ROMs; see the [Blind Seed Sharing Guide](docs/BLIND_SEED_GUIDE.md) for both sides of the workflow.
- **Next Game · Level Cleared** advances to the next native game. **Lose a Heart** spends one global heart and retries the current level; zero hearts ends the run. If a game window is closed unexpectedly, **Reopen Game** appears beside the heart counter to restart the current level.
- **Full Pause** freezes guest emulation and pauses audio; the run timer stops until resumed. Each manually cleared level saves a runner state plus run metadata in app data. **Resume Saved Level** in the launcher restores the latest checkpoint; clear the restored level again to continue. Current native runners are required.
- **Custom Soundboard** lets players add, preview, replace, or clear their own sounds for level clears and lost lives. No sounds are bundled or assigned by default. The launcher imports and stores user-selected files in app data; common WAV, MP3, OGG, FLAC, M4A, AAC, AIFF, and WMA formats are offered, with decoding dependent on the Qt Multimedia codecs available on the system.
- No controller input is synthesized; the launcher leaves the player's pad available throughout startup and play. Pac-Man’s exact catalogued ROM gets a private three-byte startup-path patch: after natural reset/initialization, its existing Start-transition code runs and clears demo mode. The original ROM is never modified; its level is set through the runner’s local RAM interface. Yoshi’s Cookie’s selected round/stage bytes are held while the launcher waits for the ROM’s title initialization, then advances its paired mode/transition bytes `$03D9/$03DA` through the menu states and releases the holds after the selected-stage start screen is reached. During that transition, the visible window keeps presenting the last complete title frame while emulation continues; it switches to the stable selected-stage screen after the transition frames have completed, rather than hiding the window or showing partial wipes. Wario’s Woods’ selected round byte is held while the launcher advances its game-state byte `$6292` through the original RAM-driven title, round-select, and start states; the hold is released after the game enters the active round. Dr. Mario’s exact European ROM uses a private verified startup patch to leave its title loop through the game's own mode state into level initialization; its selected 0–20 level is held at `$0316` for the first 100 emulated frames, then released. The startup schedule contains RAM writes only—no controller buttons are replayed or synthesized—and the original ROM on disk is never modified.
- Hold **Tab** (or the controller’s right trigger) to fast-forward. Newly built runners keep audio audible in fast-forward while capping queued sound to about 100 ms to avoid growing latency; at high speed, excess audio frames may be dropped. Rebuild existing native games after updating the launcher to use this audio behavior, full-pause controls, and runner startup/presentation fixes.
- The launcher does not yet detect level completion/death automatically. After clearing a level, use **Next Game · Level Cleared** in the overlay; the next roulette game then launches.
- Library filters cover genre, console, publisher, series, release-year range, minimum reference stars, native-build status, and run-pool state. Genre tags include sidescroller, platformer, beat ’em up, metroidvania, action-adventure, RPG, adventure, puzzle, and puzzle-adventure, plus arcade/action/maze/strategy. Filters only change row visibility; **USE** checkboxes decide run inclusion. Sorting is a separate control: reorder the complete library by title, publisher, console, series, release year, stars, run weight, or build status, ascending or descending. Sorting never hides games or changes roulette selection order. The four currently supported NES games only match the arcade/action/maze/puzzle/strategy tags, so the other genre filters will be empty until matching games are catalogued. Release years mean first NES/Famicom release year; stars are reference difficulty, not roulette odds. The current build targets NES; other consoles are future work.
- ROMs, built executables, and settings are kept in per-user app-data directories.

## NESRecomp integration and compatibility

The app uses the pinned NESRecomp submodule's own `runner/cyc/project` CMake entry point rather than just running the standalone code generator. That entry point builds the host compiler, translates a user-selected ROM, links the generated code with the NES runtime, and produces a native game executable. See upstream [cycle backend project instructions](https://github.com/mstan/nesrecomp/blob/master/runner/cyc/PROJECTS.md), [mapper support](https://github.com/mstan/nesrecomp#mapper-support), and [license](https://github.com/mstan/nesrecomp/blob/master/LICENSE).

Pac-Man is useful for difficulty progression, but it does **not** provide a different maze layout for every level: its level counter changes difficulty, ghost behavior, and fruit progression while using the same basic maze. The checked-in ROM exposes the level at CPU RAM `$0068`; Retro Roulette holds that byte at the roulette level’s zero-based selection through the local debug interface. To skip the title wait without synthesizing input, the launcher verifies the original ROM hash, makes a user-data copy, and redirects the title-loop jump at file offset `$0501` (`JMP $C250`) to the ROM’s existing `$C4FD` Start-transition path. The ROM’s natural reset and initialization still run first; its original image is left untouched. An input-free headless run showed READY at frame 400 and an active maze/game scene by frame 850, with demo flag `$0048=00`; this verifies the startup bypass but is not a claim of full-playthrough testing. See the [Pac-Man NES RAM map](https://datacrystal.tcrf.net/wiki/Pac-Man_(NES,_Famicom_Disk_System)/RAM_map).

The exact supported Yoshi’s Cookie ROM exposes round `$040B`, stage `$040C`, and paired mode/transition bytes `$03D9/$03DA`. For every roulette level, the seeded planner independently samples a round/stage from all 100 combinations, using a soft probability bias toward later combinations as the run progresses rather than unlocking them linearly. Because the game resets these bytes during its natural boot path, the launcher holds the selected values from connection and confirms them by readback. After the title finishes initializing, paired RAM writes advance the mode/transition bytes (`$03D9/$03DA`) from the title state through the one-player setup and push-Start state (`$14`) into gameplay (`$02`), without touching controller input. The SDL runner keeps its window visible but holds the last complete title frame during those transitions, then resumes presentation after the selected-stage start screen is confirmed and has had time to settle. It releases the selection holds after confirming play. Exact-ROM headless runs confirmed Round 08 / Stage 07 survives startup and appears in the active game. See the [Yoshi’s Cookie NES RAM map](https://datacrystal.tcrf.net/wiki/Yoshi%27s_Cookie_(NES)/RAM_map).

Wario’s Woods supports randomized round starts on the exact catalogued US ROM. Holding `$6291` through the normal menu/startup path selects the corresponding zero-based round byte; sample rounds 1, 2, 5, 100, and 104 were confirmed in headless runs, including both boundaries. The launcher instead reads the original title/round-selection state at `$6292` and advances it with RAM writes (`$04`, `$07`, then `$17`) to enter Round Game; the selected value in `$6291` remains held throughout initialization. It releases that hold when the game reaches active state `$00`. No controller buttons or timed input route are used, so normal controller input remains available. The community [practice hack](https://github.com/SBDWolf/Warios-Woods-NES-Practice-Hack) was a research lead, not a dependency.

The Dr. Mario integration targets only the checked-in European dump (full-file SHA-1 above). I assembled the region-specific [Dr. Mario disassembly](https://github.com/Nostaljipi/dr-mario-disassembly) in its EU configuration and confirmed its complete output matches that ROM byte-for-byte. The verified option value is `$0316` (0–20); the private runtime patch at file offset `$1923` replaces the title loop's start-button test/back edge with the game's own mode-state increments, reaching its normal level-init path without modifying controller state. Input-free CYC runs confirmed displayed levels 0, 5, and 20 with the corresponding 4, 24, and 84 viruses, and confirmed that releasing the RAM hold after frame 100 preserves the selected level. This validates startup and the range boundaries, not full-game completion.

For this implementation pass, the supported catalog is limited to the exact Pac-Man, Yoshi’s Cookie, Wario’s Woods, and Dr. Mario (Europe) files in this private development checkout. Each original image is hash-verified before build and passed to the NESRecomp cycle-game CMake project; Pac-Man and Dr. Mario use derived startup-patched copies for runtime after verification. The exact ROM bytes remain local build inputs; no public-release package should include them. The pinned recompiler pipeline was configured and built separately for the three earlier images; Dr. Mario (Europe) has since been added to the exact-ROM catalog and its input-free level-start path was verified with the cycle interpreter. These checks verify startup for the exact dumps, not full playthroughs; Yoshi’s Cookie and Wario’s Woods still execute most cycles through the interpreter.

## Development tests

The deterministic run planner and fixed-rating catalog have a small C++ test target:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```
