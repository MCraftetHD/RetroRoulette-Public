# Retro Roulette on Windows 10/11

This guide covers both the least-effort way to run an already-packaged copy and the full one-time setup for building Retro Roulette from source. It also explains the one important limitation: native game runners are built on the player's PC, so a portable launcher alone does not remove the build-tool requirement.

## Choose your path

| Situation | What you want |
| --- | --- |
| Fresh Windows PC, build & install everything automatically | Open PowerShell and run `[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; irm https://raw.githubusercontent.com/MCraftetHD/retro-roulette/main/scripts/windows-setup.ps1 \| iex`. |
| Already cloned the repo or extracted a source ZIP | Open PowerShell in that folder and run `powershell -NoProfile -ExecutionPolicy Bypass -File scripts\windows-setup.ps1` (builds in-place and skips already-installed tools). |
| Using a prebuilt Windows ZIP (`RetroRoulette-windows-x64.zip`) | Extract the whole ZIP folder and run `retro-roulette.exe`. Click **BUILD NATIVE** to auto-install game-build tools on demand, or run `scripts\windows-setup.ps1 -RuntimeOnly` upfront. |
| Tools + Qt 6 already installed | Run `py -3 scripts/build.py --target native --init-submodules` from any PowerShell or Command Prompt. |

## Automatic first-time install (recommended)

`scripts/windows-setup.ps1` installs every required dependency unattended (no Qt account or manual installer clicking; Windows may show a standard UAC prompt for Visual Studio Build Tools):

- **Git for Windows** (Git + Git Bash) via `winget`
- **CMake 3.21+** via `winget`
- **Python 3.11+** via `winget`
- **Visual Studio 2022 Build Tools** (**Desktop development with C++** + Windows SDK) via `winget` / `vs_installer.exe`
- **Rustup + stable toolchain** via `winget` (for SNES native builds)
- **Qt 6.8.3 MSVC 2022 64-bit** (`Core`, `Gui`, `Widgets`, `Network`, `Multimedia`, `WebSockets`, `Concurrent`) via `aqtinstall` (skipped if a compatible Qt 6 MSVC kit is already installed)

Run from anywhere (clones into `%USERPROFILE%\retro-roulette`, initializes submodules, builds, and deploys):

```powershell
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; irm https://raw.githubusercontent.com/MCraftetHD/retro-roulette/main/scripts/windows-setup.ps1 | iex
```

Or from inside an existing clone or extracted source ZIP folder (builds in-place without re-cloning, and skips any tools already installed):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\windows-setup.ps1
```

Useful switches for `scripts\windows-setup.ps1`:
- `-Launch` — launch `retro-roulette.exe` automatically when the build finishes.
- `-RuntimeOnly` — install only the NES/SNES native-game build tools (no Qt 6 SDK or launcher build; ideal for prebuilt ZIP users).
- `-ToolsOnly` — install all prerequisites including Qt 6 without cloning/building.
- `-SkipBuild` — install prerequisites and initialize submodules, skip compiling.
- `-InstallDir PATH` — choose a custom clone directory when running via `irm ... | iex`.

The deployed executable is staged at `build-all\windows-native\dist\bin\retro-roulette.exe`.

## One-click native game builds

When you click **BUILD NATIVE** or **BUILD ALL NATIVE** in the launcher:
- **If the compiler and tools are already installed**, Retro Roulette loads the Visual Studio x64 environment silently and compiles directly inside the launcher window—no PowerShell popup or duplicate launcher window.
- **If a required tool is missing**, Retro Roulette opens a separate PowerShell console to install missing build tools via Windows Package Manager (`winget`)—CMake and Visual Studio C++ Build Tools for NES, plus Python 3.11+, Git for Windows/Git Bash, and Rust for SNES—then runs the build and refreshes your library.

The first install downloads the Visual Studio C++ workload and can take several minutes, using multiple gigabytes of disk space. Windows may show a UAC approval prompt for that installer. Keep the PowerShell window open if it appears; it closes automatically after success and pauses on errors. The script uses `winget`; if it is missing, install/update **App Installer** from [aka.ms/getwinget](https://aka.ms/getwinget), then retry. Existing suitable tools are reused and not reinstalled.

## 1. Manual Windows prerequisites (if not using `windows-setup.ps1`)

Use **64-bit Windows 10 or 11** and install:

1. **Visual Studio 2022** or **Build Tools for Visual Studio 2022**. In Visual Studio Installer, select **Desktop development with C++** and include the Windows 10/11 SDK and MSVC x64/x86 build tools.
2. **Qt 6, MSVC 2022 64-bit**. Install the `Core`, `Gui`, `Widgets`, `Network`, `Multimedia`, `WebSockets`, and `Concurrent` modules. The compiler and Qt kit must match: do not pair an MSVC build with MinGW Qt.
3. **Git**, **CMake 3.21 or newer**, and **Python 3.11 or newer**. SNES builds also need Git Bash and Rust/Cargo; install Rust with [Rustup](https://rustup.rs/).

The Qt Online Installer may offer several kits. Choose the `msvc2022_64` kit, not a MinGW kit. You do not need to install a separate SDL2 SDK for this repository: the initialized NESRecomp and SNESRecomp checkouts provide the game-build sources and SDL support.

## 2. Get and build the source (fast path)

From **any** PowerShell or Command Prompt (Developer PowerShell is no longer required):

```powershell
git clone --recurse-submodules https://github.com/MCraftetHD/retro-roulette.git
cd retro-roulette
py -3 scripts/build.py --target native
```

If you already cloned without `--recurse-submodules`, pass `--init-submodules` (or run `git submodule update --init --recursive`). `scripts/build.py` automatically loads Visual Studio's x64 build environment (`VsDevCmd.bat`), locates your Qt 6 MSVC kit under `C:\Qt\6.*` (override with `--qt-root` or `CMAKE_PREFIX_PATH`), configures, compiles, runs `ctest`, and stages a runnable portable build with `windeployqt` at `build-all\windows-native\dist\bin\retro-roulette.exe`. Add `--package-dir release` to also generate `RetroRoulette-windows-x64.zip`.

### Manual CMake steps (optional)

If you prefer running CMake manually from **Developer PowerShell for VS 2022**:

```powershell
$qtRoot = 'C:/Qt/6.8.3/msvc2022_64'
$env:CMAKE_PREFIX_PATH = $qtRoot
```

Quick checks before configuring:

```powershell
where.exe cl
cmake --version
python --version
Test-Path "$qtRoot/lib/cmake/Qt6/Qt6Config.cmake"
```

`where.exe cl` should find the Visual Studio compiler, and the last command should print `True`. If it prints `False`, confirm the Qt installation path and that you installed the MSVC 2022 64-bit kit.

## 3. Build and start the launcher

From the repository root in the same Developer PowerShell:

```powershell
cmake -S . -B build -G 'Visual Studio 17 2022' -A x64 `
  -DCMAKE_PREFIX_PATH="$qtRoot"
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
.\build\Release\retro-roulette.exe
```

If CMake cannot find Qt, configure with its package directory explicitly, then build and test as above:

```powershell
cmake -S . -B build -G 'Visual Studio 17 2022' -A x64 `
  -DQt6_DIR="$qtRoot/lib/cmake/Qt6"
```

The initial configure/build is a one-time launcher setup. Keep the source checkout and initialize both submodules with `git submodule update --init --recursive` so the launcher has both console build systems available.

## 4. Import and build your games

1. Obtain only ROM files you are legally allowed to use. The launcher accepts exact catalogued dumps only; renaming a different revision will not work.
2. In Retro Roulette, choose **Add ROMs** and select the files. A successful import shows the catalogued game title.
3. Use **DECOMPILE ONLY** to generate C source, or choose **BUILD NATIVE** beside a game's row. The first native build prepares the relevant recompilation tools, translates the ROM, and compiles a native runner. Allow several minutes per game and keep CMake, Python, and the MSVC toolchain installed.
4. When every game you want is built, select the checkboxes, adjust weights/settings if desired, and choose **SPIN UP A RUN**.

ROM images, custom sound files, settings, and generated native builds are stored in per-user application data, not beside the source or launcher. The launcher does not put ROMs or bundled sounds into the deployable package. Use **CUSTOM SOUNDBOARD** in the launcher to import separate audio for level clears, lost lives, and winning a run; supported formats depend on the Qt Multimedia codecs and Windows audio backend available.

## 5. Make a portable launcher folder (optional)

If you are building the launcher from source and want to copy its Qt runtime files into a folder, run:

```powershell
cmake --install build --config Release --prefix dist
& "$qtRoot/bin/windeployqt.exe" --release --compiler-runtime `
  'dist/bin/retro-roulette.exe'
```

Copy the entire `dist` folder (including both `bin` and `share`) to another Windows PC; launch `dist/bin/retro-roulette.exe`. Qt does not need to be installed separately there. This does **not** include ROMs or game executables. To build a game runner on that PC, it still needs CMake, Python 3.11+, the MSVC C++ tools, and the included NESRecomp/SNESRecomp sources. SNES builds also require Git for Windows and Rust/Cargo. Do not distribute copyrighted ROMs or prebuilt game content without the necessary rights.

## Windows diagnostic logs

The Windows launcher records Qt messages, launcher events, and native build/game process output automatically. In **Settings → Library & Advanced**, choose **OPEN LOG FOLDER** to open the per-user app-data directory (usually `%LOCALAPPDATA%\RetroRoulette\RetroRoulette`).

Each launch writes its own file, named for the moment it started: `retro-roulette-YYYYMMDD-HHMMSS.log`. Restarting the launcher therefore never mixes two runs, and the file you send is exactly the run you reproduced — the newest file in the folder is the current session, because it starts with the year and sorts last. The ten most recent sessions are kept and older ones are deleted at startup; set `RR_LOG_KEEP` to another count (1–200), or `RR_LOG_DIR` to write them somewhere else, if you need a different policy. A log begins with the launcher version, the Qt version and the session start time.

Send the session log and, for a native-build problem, `windows-native-build.log`; the latter is the PowerShell setup transcript. A launcher from before this change wrote a single appended file, `retro-roulette.log` (with an older `.1` beside it); those age out with the rest. You can also add `--verbose` when launching from a terminal to mirror output to that console.

## Blind seed files

A `.rrseed` file lets another player use the same seed, eligible game pool/order, weights, run length, hearts, and ramp. It contains ROM fingerprints, not ROM data. The recipient must independently import the exact same supported ROMs and build current native runners before opening the file. For detailed sender/recipient instructions and troubleshooting, see [Blind Seed Sharing Guide](BLIND_SEED_GUIDE.md).

## Troubleshooting

- **`cl.exe` not found:** use `py -3 scripts/build.py --target native` (which loads `VsDevCmd.bat` automatically), or if running `cmake` manually, open **Developer PowerShell for VS 2022**. Verify the **Desktop development with C++** workload is installed in Visual Studio Installer.
- **Qt6 not found:** verify that `$qtRoot` names the `msvc2022_64` kit and pass `-DQt6_DIR="$qtRoot/lib/cmake/Qt6"` during configure.
- **Native-build setup stopped because a tool is missing:** install/update Windows **App Installer** so `winget` is available, approve the Visual Studio UAC prompt, then click **BUILD NATIVE** again. The PowerShell window lists official download links if an automatic install fails.
- **SDL2/headless warning:** the game runner needs the Windows SDL2 files provided by the initialized NESRecomp submodule. Re-run `git submodule update --init --recursive` from the repository root.
- **ROM rejected:** only the exact size and SHA-1 revisions in the [supported ROM fingerprint reference](ROM_CATALOG.md) are accepted. The app cannot accept a renamed, modified, or alternate-region dump.
- **Blind seed says a game is missing:** import its exact ROM. If the ROM is present but a build is missing or stale, choose **BUILD NATIVE** for that game and open the seed again.
- **First game build takes a long time:** that is expected; NESRecomp compiles its host tools and translates each ROM on the first build. Subsequent builds reuse the per-user build directory.
