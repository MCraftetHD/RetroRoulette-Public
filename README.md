# Retro Roulette

Retro Roulette is a Qt 6 desktop app for creating randomized NES and SNES game challenges. Import exact supported ROMs that you are legally allowed to use, build native game runners locally, then play through a seeded roulette run. ROMs and generated builds stay in per-user application data.

## Get started

### Windows Quick Start (one-command automatic install)

On Windows 10/11 (64-bit), open **PowerShell** and run one command to install Git, CMake, Python, Visual Studio 2022 C++ Build Tools, Rust, and Qt 6 automatically, clone Retro Roulette with submodules, and build a runnable launcher:

```powershell
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; irm https://raw.githubusercontent.com/MCraftetHD/retro-roulette/main/scripts/windows-setup.ps1 | iex
```

If you already cloned the repository or extracted a downloaded source ZIP, open PowerShell inside that folder and run (builds in-place without re-cloning, and skips any already-installed tools):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\windows-setup.ps1
```

When it finishes, start `build-all\windows-native\dist\bin\retro-roulette.exe`. Using a prebuilt Windows ZIP instead? Run `scripts\windows-setup.ps1 -RuntimeOnly` (or just click **BUILD NATIVE** inside the app) to install only the NES/SNES game-build tools.

### General setup

1. Follow the [build instructions](docs/BUILDING.md) to install prerequisites and build the launcher (on Windows, the quick-start script above handles this for you).
2. Clone with submodules enabled, or initialize them with `git submodule update --init --recursive`. Both NESRecomp and SNESRecomp are required.
3. Open Retro Roulette, choose **Add ROMs**, and import a supported exact dump. The app verifies it by content hash; filenames do not affect recognition.
4. Choose **Build Native** for the imported game, set its run weight if desired, then start a run. Native compilation uses your local compiler toolchain.

Windows users can click **BUILD NATIVE** or **BUILD ALL NATIVE** without opening the launcher from a terminal: once the compiler toolchain is installed, Retro Roulette loads the Visual Studio x64 environment silently and builds directly inside the launcher window (and if any tool is missing on first use, a dedicated PowerShell window installs it with `winget`). See the [Windows guide](docs/WINDOWS_GUIDE.md) for details. On Windows, one log file per launch (`retro-roulette-YYYYMMDD-HHMMSS.log`, newest ten kept) and any PowerShell `windows-native-build.log` setup transcript are saved under the app's per-user data folder; open **General Settings → Library tools → Open log folder** to find them.

## Supported games

The launcher currently supports these 25 catalogued ROM revisions. Stars are fixed difficulty references, not roulette odds; adjust each game's **Weight** in the library to change its relative selection chance. The full size, SHA-1, and mapper/mapping reference is in [Supported ROM fingerprints](docs/ROM_CATALOG.md).

| Supported game | Reference stars |
| --- | :---: |
| Pac-Man | ★☆☆☆☆ |
| Yoshi’s Cookie | ★★☆☆☆ |
| Wario’s Woods | ★★★☆☆ |
| Dr. Mario | ★★★★☆ |
| Super Mario Bros. | ★★★☆☆ |
| Excitebike | ★★☆☆☆ |
| Mario & Yoshi | ★★☆☆☆ |
| Metroid (Europe) | ★★★★☆ |
| Mike Tyson’s Punch-Out!! (Europe) | ★★★★☆ |
| Teenage Mutant Hero Turtles (Europe) | ★★★★☆ |
| Zelda II: The Adventure of Link (Europe) | ★★★★★ |
| The Adventures of Bayou Billy | ★★★☆☆ |
| Castlevania | ★★★★☆ |
| Contra | ★★★★☆ |
| Donkey Kong Classics | ★★☆☆☆ |
| Ghosts’n Goblins (USA) | ★★★★★ |
| Kirby’s Adventure | ★★☆☆☆ |
| Lemmings | ★★★☆☆ |
| Metroid (USA) | ★★★★☆ |
| Ninja Gaiden | ★★★★☆ |
| Teenage Mutant Ninja Turtles (USA) | ★★★★☆ |
| Tetris | ★★☆☆☆ |
| Donkey Kong Country (USA Rev 2) | ★★★★☆ |
| Super Mario World (USA) | ★★☆☆☆ |
| Super Metroid (USA/Europe) | ★★★★★ |

## Controls and settings

Keyboard and SDL-compatible gamepads are supported. **General Settings → Library tools** provides separate **NES Button Remapping** and **SNES Button Remapping** screens. Remaps are saved per console and apply the next time a game starts.

## Twitch streaming

Set up channel-point rewards and the OBS alert overlay using the [Twitch integration guide](docs/TWITCH_INTEGRATION.md). The guide covers Twitch app registration, OAuth, reward setup, and OBS Browser Sources.

## More documentation

- [Build instructions](docs/BUILDING.md)
- [Windows guide](docs/WINDOWS_GUIDE.md)
- [Blind seed sharing](docs/BLIND_SEED_GUIDE.md)
- [SNES support status](docs/SNES_PORT_STATUS.md)
- [Technical reference and compatibility notes](docs/TECHNICAL_REFERENCE.md)
- [Supported ROM fingerprints](docs/ROM_CATALOG.md)

Public builds and packages must not distribute copyrighted ROM images.
