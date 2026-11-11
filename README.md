# Retro Roulette

Retro Roulette is a **native Qt/C++ desktop launcher**, not a browser game. It builds for Linux and Windows and includes the source for [NESRecomp](https://github.com/mstan/nesrecomp) as a pinned Git submodule. It does **not** include any game ROMs.

Import a legally obtained NES ROM, choose **Build Native**, and Retro Roulette invokes NESRecomp's cycle-game CMake project to generate code and compile a native SDL game executable for the current OS. **Only exact ROMs in the built-in hash catalog are admitted**—filenames and mapper headers alone never qualify a game. Build products and imported ROMs stay in the user's application-data directory; no prebuilt game executable needs to be supplied.

NESRecomp is beta static-recompilation software. Catalog membership means the dump is recognized and offered to the build pipeline; it does not promise a complete, bug-free playthrough.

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

Install the C++ toolchain, CMake, Ninja, Python 3.11+, Qt 6 Widgets, and SDL2 development files:

```sh
sudo pacman -S --needed base-devel cmake ninja python qt6-base sdl2
```

Build the launcher and its tests:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/retro-roulette
```

The first **Build Native** request configures the upstream NESRecomp runner, builds its host recompiler, translates the selected ROM and compiles the native game. This can take a few minutes per game. Generated files and binaries live under Retro Roulette's per-user application data, not in the source checkout.

To install the app and the NESRecomp source needed by its build action:

```sh
cmake --install build --prefix "$HOME/.local"
```

The Linux app is a native ELF executable. Keep SDL2 and Qt 6 runtime libraries available on the system when launching it.

### Windows 10/11 (x64)

Install Visual Studio 2022 with **Desktop development with C++**, CMake, Ninja, Python 3.11+, Qt 6 for MSVC 2022 x64, and SDL2 development files (for example, install `sdl2:x64-windows` with vcpkg). Set `CMAKE_PREFIX_PATH` so both Qt and SDL2 CMake packages are discoverable by the launcher and its child native-game build:

```powershell
$env:CMAKE_PREFIX_PATH = "C:/Qt/6.8.3/msvc2022_64;C:/vcpkg/installed/x64-windows"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
.\build\retro-roulette.exe
```

Keep launching the app from a shell/environment that can see the SDL2 CMake package, so the per-game CMake build can find SDL2 too. The launcher is `build/retro-roulette.exe`. To stage an install folder with Qt runtime DLLs and the pinned NESRecomp source tree:

```powershell
cmake --install build --prefix dist
windeployqt dist/bin/retro-roulette.exe
```

The end user needs a working MSVC C++ build environment, CMake, Python, and SDL2 development package to build ROMs from the launcher. Public app packages contain the launcher and recompilation source, **not ROMs or compiled game binaries**. The NESRecomp source is under its upstream PolyForm Noncommercial license; review the upstream license and permissions before any commercial use.

## Add a game and build it

1. Obtain a ROM you are legally allowed to use and choose **Add ROMs**. The launcher checks file size plus the full SHA-1 against the built-in catalog. Unknown, modified, and unlisted revisions are rejected before being copied.
2. A verified match is assigned its catalog title and fixed 1–5-star normal-difficulty indicator. The player cannot edit this rating or the matched title.
3. Select **Build Native**. The launcher configures `third_party/nesrecomp/runner/cyc/project`, passes the verified local ROM as `NESRECOMP_ROM`, builds into a per-game app-data folder, and remembers the resulting native executable. The next build of that game is a rebuild.
4. After a successful build, select the game and spin up a roulette run. The game runs as a native process; the always-on-top Retro Roulette panel tracks the round and global hearts.

The first build requires CMake, Python 3.11+, a C/C++ compiler and SDL2 development files. If SDL2 is missing, NESRecomp can fall back to a headless build; Retro Roulette detects that and asks you to install SDL2 rather than treating it as a playable game. Unsupported mapper/board, malformed images, and other code-generation/build errors are shown in the build log.

## Supported ROM catalog and fixed difficulty

Only the exact cartridge dumps below are accepted. The launcher checks **both file size and full-file SHA-1**; a matching filename, title string, mapper, or approximate/modified image is not sufficient. SHA-1/size metadata is based on the [libretro No-Intro NES DAT](https://github.com/libretro/libretro-database/blob/master/dat/Nintendo%20-%20Nintendo%20Entertainment%20System.dat). No ROM bytes are included here or in the launcher package.

Difficulty is a fixed catalog indicator of a game's ordinary difficulty, not a per-run setting. It is set by the matched hash record and cannot be edited. The selected games' ratings are used to bias roulette order toward harder titles later.

| Supported game | Fixed difficulty | Accepted revisions |
| --- | --- | --- |
| Pac-Man | ★☆☆☆☆ | USA (Namco), Europe, Japan (English Rev 1) |
| Duck Hunt | ★☆☆☆☆ | World |
| Dr. Mario | ★★☆☆☆ | Europe, Japan/USA English, Japan/USA English Rev 1 |
| Yoshi | ★★☆☆☆ | USA, Japan (Yoshi no Tamago) |
| Yoshi’s Cookie | ★★☆☆☆ | USA, Europe |
| Super Mario Bros. | ★★☆☆☆ | World |
| Wario’s Woods | ★★★☆☆ | USA, Europe |
| The Legend of Zelda | ★★★☆☆ | USA, USA Rev 1, Europe |
| Gumshoe | ★★★☆☆ | USA/Europe |
| Metroid | ★★★★☆ | USA, Europe |
| Faxanadu | ★★★★☆ | USA, USA Rev 1, Europe |
| Mega Man 3 | ★★★★☆ | USA, Europe, Europe Rev 1 |
| Mother | ★★★★☆ | Japan |

The exact accepted SHA-1 values and byte sizes are listed here and in `src/rom_catalog.cpp`:

| Game / revision | Bytes | SHA-1 |
| --- | ---: | --- |
| Pac-Man — USA (Namco) | 24592 | `ef76cebddc57b7c96cfc95b55dcc712fd5934b2c` |
| Pac-Man — Europe | 24592 | `ec0402f21653ef0cbe91e5e67d76e84125712124` |
| Pac-Man — Japan (English Rev 1) | 24592 | `64959ec22c24f28c6bd77352e848d091fd983440` |
| Duck Hunt — World | 24592 | `f5b310e71129315192c28ef457da16d5fb1bc91e` |
| Dr. Mario — Europe | 65552 | `e87d760b1c3402011ec0263a890e55d1e063b592` |
| Dr. Mario — Japan/USA English | 65552 | `d51bf5cabd06ffac94d3b72e6d9bbc0f014ecc9c` |
| Dr. Mario — Japan/USA English Rev 1 | 65552 | `0f18c2a5760be0647339b0e3cab9183af86fdd8c` |
| Yoshi — USA | 163856 | `71cc02d4a005c6ad71f1fbf2b3ccd890d65056a3` |
| Yoshi — Japan (Yoshi no Tamago) | 163856 | `b359987ad511b7fd37c75afd9d7446b359234a39` |
| Yoshi’s Cookie — USA | 196624 | `b19b67e59dd6bab7977e24e0052de7b48ae214a4` |
| Yoshi’s Cookie — Europe | 196624 | `7b17dd55f534f87b977ebdc109c62bcfb1e70af3` |
| Super Mario Bros. — World | 40976 | `33d23c2f2cfa4c9efec87f7bc1321ce3ce6c89bd` |
| Wario’s Woods — USA | 524304 | `0d6bc457ca0da0210ff45f966dc8116e407e1336` |
| Wario’s Woods — Europe | 524304 | `a8bb6e01c1e996245652d183192a6131e4e1b840` |
| The Legend of Zelda — USA | 131088 | `799459548f9636dd263200da494f04058f5540e2` |
| The Legend of Zelda — USA Rev 1 | 131088 | `4671517d72d09799403f6c672cd2b395933e926e` |
| The Legend of Zelda — Europe | 131088 | `a91125826c13e9371d212fe1826a3bef40406d9b` |
| Gumshoe — USA/Europe | 163856 | `1bb98c1e8bc965394304e9556473b40d2459fccf` |
| Metroid — USA | 131088 | `2080059bea4563ffff7535e6c0a0f3bc2f34b194` |
| Metroid — Europe | 131088 | `7081920bb09a0a8f38067c367340a3f5e8932c64` |
| Faxanadu — USA | 262160 | `2e2b95db2be615cf588f0d758e0f7b1ccd81590a` |
| Faxanadu — USA Rev 1 | 262160 | `bfb085472127eecbe5d89cd8f35bfdda2b4153be` |
| Faxanadu — Europe | 262160 | `9c178d2247045f0569bb7a86ddd2600a55d25f12` |
| Mega Man 3 — USA | 393232 | `89bef00ad1c7beb94c072be644d715a233cb3a30` |
| Mega Man 3 — Europe | 393232 | `526ad2304f3d6cf43f1447ebdfdae99c102d0f27` |
| Mega Man 3 — Europe Rev 1 | 393232 | `bbf743dad0c81139d82a45d1a13fac1386542324` |
| Mother — Japan | 393232 | `abd9710251cc5c99152f87b0b4078a3a40fe2950` |

Uncatalogued ROMs are rejected—there is no generic 3★ fallback. Famicom Disk System games are not in this cartridge catalog because they require an additional BIOS. To add another game, add reviewed exact-size/SHA-1 records and a fixed difficulty to `src/rom_catalog.cpp`, then update this README.

## Roulette rules

- Default goal: **30 screens**; configurable from 1 to 100.
- Default shared life pool: **3 hearts**; configurable from 1 to 9.
- A player-entered seed reproduces the same game order. Games with higher fixed ratings are favored later in the run.
- **Screen Clear** advances to the next native game. **Lose a Heart** spends one global heart and retries the current screen; zero hearts ends the run.
- Generic game completion/death detection is not automatic yet. The player confirms the result in the native overlay. Per-title completion hooks can be added as the recompiler/runtime integration matures.
- The library is A–Z by default; click the **Game** or **Console** column header to sort by that field. The current build targets NES; other consoles are future work.
- ROMs, built executables, and settings are kept in per-user app-data directories.

## NESRecomp integration and compatibility

The app uses the pinned NESRecomp submodule's own `runner/cyc/project` CMake entry point rather than just running the standalone code generator. That entry point builds the host compiler, translates a user-selected ROM, links the generated code with the NES runtime, and produces a native game executable. See upstream [cycle backend project instructions](https://github.com/mstan/nesrecomp/blob/master/runner/cyc/PROJECTS.md), [mapper support](https://github.com/mstan/nesrecomp#mapper-support), and [license](https://github.com/mstan/nesrecomp/blob/master/LICENSE).

The launcher whitelist includes the cartridge titles represented by NESRecomp's public game projects, plus the three initial titles (Pac-Man, Yoshi’s Cookie, and Wario’s Woods). Every accepted revision is listed with its exact file size and SHA-1 above. The original ROM files were removed from this repository; users supply their own matching dumps. Recompiler compatibility still depends on mapper/board support and the particular image; a catalog match permits a build attempt but does not guarantee an error-free playthrough. The Famicom Disk System preview title is intentionally excluded because it requires a separate BIOS image.

## Development tests

The deterministic run planner and fixed-rating catalog have a small C++ test target:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```
