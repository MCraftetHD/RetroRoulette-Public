# Credits and third-party licenses

Retro Roulette is a small host application built on an unusually large stack of other people’s work. This page credits the projects that are directly used, linked, vendored, or required to build the program, and points to the authoritative notice files for transitive dependencies.

**This is an attribution inventory, not legal advice.** The engines and libraries keep their own licenses. A binary or source release that combines them must satisfy those terms. Retro Roulette’s own source currently has no root `LICENSE` file; see [License status](#license-status).

---

## The project

- **Retro Roulette** — launcher, run engine, library UI, Twitch integration, documentation. Copyright the Retro Roulette contributors.
- **Maintainer:** MCraftetHD and contributors.
- **Repository:** <https://github.com/MCraftetHD/retro-roulette>

---

## Recompilation engines and console hosts

These are the projects that turn game code into native runners. Each is a Git submodule under `third_party/` and each keeps its own license.

| Project | Role in Retro Roulette | License | Upstream |
| --- | --- | --- | --- |
| **NESRecomp** | NES → C recompiler and native cycle host; the base for NES roulette stage injection, checkpoints, rewind, savestates, and most game-specific automation. | **PolyForm Noncommercial 1.0.0**, plus NESRecomp’s additional permissions for free distribution supported by donations/advertising | <https://github.com/mstan/nesrecomp> |
| **SNESRecomp** | SNES → C recompiler and native SNES host; base for all SNES builds and the title-specific stage/completion work. | **PolyForm Noncommercial 1.0.0** | <https://github.com/RetroPortingToolKit/snesrecomp> |
| **SegaGenesisRecomp** | Genesis/Mega Drive recompiler framework and shared runner components. | **PolyForm Noncommercial 1.0.0** | <https://github.com/mstan/segagenesisrecomp> |
| **SonicTheHedgehogRecomp** | Sonic 1 native game repository. | **PolyForm Noncommercial 1.0.0** | <https://github.com/mstan/SonicTheHedgehogRecomp> |
| **SonicTheHedgehog2Recomp** | Sonic 2 / Knuckles in Sonic 2 native game repository. | **PolyForm Noncommercial 1.0.0** | <https://github.com/mstan/SonicTheHedgehog2Recomp> |
| **sonic3andknucklesrecomp** | Sonic 3, Sonic & Knuckles, and Sonic 3 & Knuckles native game repository. | **PolyForm Noncommercial 1.0.0** | <https://github.com/mstan/sonic3andknucklesrecomp> |
| **gbcllr** | Game Boy recompilation host and per-cartridge build pipeline. | **MIT** | <https://github.com/mstan/gbcllr> |

### NESRecomp additional permissions

NESRecomp’s `PERMISSIONS.md` grants additional permissions beyond PolyForm Noncommercial 1.0.0: use, modification, and distribution are permitted purposes when supported by voluntary donations/tips/sponsorships or advertising, provided the software and games remain available without payment. Selling copies, paid access, paid early access, and paid content are **not** covered by that grant. The statement must travel with distributions that rely on it. Read the full text in `third_party/nesrecomp/PERMISSIONS.md`.

### SNESRecomp retained third-party material

SNESRecomp’s `THIRD_PARTY_ATTRIBUTION.md` is the authoritative notice for its runner. It includes:

| Component | Role | License | Upstream |
| --- | --- | --- | --- |
| **snesrev/zelda3** and **snesrev/smw** | C SNES hardware core, PPU/widescreen model, utilities, SHA-256 helper, function-boundary and input-layout conventions used by the runner. | MIT | <https://github.com/snesrev/zelda3>, <https://github.com/snesrev/smw> |
| **xander-haj/Z3R** | Widescreen and quality-of-life concepts referenced for A Link to the Past. | MIT | <https://github.com/xander-haj/Z3R> |
| **LakeSnes** | 65816 CPU core lineage used by the SNES runner. | MIT | <https://github.com/elzo-d/LakeSnes> |
| **ares** | Cx4 (Mega Man X2/X3), DSP-1, and SA-1 coprocessor cores. | ISC | <https://github.com/ares-emulator/ares> |
| **libretro / RetroArch** | `libretro.h` used by the developer-only `snesref` frontend. | MIT | <https://github.com/libretro/RetroArch> |
| **IsoFrieze/SMWDisX** | Super Mario World symbol and RAM-map reference. No upstream code is vendored; the repository publishes no license, so only facts/symbol names are used. | No license published | <https://github.com/IsoFrieze/SMWDisX> |
| **DerrickGold/ar-recomp** | Independent Go port that demonstrated the native-analyzer speedup; no source incorporated. | — | <https://github.com/DerrickGold/ar-recomp> |
| **perplexes/snesrecomp** | Origin of the Rust decoder/CFG/ROM-mapping foundation later reduced to the native analysis boundary. | MIT (upstream crate declaration) | <https://github.com/perplexes/snesrecomp> |
| **PSXRecomp color LUT** | Present-time screen-color LUT adapted into `runner/src/snes/color_lut.{c,h}`. | PolyForm Noncommercial 1.0.0 for the C adaptation; color-science lineage MIT OR Apache-2.0 | <https://github.com/mstan/psxrecomp>, <https://github.com/JRickey/gba-recomp> |

The complete MIT/ISC texts and file-level provenance are in `third_party/snesrecomp/THIRD_PARTY_ATTRIBUTION.md`.

### SegaGenesisRecomp / Sonic runner third-party components

The Genesis framework’s `THIRD-PARTY-LICENSES.md` lists the components compiled into native Genesis releases:

| Component | Role | License | Upstream |
| --- | --- | --- | --- |
| **ymfm** | YM2612 FM synthesis. | BSD-3-Clause | <https://github.com/aaronsgiles/ymfm> |
| **superzazu/z80** | Z80 sound-CPU core. | MIT | <https://github.com/superzazu/z80> |
| **clowncommon** | Integer types and small C helpers. | ISC | <https://github.com/Clownacy/clowncommon> |
| **minicoro** | Game-fiber context switch on an engine-owned, snapshottable stack. | Unlicense OR MIT-0; embedded context-switch assembly derives from **LuaCoco** (MIT, Mike Pall) | <https://github.com/edubart/minicoro> |
| **SDL2** | Windowing, input, rendering, and audio delivery. | zlib | <https://libsdl.org> |
| **ares Mega-CD device algorithms** | Stamp graphics, CDC DMA, drive motor/TOC progression in the experimental Sega CD backend. | ISC | <https://github.com/ares-emulator/ares> |
| **tomlc99** | TOML parsing for game configuration. | MIT | <https://github.com/cktan/tomlc99> |
| **recomp-net** | Optional netplay transport and lobby support. | MIT | <https://github.com/TechnicallyComputers/recomp-net> |
| **xxHash v0.8.3** | Rollback-state section checksums (portable XXH64). | BSD-2-Clause | <https://github.com/Cyan4973/xxHash> |
| **ShadowVerifier / color-science core** | Opt-in verified audio/video enhancements. | MIT OR Apache-2.0 | <https://github.com/JRickey/gba-recomp> |
| **recomp-ui** | Shared launcher/settings UI used by game repositories: **Dear ImGui** (MIT), **stb_image/stb_truetype/stb_image_write** (public domain or MIT), **tinyfiledialogs** (zlib), **Lato** (SIL OFL 1.1). | Mixed permissive | <https://github.com/TechnicallyComputers/recomp-ui> |
| **PNG capture encoder** | Optional portable PNG capture. | MIT | <https://github.com/TechnicallyComputers/recomp-presentation-core> |

The complete texts are in `third_party/segagenesisrecomp/THIRD-PARTY-LICENSES.md` and the Sonic repositories’ copies.

### gbcllr and Game Boy runner

gbcllr’s `THIRD_PARTY.md` and `donors.lock.json` are authoritative. Direct components:

| Component | Role | License | Upstream |
| --- | --- | --- | --- |
| **SameBoy Core** | Game Boy CPU/PPU/APU core. | Expat (MIT-style) | <https://github.com/LIJI32/SameBoy> |
| **rbengine** | Offline rewind and engine-owned rollback snapshot ring. | MIT | vendored in gbcllr |
| **OpenSSL** (optional) | System SHA-256 service on Linux, or opt-in app-local Windows OpenSSL. No source vendored. | Apache-2.0 | <https://github.com/openssl/openssl> |
| **recomp-net** | Optional connected host: LAN input transport, capability/profile setup, rollback driver, confirmed-state protocol. | MIT | <https://github.com/TechnicallyComputers/recomp-net> |
| **recomp-ui** | Setup/settings/input launcher and runtime menu, bundled Dear ImGui, fonts, assets. | MIT (bundled components keep their own licenses) | <https://github.com/TechnicallyComputers/recomp-ui> |
| **Megaman Xtreme 2 adapter** | Authored `mmx2_adaptive.c` / `mmx2_map.h` adapted into per-machine C++ state. | MIT for the authored adapter portions | <https://github.com/mstan/MegamanXtreme2Recompiled> |

gbcllr also credits the maintained **gb-recompiled** fork, **SNESRecomp**, **PSXRecomp**, and **GBARecomp** as architectural references; their implementations are not claimed as ported. The full details, including SameBoy changes and donor pins, are in `third_party/gbcllr/THIRD_PARTY.md`.

### Shared engine and runner components

These appear through the recompilation engines rather than as launcher dependencies. Their authoritative notices travel with the engine submodules.

| Component | Role | Typical license | Upstream |
| --- | --- | --- | --- |
| **SDL2 / SDL3** | Windowing, input, audio, and OpenGL context in native runners (version depends on the engine). | zlib | <https://libsdl.org> |
| **OpenGL** | Rendering API used by native runners and the launcher’s GL effects. | Khronos/implementation licenses | <https://www.opengl.org/> |
| **glLoadGen** | OpenGL loader generator; its generated `gl_core` output is used by some engine renderers. | MIT (generated output unencumbered) | <https://github.com/Alfonse/glLoadGen> |
| **libjuice** | Optional ICE/STUN transport for recomp-net. | MPL-2.0 | <https://github.com/paullouisageneau/libjuice> |
| **Lua** | Scripting/automation support in engine-side tooling where enabled. | MIT | <https://www.lua.org/> |
| **zlib** | Compression used by engine assets and capture paths. | zlib | <https://zlib.net/> |

Exact versions, build flags, and file-level attribution are in `third_party/nesrecomp/`, `third_party/snesrecomp/`, `third_party/segagenesisrecomp/`, the Sonic repositories, and `third_party/gbcllr/`.

---

## Host application dependencies

Retro Roulette itself is C++17 and Qt 6.

| Component | Role | License | Upstream |
| --- | --- | --- | --- |
| **Qt 6** (`Core`, `Gui`, `Widgets`, `Network`, `Multimedia`, `WebSockets`, `Concurrent`) | Windows, widgets, event loop, networking, audio playback, WebSocket client, thread pool. | LGPLv3 / GPLv3 / commercial (Qt’s tri-license) | <https://www.qt.io/> |
| **CMake** | Build system (3.21+). | BSD-3-Clause | <https://cmake.org/> |
| **Ninja** | Recommended build backend. | Apache-2.0 | <https://ninja-build.org/> |
| **Python 3** | Native build helpers (`build_snes.py`, `build_genesis.py`, `build_gb.py`), ROM reports, packaging. | PSF License | <https://www.python.org/> |
| **Rust / Cargo** | SNES native analyzer and toolchain components. | MIT OR Apache-2.0 | <https://www.rust-lang.org/> |
| **MSVC / Windows SDK** | Windows C++ toolchain. | Microsoft license | <https://visualstudio.microsoft.com/> |
| **MinGW-w64 / GCC** | Alternative Windows cross/native toolchain. | GPL/LGPL with runtime exception | <https://www.mingw-w64.org/> |
| **Clang / LLVM** | Alternative compiler used by some engine builds. | Apache-2.0 with LLVM exception | <https://llvm.org/> |
| **vcpkg** | Optional dependency manager used by Windows setup. | MIT | <https://vcpkg.io/> |
| **windeployqt** | Stages Qt runtime DLLs for Windows packages. | Part of Qt | <https://doc.qt.io/qt-6/windeployqt.html> |
| **Git** | Source and submodule checkout. | GPLv2 | <https://git-scm.com/> |
| **GitHub** | Source hosting, releases, issue tracking. | GitHub Terms of Service | <https://github.com/> |

The exact Qt modules are declared in `CMakeLists.txt`: `Core Gui Widgets Network Multimedia WebSockets Concurrent`. `Concurrent` is part of Qt Base and is used for parallel ROM hashing/import; it is not an extra third-party package.

### Twitch and streaming

| Project | Role | Terms |
| --- | --- | --- |
| **Twitch** (Helix API, OAuth, EventSub) | Optional reward creation, OAuth, redemption events. | Twitch Developer Agreement and API terms |
| **OBS Studio** | Recommended consumer for the localhost Browser Source overlay. OBS is not bundled or required. | GPLv2 |

Twitch integration is optional and off until a Client ID is configured and the user connects. Tokens are kept in memory only.

### Documentation and test tooling

- **Qt Test** — `ctest` unit tests.
- **Markdown** — documentation format; no generator is required.
- **`ctest`** — test runner.

---

## Research, data, and community references

Game-specific RAM maps, stage tables, and completion detectors were researched from public community documentation. Facts and addresses are used; no copyrighted ROM data, scans, or ripped assets are included.

- **Data Crystal** — RAM maps and game data notes (<https://datacrystal.tcrf.net/>).
- **TASVideos** — game mechanics, categories, and stage research (<https://tasvideos.org/>).
- **redlinernotes / Super Mario Bros. disassembly** — SMB RAM and routine references.
- **meatfighter — Tetris** — Tetris scoring, level, and line-clear analysis (<https://meatfighter.com/nintendotetrisai/>).
- **SBDWolf — Wario’s Woods practice hack** — Wario’s Woods mechanics and practice references.
- **Yoshifanatic — Donkey Kong Country disassembly** — DKC level/stage data references.
- **dr-mario-disassembly** — Dr. Mario bottle/pill speed references.
- **vermiceli — Contra control flow** — Contra level/boss state references.
- **VGMPF (Video Game Music Preservation Foundation)** — music/audio reference material.
- **The Spriters Resource / community asset references** — only for identifying visual behavior; no ripped assets are shipped.
- **ROM hash databases and No-Intro-style naming** — revision identification; only hashes and metadata are stored.

If a source is missing from this list, it is an omission, not a claim of authorship. Open an issue with the project and file so it can be added.

---

## Assets

- **Lato** — SIL Open Font License 1.1, bundled through recomp-ui in engine builds. Retro Roulette’s own UI uses Qt’s platform font stack and does not ship Lato as an application asset.
- **Dear ImGui / stb / tinyfiledialogs** — used inside engine-supplied tooling and launchers, not in the Qt host window.
- **Icons and wordmark** — original Retro Roulette project assets unless a file states otherwise. No Nintendo, Sega, or other publisher artwork is claimed.

---

## License status

- **Retro Roulette’s own code:** no root `LICENSE` file yet. It is **not** MIT, GPL, or public domain by default. Add a license before publishing source or accepting contributions.
- **Recompilation engines:** PolyForm Noncommercial 1.0.0, with NESRecomp’s additional permissions described above. These are **not** OSI open-source licenses and restrict commercial use.
- **gbcllr:** MIT.
- **Qt:** LGPLv3/GPLv3/commercial. Dynamic linking and LGPL obligations apply to redistributed binaries.
- **Game code and ROMs:** never covered by any project license here. Generated C is a machine translation of the user’s ROM; it does not grant rights to the original game.
- **Third-party notices:** ship the relevant `LICENSE`, `THIRD_PARTY*`, and attribution files with any binary package. The engine notices are the authoritative texts.

---

## Special thanks

To Matthew Stanley and the NESRecomp/SNESRecomp/SegaGenesisRecomp/gbcllr contributors; the Sonic recompilation maintainers; snesrev, elzo-d, the ares team, the RetroArch/libretro team, Lior Halphon and SameBoy contributors; the recomp-ui, recomp-net, and TechnicallyComputers projects; the Qt project; and the ROM-hacking, TAS, and reverse-engineering communities whose public research makes per-title support possible.

If you believe a project is missing or a credit is wrong, please open an issue with the name, URL, and the file or behavior it applies to.
