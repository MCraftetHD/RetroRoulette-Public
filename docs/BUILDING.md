# Building Retro Roulette

This guide covers source builds for Linux and Windows, Linux-to-Windows cross-builds, packaging, and development tests. Public releases must not distribute the local dumps kept under `roms/` (see [roms/README.md](../roms/README.md)); that directory is git-ignored and never part of a build.

## Fast path: build on your current OS

Requirements: Git with submodule support, CMake 3.21+, a C++17 toolchain, Qt 6.2+ (`Core`, `Gui`, `Widgets`, `Network`, `Multimedia`, `WebSockets`, `Concurrent`), and Python 3.11+ for native game runners. Initialize the NESRecomp submodule and run the all-in-one builder:

```sh
git clone --recurse-submodules https://github.com/MCraftetHD/retro-roulette.git
cd retro-roulette
python3 scripts/build.py --target native
```

For an existing checkout, run `git submodule update --init --recursive` first (or pass `--init-submodules` to `scripts/build.py`). Both NESRecomp and SNESRecomp are required for launcher builds and packaging, so a missing submodule stops configuration instead of silently omitting a console's native-build support. The launcher and core tests are built; tests run automatically. On Windows, run `powershell -NoProfile -ExecutionPolicy Bypass -File scripts\windows-setup.ps1` for a zero-input first-time install of all tools (including Qt 6) and build, or run `scripts/build.py` directly from any PowerShell or Command Prompt once tools are installed (it automatically loads `VsDevCmd.bat`, detects Qt 6, builds, runs tests, and stages a runnable `dist/` folder with `windeployqt`). See the [Windows Guide](WINDOWS_GUIDE.md) for details.

### Linux prerequisites by distribution

Install the native desktop dependencies before building. Package names can vary by release and repository configuration.

| Distribution | Packages |
| --- | --- |
| Ubuntu / Debian | `sudo apt install build-essential cmake ninja-build git python3 qt6-base-dev qtmultimedia6-dev libqt6websockets6-dev libsdl2-dev` |
| Fedora | `sudo dnf install gcc-c++ cmake ninja-build git python3 qt6-qtbase-devel qt6-qtmultimedia-devel qt6-qtwebsockets-devel SDL2-devel` |
| Arch / CachyOS | `sudo pacman -S --needed base-devel cmake ninja git python qt6-base qt6-multimedia sdl2` |
| openSUSE | `sudo zypper install gcc-c++ cmake ninja git python311 qt6-base-devel qt6-multimedia-devel libSDL2-devel` |

The builder also supports `--install-deps` on Debian/Ubuntu, Fedora/RHEL-family, Arch-family, and openSUSE hosts. It uses the detected package manager and asks for `sudo`; inspect the package list first if you prefer to install dependencies yourself:

```sh
python3 scripts/build.py --target native --install-deps
```

## Linux and Windows builds

`scripts/build.py` is the common entry point. It builds for the host by default, or can build both native Linux and Windows x64 from a Linux host:

```sh
# Linux native build (default target)
python3 scripts/build.py

# Linux native build plus Windows x64 cross-build (uses ~/vcpkg if already bootstrapped)
python3 scripts/build.py --target all

# Windows x64 only: native MSVC build on Windows;
# MinGW cross-build on Linux
python3 scripts/build.py --target windows
```

On Windows, `--target all` means the native Windows build; cross-compiling Linux binaries requires a Linux host. Build output goes under `build-all/` by default; override it with `--build-root PATH`. On Windows, `scripts/build.py` automatically loads Visual Studio's MSVC x64 environment and discovers Qt 6 under `C:\Qt\6.*` (override with `--qt-root` or `CMAKE_PREFIX_PATH`), then stages a portable `dist/` folder via `windeployqt`:

```powershell
# Regular PowerShell or Command Prompt (auto-detects VS 2022 + Qt 6 MSVC kit)
py -3 scripts/build.py --init-submodules

# Optional: specify Qt root and produce a portable Windows ZIP
py -3 scripts/build.py --qt-root 'C:/Qt/6.8.3/msvc2022_64' --package-dir release
```

For native Windows builds, install Visual Studio 2022 or Build Tools with **Desktop development with C++**, the Windows SDK, Git, CMake 3.21+, Python 3.11+, and Qt 6 MSVC 2022 x64 with the `Core`, `Gui`, `Widgets`, `Network`, `Multimedia`, `WebSockets`, and `Concurrent` modules. The runnable deployed launcher is under `build-all/windows-native/dist/bin/retro-roulette.exe` (and raw build output under `build-all/windows-native/`). Pass `--no-deploy` to skip `windeployqt` staging. See the [Windows Guide](WINDOWS_GUIDE.md) for manual CMake steps, compiling native game runners, and troubleshooting. Do not mix MSVC with a MinGW Qt kit.

## Linux-to-Windows cross-build

The MinGW cross-build uses vcpkg's community `x64-mingw-dynamic` triplet. The common builder can install Linux host tools and the MinGW compiler for supported distributions, then clone and bootstrap vcpkg. Review the package list if you prefer to install prerequisites manually.

| Distribution | Cross-build packages |
| --- | --- |
| Ubuntu / Debian | `sudo apt install build-essential cmake ninja-build git curl zip unzip pkg-config mingw-w64 nasm autoconf autoconf-archive automake libtool` |
| Fedora | `sudo dnf install gcc-c++ cmake ninja-build git curl zip unzip pkgconf-pkg-config mingw64-gcc-c++ nasm autoconf autoconf-archive automake libtool` |
| Arch / CachyOS | `sudo pacman -S --needed base-devel cmake ninja git curl zip unzip pkgconf mingw-w64-gcc nasm autoconf autoconf-archive automake libtool` |
| openSUSE | `sudo zypper install gcc-c++ cmake ninja git curl zip unzip pkg-config mingw64-cross-gcc-c++ nasm autoconf autoconf-archive automake libtool` |

The autotools (`autoconf`, `autoconf-archive`, `automake`, and `libtool`) are needed by vcpkg to build host-side Qt tools such as `gperf`. Qt Multimedia's FFmpeg dependency also needs `nasm` for the MinGW target. If either set is missing, vcpkg stops before building Qt. The cross-build uses vcpkg's community `x64-linux-dynamic` host triplet as well as the `x64-mingw-dynamic` target triplet: Qt Declarative only adds the `qmltime` tool when Qt is built with shared libraries, so the default static `x64-linux` host triplet does not provide a required host tool. It requests only the required `qtbase` features and disables defaults so the Windows-only `windeployqt` feature is not propagated to Linux host dependencies; after linking, the build script stages the required `share/retro-roulette` support tree beside the build output and a deployment helper copies the Windows Qt runtime DLLs and plugins next to the executable. This makes the build-tree executable usable for both launching the GUI and starting native game builds.

One command installs supported Linux prerequisites, bootstraps `~/vcpkg`, builds Linux and Windows x64, then creates a ZIP for each launcher:

```sh
python3 scripts/build.py --target all --install-deps --bootstrap-vcpkg \
  --package-dir release
```

This writes `RetroRoulette-linux-x64.zip` and `RetroRoulette-windows-x64.zip` into `release/`. The Windows ZIP bundles its Qt/MinGW runtime; the Linux ZIP contains the installed launcher and build support, but uses Qt runtime libraries supplied by the host distribution. Use `--package-linux ZIP` or `--package-windows ZIP` to choose one archive or a custom filename.

When targeting Windows from Linux, the common builder automatically uses an existing `~/vcpkg` checkout. For a checkout elsewhere, set `VCPKG_ROOT` or pass `--vcpkg-root PATH`, for example `VCPKG_ROOT="$HOME/vcpkg" python3 scripts/build.py --target all`. If vcpkg is not installed yet, add `--bootstrap-vcpkg` (which clones and bootstraps it under `~/vcpkg`). For a Windows cross-build alone, run `bash scripts/build-windows-mingw.sh`. The script defaults to `~/vcpkg` and `build-win64/`; override those with `VCPKG_ROOT` and `MINGW_BUILD_DIR`, or pass a build directory as its first argument. It checks the MinGW compiler, community triplet, and host-side autotools before invoking vcpkg. Its CMake configure explicitly selects the MinGW C++ compiler for the application and chain-loads vcpkg's MinGW toolchain for cross-build configuration, rather than allowing CMake to fall back to the Linux host compiler. `scripts/package-windows-mingw.sh <build-dir> <vcpkg-root> <output-zip>` can package an existing cross-build. The shared deployment helper collects Qt/vcpkg DLLs, Qt plugins, and MinGW runtime DLLs from the compiler lookup, `/usr/<compiler-target>/bin`, or `MINGW_RUNTIME_DIR`; it is also run automatically after `scripts/build-windows-mingw.sh`. The ZIP has `retro-roulette.exe` and its runtime DLLs/plugins at the archive root, plus the `share/` build support; extract the whole folder before launching. It contains no ROMs. MinGW builds are not MSVC builds; native game runners on Windows require the MSVC tools described in the [Windows Guide](WINDOWS_GUIDE.md).

## Development tests

The deterministic run planner and fixed-rating catalog have a small C++ test target:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```
