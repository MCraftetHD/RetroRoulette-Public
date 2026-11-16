# Retro Roulette on Windows 10/11

This guide covers both the least-effort way to run an already-packaged copy and the full one-time setup for building Retro Roulette from source. It also explains the one important limitation: native game runners are built on the player's PC, so a portable launcher alone does not remove the build-tool requirement.

## Choose your path

| Situation | What you need |
| --- | --- |
| You have the Linux-built MinGW ZIP | Extract the whole ZIP folder and run its top-level `retro-roulette.exe`. Qt does not need to be installed separately. |
| Someone has already given you an MSVC `dist/bin` folder | Windows 10/11 x64; unzip it and run `retro-roulette.exe`. Qt does not need to be installed separately. |
| You need to compile the launcher yourself | Visual Studio 2022 C++ tools, Qt 6 MSVC x64, Git, CMake, and Python 3.11+. Follow the setup below. |
| You want to build a game's native runner | Install CMake and Visual Studio 2022 C++ tools; SNES builds additionally require Python 3.11+, Git for Windows/Git Bash, and Rust/Cargo. Run Retro Roulette from Developer PowerShell so the compiler is available. A native runner is compiled locally from a legally obtained ROM. |

The portable launcher runs without a Qt installation, but **Build Native** is a separate, optional developer build that compiles a game runner from a ROM stored on the user's PC. That feature requires the tools listed above; installing only the launcher does not install a C++ toolchain. There is currently no conventional Windows installer in this repository. The `dist/bin` path below is how an MSVC developer creates a portable launcher folder; it contains neither ROMs nor prebuilt game runners.

## 1. One-time Windows prerequisites

Use **64-bit Windows 10 or 11** and install:

1. **Visual Studio 2022** or **Build Tools for Visual Studio 2022**. In Visual Studio Installer, select **Desktop development with C++** and include the Windows 10/11 SDK and MSVC x64/x86 build tools.
2. **Qt 6, MSVC 2022 64-bit**. Install the `Core`, `Gui`, `Widgets`, `Network`, `Multimedia`, and `WebSockets` modules. The compiler and Qt kit must match: do not pair an MSVC build with MinGW Qt.
3. **Git**, **CMake 3.21 or newer**, and **Python 3.11 or newer**.

The Qt Online Installer may offer several kits. Choose the `msvc2022_64` kit, not a MinGW kit. You do not need to install a separate SDL2 SDK for this repository: its initialized NESRecomp checkout supplies the Windows SDL2 files used by the game build.

## 2. Get the source, including the game-build tools

Open **Developer PowerShell for VS 2022** from the Start menu (not a regular PowerShell window). Clone with submodules so the native-game compiler and runner dependencies are present:

```powershell
git clone --recurse-submodules https://github.com/MCraftetHD/retro-roulette.git
cd retro-roulette
```

If you already cloned without `--recurse-submodules`, run:

```powershell
git submodule update --init --recursive
```

Set `$qtRoot` to the installed Qt MSVC kit directory. Change the version below to the one you installed:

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

The initial configure/build is a one-time launcher setup. Keep the source checkout and initialized submodules: the launcher uses them when you choose **Build Native**.

## 4. Import and build your games

1. Obtain only ROM files you are legally allowed to use. The launcher accepts exact catalogued dumps only; renaming a different revision will not work.
2. In Retro Roulette, choose **Add ROMs** and select the files. A successful import shows the catalogued game title.
3. Use **DECOMPILE ONLY** to generate C source, or enable native builds in General Settings and choose **BUILD NATIVE** from a game's menu. The first native build configures NESRecomp, builds its host recompiler, translates the ROM, and compiles a native runner. Allow several minutes per game and keep CMake, Python, and the MSVC toolchain installed.
4. When every game you want is built, select the checkboxes, adjust weights/settings if desired, and choose **SPIN UP A RUN**.

ROM images, custom sound files, settings, and generated native builds are stored in per-user application data, not beside the source or launcher. The launcher does not put ROMs or bundled sounds into the deployable package. Use **CUSTOM SOUNDBOARD** in the launcher to import separate audio for level clears, lost lives, and winning a run; supported formats depend on the Qt Multimedia codecs and Windows audio backend available.

## 5. Make a portable launcher folder (optional)

If you are building the launcher from source and want to copy its Qt runtime files into a folder, run:

```powershell
cmake --install build --config Release --prefix dist
& "$qtRoot/bin/windeployqt.exe" --release --compiler-runtime `
  'dist/bin/retro-roulette.exe'
```

Copy the entire `dist` folder (including both `bin` and `share`) to another Windows PC; launch `dist/bin/retro-roulette.exe`. Qt does not need to be installed separately there. This does **not** include ROMs or game executables. To build a game runner on that PC, it still needs CMake, Python 3.11+, the MSVC C++ tools, and the initialized NESRecomp source included under `dist/share`. Do not distribute copyrighted ROMs or prebuilt game content without the necessary rights.

## Blind seed files

A `.rrseed` file lets another player use the same seed, eligible game pool/order, weights, run length, hearts, and ramp. It contains ROM fingerprints, not ROM data. The recipient must independently import the exact same supported ROMs and build current native runners before opening the file. For detailed sender/recipient instructions and troubleshooting, see [Blind Seed Sharing Guide](BLIND_SEED_GUIDE.md).

## Troubleshooting

- **`cl.exe` not found:** close the terminal and reopen **Developer PowerShell for VS 2022**; a regular PowerShell does not set the compiler environment.
- **Qt6 not found:** verify that `$qtRoot` names the `msvc2022_64` kit and pass `-DQt6_DIR="$qtRoot/lib/cmake/Qt6"` during configure.
- **CMake, Python, or compiler not found during Build Native:** start Retro Roulette from a terminal/environment where those tools are on `PATH`, install the missing tool, then retry **BUILD NATIVE**.
- **SDL2/headless warning:** the game runner needs the Windows SDL2 files provided by the initialized NESRecomp submodule. Re-run `git submodule update --init --recursive` from the repository root.
- **ROM rejected:** only the exact size and SHA-1 revisions in the [supported ROM table](../README.md#supported-rom-catalog-and-reference-ratings) are accepted. The app cannot accept a renamed, modified, or alternate-region dump.
- **Blind seed says a game is missing:** import its exact ROM. If the ROM is present but a build is missing or stale, choose **BUILD NATIVE** for that game and open the seed again.
- **First game build takes a long time:** that is expected; NESRecomp compiles its host tools and translates each ROM on the first build. Subsequent builds reuse the per-user build directory.
