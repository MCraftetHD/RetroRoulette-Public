# Retro Roulette

**Retro Roulette** is a Qt 6 desktop launcher for randomized retro-game challenges. Import exact dumps of games you own, compile native runners locally, and play a seeded "roulette" course that moves from one game and stage to the next. It is a host application: the games run in native recompilation runners, not in an emulator bundled with this repository.

> **No ROMs are included, committed, or shipped.** The `roms/` folder is a local, git-ignored development layout. You must supply your own legally obtained dumps. See [ROMs are not part of this repository](#roms-are-not-part-of-this-repository).

---

## What the program does

| Area | What you get |
| --- | --- |
| **Seeded roulette** | A reproducible course of games and stages from a seed. Set the goal (1–100 levels), the shared heart pool (1–20), and a pacing ramp (Steady, Gentle, Fast, or No ramp). |
| **Weighted game pool** | Every installed title can be included or excluded and given a relative weight from 0% to 500%. Weights — not the reference stars — decide how often a game appears. |
| **Native runners** | Builds a native executable per supported dump with the pinned NESRecomp, SNESRecomp, SegaGenesisRecomp/Sonic recompilation, or gbcllr toolchain. Builds happen locally; no ROM is uploaded. |
| **Live run panel** | A separate always-available panel shows the seed, level counter, game and stage, run clock, progress, hearts, and controls. It supports compact mode, adjustable opacity, pause, fast-forward, restart, and console audio controls. |
| **Pause that actually pauses** | Pause freezes the running game through the runner’s control channel when one exists, and falls back to suspending the native process on consoles without that channel (including SNES and Game Boy). The run clock and audio stop with the game. |
| **Checkpoints and resume** | Manually cleared levels can save runner state plus run metadata, so **Resume Saved Level** restores the latest checkpoint. Rewind is an optional session unlock for NES, SNES and Genesis hosts; manual save states remain NES-only. |
| **Blind Seed sharing** | Export a `.rrseed` recipe containing the seed, settings, ordered eligible games, and weights — never ROM data. The recipient must own and build the same dumps; the run panel hides the itinerary until each level starts. |
| **Softcore Medals** | An alternative timed survival mode with per-game Bronze, Silver, and Gold medal targets instead of the Classic Hearts ramp. |
| **Practice and stage injection** | Start a single drawn stage in practice, or let supported titles jump directly to the seeded stage/level instead of the title screen. Per-title coverage is documented in the [technical reference](docs/TECHNICAL_REFERENCE.md) and [SNES status](docs/SNES_PORT_STATUS.md). |
| **Run history and stats** | Local history of finished runs, splits, personal bests, and per-game mastery. History never leaves the machine. |
| **Custom soundboard** | Import your own level-clear, lost-heart, and victory sounds. Nothing is bundled by default. |
| **Twitch integration** | Optional Channel Points and Bits rewards, EventSub redemptions, in-app alerts, and a localhost OBS Browser Source overlay. OAuth tokens are kept in memory only. |
| **Controller support** | SDL-compatible gamepads, per-console NES/SNES button remapping, optional background input while the run panel is focused, and hold-to-fast-forward on the right trigger. |
| **Build tooling** | Add files, scan a folder recursively, drag and drop, build one title, update outdated builds, build all missing titles, run a self-test, or file a game issue report. A compile queue shows progress and supports up to eight simultaneous builds. |
| **Diagnostics** | One log per launch (newest ten kept), optional `[performance]` timing lines, build logs, crash reports, and a self-test transcript. |

Retro Roulette deliberately **does not** emulate games, download ROMs, bypass copy protection, or provide copyrighted game data. It orchestrates native runners that you build from source on your own machine.

---

## Supported dumps

The catalog contains **52 exact dump revisions** across four consoles: **17 NES**, **25 SNES**, **4 Genesis**, and **6 Game Boy**. Recognition is by content hash (size + SHA-1, with CRC-32 for a few Genesis entries), not by filename, so renaming a file does not change whether it is accepted.

Stars are fixed **reference difficulty**, not roulette odds. Change the per-game **Weight** in the library to affect selection frequency. Exact sizes, hashes, and mapper/chip notes are in [Supported ROM fingerprints](docs/ROM_CATALOG.md).

### NES (17)

| Game | Dump revision | Stars |
| --- | --- | :---: |
| Pac-Man | Repository test ROM | ★☆☆☆☆ |
| Wario’s Woods | Repository test ROM | ★★★☆☆ |
| Yoshi’s Cookie | Repository test ROM | ★★☆☆☆ |
| Dr. Mario | Europe | ★★★★☆ |
| Super Mario Bros. | Europe (alternate 1) | ★★★☆☆ |
| Mario & Yoshi | Europe | ★★☆☆☆ |
| Mike Tyson’s Punch-Out!! | Europe (PRG 1) | ★★★★☆ |
| Zelda II: The Adventure of Link | Europe (PRG 2) | ★★★★★ |
| Kirby’s Adventure | USA (PRG 1) | ★★☆☆☆ |
| Mega Man | USA | ★★★★☆ |
| Mega Man 2 | USA | ★★★★☆ |
| Mega Man 3 | USA | ★★★★☆ |
| Mega Man 4 | USA | ★★★★☆ |
| Mega Man 5 | USA | ★★★★☆ |
| Mega Man 6 | USA | ★★★★☆ |
| Ninja Gaiden | USA (alternate 2) | ★★★★☆ |
| Tetris | USA | ★★☆☆☆ |

### SNES (25)

| Game | Dump revision | Stars |
| --- | --- | :---: |
| Donkey Kong Country | USA (Rev 2) | ★★★★☆ |
| Super Mario World | USA | ★★☆☆☆ |
| Super Mario World 2: Yoshi’s Island | USA (Rev 1) | ★★★☆☆ |
| Teenage Mutant Ninja Turtles IV: Turtles in Time | USA | ★★★☆☆ |
| Super Bomberman | USA | ★★★☆☆ |
| Super Bomberman 2 | USA | ★★★☆☆ |
| Super Bomberman 3 | Japan | ★★★☆☆ |
| Super Bomberman 4 | Japan | ★★★★☆ |
| Super Bomberman 5 | Japan | ★★★★☆ |
| Arkanoid: Doh It Again | USA | ★★★☆☆ |
| Bust-A-Move | USA | ★★☆☆☆ |
| Contra III: The Alien Wars | USA | ★★★★★ |
| Donkey Kong Country 2: Diddy’s Kong Quest | USA (En,Fr) (Rev 1) | ★★★★☆ |
| Donkey Kong Country 3: Dixie Kong’s Double Trouble! | USA (En,Fr) | ★★★★☆ |
| Mega Man 7 | USA | ★★★★☆ |
| Mega Man X | USA (Rev 1) | ★★★☆☆ |
| Mega Man X2 | USA | ★★★★☆ |
| Mega Man X3 | USA | ★★★★☆ |
| The Jungle Book | USA | ★★★★☆ |
| The Lion King | USA | ★★★★☆ |
| Kirby Super Star | USA | ★★★☆☆ |
| Kirby’s Dream Course | USA | ★★★☆☆ |
| Super Castlevania IV | USA | ★★★★☆ |
| Super Ghouls ’N Ghosts | USA | ★★★★★ |
| Super Mario All-Stars | USA | ★★★☆☆ |

### Genesis (4)

| Game | Dump revision | Stars |
| --- | --- | :---: |
| Sonic the Hedgehog | World (S&K Lock-On) | ★★☆☆☆ |
| Knuckles in Sonic 2 | World | ★★★☆☆ |
| Sonic 3 & Knuckles | World | ★★★★☆ |
| Sonic the Hedgehog 3 | USA | ★★★☆☆ |

### Game Boy (6)

| Game | Dump revision | Stars |
| --- | --- | :---: |
| Bubble Bobble | USA, Europe | ★★☆☆☆ |
| Bubble Bobble Part 2 | USA, Europe | ★★★☆☆ |
| Donkey Kong Land 2 | USA, Europe | ★★★☆☆ |
| Donkey Kong Land III | USA, Europe | ★★★★☆ |
| Super Mario Land 2: 6 Golden Coins | USA, Europe | ★★☆☆☆ |
| Wario Land II | USA, Europe | ★★☆☆☆ |

**Per-console feature depth is not identical.** NES has the deepest roulette, checkpoint, rewind, savestate, and game-specific automation support. SNES builds use the pinned SNESRecomp host with title-specific stage injection/completion where implemented; Genesis and Game Boy builds are launched through their own recompilation hosts with manual clear/advance unless the technical docs say otherwise. Pause, fast-forward, the run panel, audio controls, and host-level suspend work across consoles. Rewind works on NES, SNES and Genesis once enabled for the session; manual save states remain NES-only.

---

## Get started

### Windows quick start

On Windows 10/11 (64-bit), open PowerShell in the repository folder and run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\windows-setup.ps1
```

The script installs Git, CMake, Python, Visual Studio 2022 C++ Build Tools, Rust, and Qt 6 with `winget`, initializes submodules, builds the launcher, runs tests, and stages a runnable `dist/` folder. Start `build-all\windows-native\dist\bin\retro-roulette.exe` when it finishes.

Using a prebuilt Windows ZIP? Run `scripts\windows-setup.ps1 -RuntimeOnly` (or click **BUILD NATIVE** in the app) to install only the game-build tools.

### Build from source

Requirements: Git with submodule support, CMake 3.21+, a C++17 compiler, Qt 6.2+ (`Core`, `Gui`, `Widgets`, `Network`, `Multimedia`, `WebSockets`, `Concurrent`), Python 3.11+ for native runners, and the platform toolchain for the console you want to build. Rust is required by the SNES toolchain.

```sh
git clone --recurse-submodules https://github.com/MCraftetHD/retro-roulette.git
cd retro-roulette
python3 scripts/build.py --target native
```

For an existing checkout, run `git submodule update --init --recursive` first, or pass `--init-submodules` to `scripts/build.py`. On Linux, `--install-deps` can install the distro packages. Full instructions, Linux-to-Windows cross-builds, packaging, and per-distro package lists are in [Building Retro Roulette](docs/BUILDING.md).

### First run

1. Start Retro Roulette.
2. Choose **ADD ROMS** and pick files, use **SCAN FOLDER** for a recursive folder import, or drag files onto the window. Only exact catalogued dumps are accepted; unsupported files are rejected with a message instead of being silently ignored.
3. Select a game and choose **BUILD** (or **BUILD ALL MISSING**). The first build compiles the pinned engine and can take several minutes; later builds reuse the engine cache.
4. Set **Goal**, **Hearts**, and an optional **Seed**, then choose **SPIN UP A RUN**.
5. The run panel opens beside the game window. Clear a level, then choose **NEXT GAME** (or leave **Auto-advance on detected stage clear** enabled in the launcher’s **RUN SETUP** card). **RESUME SAVED LEVEL** restores the latest checkpoint.

The launcher never needs a terminal on Windows after setup. If a build tool is missing, the launcher offers to open a PowerShell window that installs it with `winget`.

---

## Run modes and rules

### Classic Hearts

- Goal: **1–100 levels** (default 30).
- Shared lives: **1–20 hearts** (default 3).
- Ramp: **Steady**, **Gentle** (easier start), **Fast** (harder early), or **No ramp**.
- A lost level spends a heart; zero hearts ends the run.
- Timed Tetris stages use the title’s own countdown/line goal and spend a heart on timeout.

### Softcore Medals

- One continuous survival run against a **Gold medal target** of 1–180 minutes.
- Bronze unlocks at one third and Silver at two thirds of the target.
- Per-game medal records are stored locally.
- The ramp control is disabled; the challenge is time survived, not a fixed level count.

### Seeded selection

- A seed reproduces the same game order and the same per-title stage choices.
- With equal positive weights, the same game is not picked twice in a row while another weighted game is available. Unequal weights use the requested relative chances and may repeat.
- A game with weight **0%** stays in the library but is never drawn.
- The **USE** checkbox decides pool membership; filters only change which rows are visible.
- **Save Blind Seed** writes a portable `.rrseed` recipe. **Open Blind Seed** verifies that every exact ROM and current native build is present before starting. The panel hides the upcoming game and seed until each level begins. The file is a run recipe, not an encrypted secret.

### Practice

The library context menu can start a single stage in practice. Practice runs do not count toward history or medals.

---

## The live run panel

The panel is a separate window so it can stay visible over the game.

| Control | What it does |
| --- | --- |
| **Seed / level counter** | Shows the run seed and `LEVEL n / goal`, or **BLIND SEED** when the itinerary is hidden. |
| **Game and stage** | Current title and the drawn stage/level. |
| **Run clock** | Elapsed run time. It stops while paused. |
| **Progress bar** | Progress through the current level where the runner reports it. |
| **Hearts** | Shared life pool; spent hearts become outlines. |
| **PAUSE / RESUME** | Freezes the game, audio, and clock. Uses the runner control channel when available and host process suspension otherwise. |
| **NEXT GAME / LEVEL CLEARED** | Manual advance after clearing a level. |
| **REOPEN GAME** | Restarts the current level if its window was closed unexpectedly. |
| **REWIND** | NES, SNES or Genesis after enabling it in the 1337 session menu; restores the rolling rewind buffer. |
| **Audio drawer** | Master volume, mute, auto-level, and per-game boost. Shortcut: `Alt+A`. |
| **Compact mode** | Hides the full stage table while keeping seed, hearts, timer, and clear controls. Shortcut: `F11`. |
| **QUIT RUN** | Ends the run after an optional confirmation. |

Keyboard shortcuts while the panel is focused:

| Shortcut | Action |
| --- | --- |
| `F9` | Pause / resume |
| `F8` or `L2` | Rewind (session unlock; NES, SNES or Genesis) |
| `F10` | Mute cues |
| `F11` | Toggle compact mode |
| `Alt+A` | Open/close the audio drawer |
| `Ctrl+Enter` | Mark level cleared |
| `Ctrl+Backspace` | Spend a heart / lose life |
| `Ctrl+Shift+R` | Restart the current level |
| Hold `Tab` or `R2` | Fast-forward |

Closing the panel during an unfinished run asks for confirmation by default. That confirmation can be disabled under **Settings → General → Ask before ending an active run**. Turning off **Save finished runs to the local run history** keeps the post-run summary but skips the permanent history entry.

---

## Settings

Settings are split by concern so game-specific rules stay with the game:

| Page | What lives there |
| --- | --- |
| **General** | Launcher size, window-position memory, one OBS window title, always-on-top/never-on-top, compact start, panel opacity, quit confirmation, run-history recording, open config/logs, reset all settings. |
| **Runs & Rules** | Softcore Medals, Gold medal target, Classic Hearts ramp. Goal and hearts stay on the launcher’s run setup because they are per-run values. |
| **Audio & Cues** | Master volume, mute, loudness normalization, reset per-game boosts, custom soundboard. |
| **Controls** | NES and SNES button remapping, background controller input. |
| **Games** | The complete imported library. Select a title and open **GAME OPTIONS** for its weight, pool membership, and any title-specific rules (Tetris time/line goal, Super Bomberman 3 substage rule, Dr. Mario pill speed). |
| **Twitch** | Client ID, per-reward enable/price/currency/duration, connect/create rewards, OBS overlay URL. |
| **Library & Advanced** | Hide missing catalog entries, open logs, optional `[performance]` timing lines, simultaneous native build count. |

Every option, its default, and its storage key are documented in [Settings reference](docs/SETTINGS.md).

Number fields in the settings and Twitch reward table are **wheel-safe**: the mouse wheel only changes a value after the field has focus. Scrolling the page no longer changes a spin box by accident.

---

## Library and native builds

- **Hash-checked import.** The launcher hashes each file and looks it up in the exact dump catalog. Unknown files are rejected; there is no “try anyway” path.
- **Per-title builds.** Each accepted dump gets its own native executable and build flavour. A build is tied to the engine and patch revisions compiled into the launcher, so updating Retro Roulette can mark old builds as outdated.
- **Build queue.** Build one title, **UPDATE OUTDATED**, or **BUILD ALL MISSING**. The queue window shows progress and errors. The number of simultaneous builds is configurable from 1 to 8; higher values use more CPU and RAM.
- **Self-test.** The `⋯` menu offers **SELF-TEST 30 S…**, which runs the compiled runner with diagnostics on and writes a verdict to the support log.
- **Issue report.** The same menu can produce a game issue report and a decompile-only artifact for investigation.
- **Remove.** Removing a title removes it from the library index only. The verified app-data copy under `roms/` is left in place, so re-importing the same dump is instant.
- **Performance.** ROM hashing is cached by path, size, and modification time, library verification runs in the thread pool, and imports do not block the UI. Startup, refresh, and patch-description timings are written to the log when `[performance]` logging is enabled.

Native builds require the matching toolchain and can fail for environment reasons. Build logs and the **OPEN LOG FOLDER** button are the first place to look.

---

## Twitch and the OBS overlay

The optional Twitch integration can create Channel Points rewards, accept Bits cheers, listen for EventSub redemptions, show alerts in the launcher, and serve a localhost Browser Source overlay for OBS. Effects include restart, skip, rewind, invincibility, visual chaos, and other viewer interactions; every reward has its own enable switch, price, currency (where Bits are supported), and duration.

Setup, OAuth redirect (`http://localhost:43870/twitch-auth/`), reward creation, and OBS Browser Source instructions are in the [Twitch integration guide](docs/TWITCH_INTEGRATION.md). Tokens stay in memory; the overlay binds to localhost only. Rewind requires the session unlock and supports NES, SNES and Genesis hosts.

---

## Data, privacy, and logs

Retro Roulette stores its own data under the platform’s per-user application-data location (`QStandardPaths::AppDataLocation`, app name `RetroRoulette`), for example:

- Linux: `~/.local/share/RetroRoulette/RetroRoulette/`
- Windows: `%LOCALAPPDATA%\RetroRoulette\RetroRoulette\`
- macOS: `~/Library/Application Support/RetroRoulette/RetroRoulette/`

That folder holds settings, the imported library index, **verified copies of imported ROMs** (`roms/`), native builds, checkpoints, run history, soundboard files, and logs. Importing copies an accepted dump into app data for stable builds; the file you picked is left untouched. **OPEN CONFIG & LOGS** in Settings opens the folder.

- One launcher log per launch is kept, newest ten retained.
- Logs can include ROM paths and titles, build command lines, and runner diagnostics. Review them before sharing.
- The app has no telemetry and no analytics. It does not upload ROMs, saves, or history.
- Twitch OAuth tokens are kept in memory only; the Twitch Client ID and reward configuration are stored locally.
- The OBS overlay is served on localhost only.

---

## Troubleshooting

| Symptom | What to try |
| --- | --- |
| **“Unsupported ROM”** | The dump is not one of the 52 exact catalog revisions. Verify the hash against [ROM_CATALOG.md](docs/ROM_CATALOG.md); a different region, revision, header, or patch will not match. |
| **A game will not build** | Open the build log from the build row. Check that submodules are initialized, Qt and Python are on `PATH`, and the platform compiler is installed. On Windows, run the setup script again. |
| **Build says outdated after an update** | Expected: builds are keyed to engine and patch revisions. Choose **UPDATE** or **BUILD ALL MISSING**. |
| **The game window is blank or hangs** | Try the `⋯` → **SELF-TEST 30 S…** action, then open the support log. Some SNES titles are explicitly marked unverified in [SNES_PORT_STATUS.md](docs/SNES_PORT_STATUS.md). |
| **Pause seems not to work** | Update to a build that includes host-suspend pause. On SNES/Game Boy there is no runner control channel, so pause suspends the native process; the window should stop within a moment. If it does not, attach the log and the console/title. |
| **Mouse wheel changes numbers while scrolling** | Fixed in current builds: wheel changes require focus. Use the arrow keys or click the field first. |
| **Twitch rewards do not appear** | Re-check the Client ID, redirect URL, and scopes in the [Twitch guide](docs/TWITCH_INTEGRATION.md). Tokens are not persisted, so reconnect after restarting. |
| **Where are my ROMs?** | Importing copies each accepted dump into the app-data `roms/` folder; the file you picked stays where it is. Use **OPEN CONFIG & LOGS** to open that folder. Removing a title does not delete the app-data copy. |

---

## Documentation

- [Settings reference](docs/SETTINGS.md) — every page, option, default, and storage key.
- [Building Retro Roulette](docs/BUILDING.md) — source builds, packaging, cross-builds.
- [Windows guide](docs/WINDOWS_GUIDE.md) — setup, MSVC/Qt, troubleshooting.
- [Technical reference](docs/TECHNICAL_REFERENCE.md) — launcher internals, completion detectors, per-title behavior.
- [SNES support status](docs/SNES_PORT_STATUS.md) — the long, honest per-title port log.
- [Supported ROM fingerprints](docs/ROM_CATALOG.md) — hashes, sizes, mappings.
- [Blind Seed sharing](docs/BLIND_SEED_GUIDE.md) — both sides of a shared run.
- [Twitch integration](docs/TWITCH_INTEGRATION.md) — OAuth, rewards, overlay.
- [Host performance and the Rust question](docs/RUST_EVALUATION.md) — why the host stays C++/Qt.
- [Publishing without shipping ROMs](docs/PUBLISHING.md) — history cleanup and release checks.
- [Credits and third-party licenses](docs/CREDITS.md) — every engine, library, tool, and research source.
- [AI disclosure](docs/AI_DISCLOSURE.md) — how AI assistance was used and what it means.

---

## Credits

Retro Roulette stands on a lot of other people’s work. The short version:

- **Recompilation engines:** [NESRecomp](https://github.com/mstan/nesrecomp), [SNESRecomp](https://github.com/RetroPortingToolKit/snesrecomp), [SegaGenesisRecomp](https://github.com/mstan/segagenesisrecomp), the [Sonic 1](https://github.com/mstan/SonicTheHedgehogRecomp), [Sonic 2](https://github.com/mstan/SonicTheHedgehog2Recomp), and [Sonic 3 & Knuckles](https://github.com/mstan/sonic3andknucklesrecomp) recompilation projects, and [gbcllr](https://github.com/mstan/gbcllr) for Game Boy.
- **Desktop and runtime:** Qt 6, SDL2/SDL3, OpenGL, zlib, libjuice, Lua, Dear ImGui, stb, ymfm, superzazu/z80, clowncommon, minicoro, tomlc99, xxHash, recomp-net, ares, LakeSnes, snesrev’s zelda3/smw, glLoadGen, SameBoy, Lato, tinyfiledialogs, and optional OpenSSL.
- **Build and packaging:** CMake, Ninja, Python, Rust, MSVC/MinGW, vcpkg, `windeployqt`, and the maintainers of the pinned toolchains.
- **Research:** Data Crystal RAM maps, TASVideos, the Super Mario Bros. disassembly notes, meatfighter’s Tetris analysis, SBDWolf’s Wario’s Woods practice hack, and the other sources cited in the technical documentation.

The complete attribution, license names, and links are in [docs/CREDITS.md](docs/CREDITS.md). The recompilation engines are **PolyForm Noncommercial 1.0.0**; gbcllr is MIT; Qt is used under its LGPLv3/GPLv3/commercial tri-license. Check those licenses before distributing binaries or using the project commercially.

---

## AI disclosure

Parts of Retro Roulette’s code, tests, and documentation were written or edited with **AI-assisted development tools** (including DeepSeek models through the DeepSeek Harness). AI assistance was used for implementation, refactoring, test generation, code review, research summaries, and documentation drafting. Maintainers remain responsible for the result: changes are built and tested before release, and uncertain behavior is called out in the docs rather than presented as verified.

The shipped application **does not contain an AI feature and does not send gameplay, ROMs, saves, or telemetry to an AI service**. AI tools were used during development, not at runtime.

Read the full [AI disclosure](docs/AI_DISCLOSURE.md) for scope, limitations, and how to report an AI-introduced problem.

---

## License

Retro Roulette’s own source code does **not yet declare a license** in this repository. Do not assume it is MIT/GPL/public domain. The bundled engines and libraries keep their own licenses (see [CREDITS.md](docs/CREDITS.md)); a release that combines them must comply with those terms. Add a root `LICENSE` file before publishing a public source release or accepting contributions.

---

## ROMs are not part of this repository

No cartridge image is committed or shipped. The `roms/` directory is local-only and ignored by git; it keeps development dumps in a console/bucket layout:

```text
roms/
├── nes/catalog/        nes/candidates/
├── snes/catalog/       snes/candidates/
├── genesis/catalog/    genesis/candidates/
└── gb/catalog/         gb/candidates/
```

`catalog/` mirrors the exact hashes in `src/rom_catalog.cpp`; `candidates/` holds alternatives, work-in-progress dumps, and removed entries. The folder is **not** part of a commit, source ZIP, or release. See [roms/README.md](roms/README.md).

Import your own exact dumps through **ADD ROMS** or **SCAN FOLDER**; the launcher verifies each image against the hash catalog before accepting it. Public builds and packages must not distribute copyrighted ROM images.

If you publish a fork, read [Publishing without shipping ROMs](docs/PUBLISHING.md) first: a `.gitignore` only protects new commits, not ROM blobs that are already in the Git history.
