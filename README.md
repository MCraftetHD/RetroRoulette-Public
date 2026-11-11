# Retro Roulette

Retro Roulette is a **native desktop launcher** (Qt/C++), not a browser game. It is designed for Linux and Windows and builds to a native Linux executable or Windows `.exe`. It does **not** bundle game ROMs.

The launcher manages a personal library of NES ROMs, records each game's difficulty and its matching native recompiled game executable, then builds a seeded roulette run with a configurable screen goal and shared hearts. The initial defaults are 30 screens and 3 hearts.

## Build Retro Roulette

### Cachy OS / Arch Linux

Install the compiler, CMake, Ninja, and Qt 6 Widgets development packages:

```sh
sudo pacman -S --needed base-devel cmake ninja qt6-base
```

Build and run:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/retro-roulette
```

To install a user-local executable:

```sh
cmake --install build --prefix "$HOME/.local"
```

The Linux executable is a native ELF binary linked against Qt 6. Package it for other machines with the Qt runtime dependencies required by your distribution (or use a Linux packaging/AppImage workflow); do not add ROM files to the package.

### Windows 10/11 (x64)

1. Install Visual Studio 2022 with **Desktop development with C++**, CMake, Ninja, and Qt 6 for the MSVC 2022 x64 toolchain.
2. Open a Developer PowerShell and configure the Qt installation path (adjust the version/path to match your installation):

```powershell
cmake -S . -B build -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_PREFIX_PATH="C:/Qt/6.8.3/msvc2022_64"
cmake --build build
ctest --test-dir build --output-on-failure
```

The launcher executable is `build/retro-roulette.exe`. For a folder you can distribute, run Qt's `windeployqt` on that executable from the matching Qt MSVC environment:

```powershell
windeployqt build/retro-roulette.exe
```

This bundles the Qt runtime only. Keep ROMs, saves, and user game builds out of public releases.

## Add your games

1. Obtain a ROM you are legally allowed to use and choose **Add ROMs**. Retro Roulette copies the selected file to its per-user application data directory; ROM data is not copied into the repository or release package.
2. The library defaults to A–Z. Click the **Game** or **Console** column header to sort by title or console.
3. Set the title and the game's 1–5 difficulty rating in the library.
4. Use **Generate C** to ask the NESRecomp CLI to generate static-recompiled C source, or generate it using the CLI yourself.
5. Build that output as part of a compatible, title-specific NESRecomp game project. **Generated C alone is not a playable game executable.**
6. Choose **Attach EXE** on Windows or the native Linux executable on Linux. The selected binary must match the current OS.
6. Select the game and spin up a run. The native game launches separately; the always-on-top roulette panel tracks the round and shared hearts. Confirm **Screen Clear** or **Lose a Heart** in the panel to progress.

The launcher uses the ROM as the player's private input/source asset and launches the attached native game build. It does not include a general-purpose NES emulator or automatically turn every arbitrary ROM into a finished port.

### Recompilation and current title coverage

[NESRecomp](https://github.com/mstan/nesrecomp) statically translates NES CPU code to C, but its CLI source-generation step is only one part of a game port: game-specific configuration, runner integration, and validation are still required. The CLI's generated-source output is **not** a standalone playable executable. Refer to the upstream [NESRecomp build documentation](https://github.com/mstan/nesrecomp#how-to-use-nesrecomp) and [game projects](https://github.com/mstan/nesrecomp#game-projects) for per-title workflows and coverage.

Of the three games that were in the original prototype repository:

- **Yoshi’s Cookie** has an upstream [NESRecomp game project](https://github.com/mstan/YoshisCookieRecomp). Use the exact ROM revision that project supports.
- **Pac-Man** and **Wario’s Woods** do not currently have a matching game port listed in NESRecomp's public project list. Their game-specific ports still need to be created and validated before attaching native builds.

Thus, the launcher is ready to import any NES ROM and manage compatible per-game native builds, but “import any ROM and immediately play” is not yet implemented. A ROM importer cannot provide game-specific recompilation/runner support by itself. This project currently targets NES only; SNES support is future work.

## Run behavior

- Configure a goal from 1 to 100 screens; 30 is the default.
- Configure a global pool of 1–9 hearts; 3 is the default.
- Enter a seed to reproduce the same game order later. Tougher difficulty ratings are favored later in the run.
- The topmost native roulette panel tracks progress and lives. **Screen Clear** advances; **Lose a Heart** consumes a shared heart and retries that screen. Reaching zero hearts ends the run.
- Completion/death detection is not automatic yet. Players confirm screen clears and heart losses in the overlay; game-specific hooks can be integrated in future title ports.
- The launcher remembers imported ROM paths, native executable paths, titles, difficulty ratings, and settings in Qt's per-user settings/app-data locations.

## Development tests

The game-ordering logic is standard C++17 and has a small native test executable:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```
