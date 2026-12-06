# Settings reference

Retro Roulette keeps launcher preferences in Qt `QSettings` (native format per platform) and stores its larger files under the per-user application-data folder. This page documents every settings page, what each control does, its default, and the key it writes.

Open **Settings** from the launcher header. The dialog has seven pages:

1. [General](#general)
2. [Runs & Rules](#runs--rules)
3. [Audio & Cues](#audio--cues)
4. [Controls](#controls)
5. [Games](#games)
6. [Twitch](#twitch)
7. [Library & Advanced](#library--advanced)

**SAVE SETTINGS** applies the page values immediately where the running panel can react (opacity, audio, always-on-top); everything else applies to the next run or the next game launch. **CANCEL** discards the dialog’s changes. The footer states this so the scope is never ambiguous.

> **Mouse wheel behavior:** every number field uses a wheel-safe spin box. The wheel changes a value **only after the field has keyboard focus**. Scrolling the page with the pointer over a number no longer changes it. Click the field first, or use the arrow keys.

---

## General

### Launcher window

| Control | Options | Default | Key | Behavior |
| --- | --- | --- | --- | --- |
| **Launcher window** | 720p · 1280 × 720; 900p · 1600 × 900; Maximized | 720p | `graphics/windowSize` (`0`, `1`, `2`) | Size of the launcher window. Applies immediately after **SAVE SETTINGS** and is restored on the next launch. |
| **Window positions** | Off · always center/default; Session only · reset when closed; On · remember across launches | On | `graphics/windowPositionMemory` (`0`, `1`, `2`) | Remembers the launcher, the live run panel, and each console’s game window, including maximized state. Switching to **Off** clears remembered positions; **Session only** stops persisting after this session. |
| **Give every game window one name for OBS** | on/off | off | `graphics/unanimousGameWindowTitle` | Titles every native game window exactly **Retro Roulette**, whatever game is running, so OBS needs one window-capture source instead of one per title. Applies to the next launched game. |
| **Keep the live run panel above the game** | on/off | on | `graphics/runPanelOnTop` | Keeps the run panel above the game window. |
| **Never keep any window above the game** | on/off | off | `graphics/neverOnTop` | Overrides the previous option and any other raise-over-game behavior. When checked, the “keep above” checkbox is disabled. |

### Run panel

| Control | Range | Default | Key | Behavior |
| --- | --- | --- | --- | --- |
| **Always start the run panel in compact mode** | on/off | off | `ui/startCompactRun` (falls back to `ui/runCompactMode`) | New run panels open compact: seed, hearts, timer, and clear controls stay visible; the full stage table is hidden. The panel’s own toggle still works. |
| **Panel opacity** | 60–100% | 100% | `ui/runPanelOpacity` | Opacity of the active run panel. Applies immediately after **SAVE SETTINGS**. Lower values let the game show through. |

### Run behavior

| Control | Default | Key | Behavior |
| --- | --- | --- | --- |
| **Ask before ending an active run** | on | `ui/confirmQuitDuringRun` | Closing the run panel during an unfinished run asks whether to keep playing or record the run as ended. Turning it off closes immediately. |
| **Save finished runs to the local run history** | on | `history/record` | The post-run summary and splits still appear when off; only the permanent local history entry is skipped. |

### Maintenance

| Button | Effect |
| --- | --- |
| **OPEN CONFIG & LOGS** | Opens the per-user application-data folder that holds settings, library index, builds, checkpoints, history, soundboard files, and logs. |
| **RESET ALL SETTINGS…** | Confirmation-gated. Clears every Retro Roulette preference: imported library index, per-game options, window positions, Twitch reward configuration, controller mappings, and run-history preferences. **ROM files and native build outputs are not deleted.** The app closes afterwards; start it again to re-import. |

---

## Runs & Rules

Run **goal** and **hearts** are per-run values and stay on the launcher’s run setup, not in this dialog. This page owns the mode and pacing that apply to new runs.

### Run mode & pacing

| Control | Options | Default | Key | Behavior |
| --- | --- | --- | --- | --- |
| **Enable Softcore Medals mode** | on/off | off | `softcore/enabled` | Switches from Classic Hearts to timed survival with per-game Bronze/Silver/Gold medals. |
| **Gold medal target** | 1–180 min | 5 min | `survivalMinutes` | Only enabled in Softcore. Bronze unlocks at one third and Silver at two thirds of the target. |
| **Stage ramp pace (Classic Hearts)** | Steady, Gentle, Fast, No ramp | Steady | `rampStyle` (`0`–`3`) | Controls how the course climbs in difficulty: round lengths, the level picked inside a game, and where in Super Mario World/Donkey Kong Country level lists stages are drawn from. **No ramp** draws every level evenly. Disabled in Softcore. |

**Classic Hearts:** 1–100 levels, 1–20 shared hearts. A lost level spends a heart; zero hearts ends the run. Timed Tetris stages use the title’s own countdown/line goal and spend a heart on timeout.

**Softcore Medals:** one continuous survival run. The clock is the score; hearts remain retries. Reward waits pause with the game while paused.

---

## Audio & Cues

### Audio controller & cues

| Control | Range | Default | Key | Behavior |
| --- | --- | --- | --- | --- |
| **Master volume** | 0–100% | 70% | `audio/globalVolume` (legacy `audio/cueVolume`) | Perceptual master volume for game audio and cues. The same value can be changed live in the run panel’s audio drawer. |
| **Mute all game audio and soundboard cues** | on/off | off | `audio/masterMuted` | Mutes everything, including custom cues. |
| **Auto-level loudness across all games** | on/off | on | `audio/autoNormalize` | Normalizes quiet and loud NES/SNES/Genesis games to similar perceived loudness with peak limiting. Recommended. |
| **RESET ALL PER-GAME BOOSTS** | button | — | clears `audio/gameVolume/*` | Removes every per-title volume boost and returns each to 100%. |
| **CUSTOM SOUNDBOARD…** | dialog | — | `soundboard/level-cleared`, `soundboard/life-lost`, `soundboard/run-won` | Import separate sounds for level cleared, life lost, and run won. Nothing is bundled. Supported containers: WAV, MP3, OGG, FLAC, M4A, AAC, AIFF, WMA, subject to the platform’s Qt Multimedia codecs. Each cue can be added/changed, previewed, or cleared. |

Per-game boosts are 0–300% and are stored as `audio/gameVolume/<game-id>`. The run panel’s audio drawer writes them live; **RESET** clears the whole group.

---

## Controls

| Card | What it does | Key(s) |
| --- | --- | --- |
| **NES CONTROLLER** | Opens the NES button-remapping screen. Changes apply the next time an NES game starts. | `controller/nes/*` |
| **SNES CONTROLLER** | Opens the SNES remapping screen, including the hold-to-fast-forward trigger (R2 by default). Applies to the next SNES launch. | `controller/snes/*`, `controller/snes/fastforward` |
| **BACKGROUND CONTROLLER INPUT** | **Allow controller input while the game window is unfocused** (default on). Uncheck so gamepads only respond when the game window itself has focus. Applies to the next launched NES, SNES, or Genesis game. | `controller/allowBackgroundInput` |

Default pad mappings (SDL gamepad names) are documented in the remapping dialogs. NES rewind defaults to the left shoulder/trigger family; SNES fast-forward defaults to `R2`. On-screen prompts always show the active binding.

Game Boy input is configured by gbcllr’s own profile; the launcher writes that profile per title and does not pretend a `keybinds.ini` is read by it.

---

## Games

This page is the **single home for game-specific rules**. It lists every imported title with console and selection weight.

| Control | Behavior |
| --- | --- |
| **Game list** | One row per imported game: `title · console · weight%`. Select a row, then **GAME OPTIONS…**, or double-click. |
| **GAME OPTIONS…** | Opens the per-title dialog for the selected game. |

### Per-title options

Every title has:

| Option | Range | Key | Behavior |
| --- | --- | --- | --- |
| **Include in Roulette Pool** | on/off | `library` list entry, `use: true/false` | Excludes the title from future draws without removing it from the library. |
| **Selection weight** | 0–500% | `library` list entry, `weight` | Relative draw chance. 0% keeps the game installed but never draws it. Weights, not stars, decide frequency. |

Title-specific cards appear only where the game has extra rules:

| Title | Option | Range | Default | Key |
| --- | --- | --- | --- | --- |
| **Tetris** | Stage time limit | 30–600 s | 180 s | `tetris/timeLimitSeconds` |
| **Tetris** | Line goal | 1–100 lines | 10 | `tetris/goalLines` |
| **Super Bomberman 3** | Require all remaining substages in the World (through the World Boss) | on/off | off | `superBomberman3/allSubstages` |
| **Dr. Mario** | Pill fall speed | LOW / MED (default) / HI | MED | `drMario/pillSpeed` (`0`, `1`, `2`) |

All other titles show “No additional game-specific runner options for this title.” Global run rules live on **Runs & Rules**; title rules must not be duplicated there.

> The storage keys above are the stable names used by the code. Game IDs are derived from the verified dump identity, so renaming a file does not change its options.

---

## Twitch

### Viewer rewards

| Control | Behavior | Key |
| --- | --- | --- |
| **Client ID** | Twitch Developer Application Client ID. | `twitch/clientId` |
| **Reward name** | Per-effect title, max 45 characters (Twitch’s cap). | `twitch/<action>.title` |
| **On** | Creates/enables that reward. | `twitch/<action>.enabled` |
| **Price** | Per-effect cost; suffix follows currency (`pts` or `bits`). | `twitch/<costKey>` (for example `twitch/resetCost`) |
| **Currency** | Channel Points, or Bits where the cheer grammar supports it. | `twitch/<action>.currency` (`0` points, `1` bits) |
| **Duration** | Per-effect duration in seconds where the effect has one; disabled for one-shot effects. Viewers cannot choose it. | `twitch/<action>.duration` |

Built-in effects:

| Action | Reward | Default price | Duration |
| --- | --- | ---: | --- |
| `reset` | Reset Game | 1000 | one-shot |
| `rewind` | Rewind | 1000 | 10 s (1–60) |
| `skip` | Skip This Game | 2500 | one-shot |
| `invincible` | Temporary Invincibility | 1500 | 30 s (5–300) |
| `slowmo` | Slow Motion | 800 | 15 s (3–120) |
| `chaos` | Controller Chaos | 1200 | 20 s (3–120) |
| `pixelate` | Pixelate Screen | 600 | 15 s (3–120) |
| `ink` | Ink Splat | 600 | 15 s (3–120) |
| `zoom` | Zoom and Shake | 700 | 15 s (3–120) |

Prices and durations are streamer-controlled. Bits purchases work by cheering the effect name (for example `Cheer500 pixelate`); a cheer below the price applies nothing. Channel Points refund automatically when an effect cannot run. Rewind requires the session unlock (1337 menu) and then supports NES, SNES and Genesis hosts; Game Boy does not support it.

| Button | Effect |
| --- | --- |
| **CONNECT & CREATE REWARDS** | Saves the Client ID and reward rows, starts OAuth, and creates/updates the enabled rewards. |
| **DISCONNECT** | Drops the Twitch connection and in-memory tokens. |
| **COPY OBS URL** | Copies the localhost Browser Source URL. |

OAuth redirect: `http://localhost:43870/twitch-auth/`. Tokens stay in memory only; the Client ID and reward configuration are stored locally. The overlay binds to localhost.

---

## Library & Advanced

### Cartridge library

| Control | Default | Key | Behavior |
| --- | --- | --- | --- |
| **Hide supported games whose ROMs are not installed** | off | `library/hideMissingGames` | When off, catalog entries without a matching dump appear greyed out; when on, only installed titles appear. |

### Diagnostics & logs

| Control | Default | Key | Behavior |
| --- | --- | --- | --- |
| **OPEN LOG FOLDER** | — | — | Opens the per-user app-data folder. One launcher log per launch is kept, newest ten retained. |
| **Write `[performance]` timing lines to the support log** | on | `diagnostics/performanceLog` | Logs startup, library verification/hash counts, table-refresh phases, and patch-description timings. Turn off for a quieter log once the launcher is healthy. |

### Native build queue

| Control | Range | Default | Key | Behavior |
| --- | --- | --- | --- | --- |
| **Simultaneous native builds** | 1–8 | 1 | `library/maxSimultaneousBuilds` | Maximum builds running at once for single builds, **UPDATE OUTDATED**, and **BUILD ALL**. Higher values use considerably more CPU and RAM. |

`library/nativeBuildEnabled` is written as `true` when settings are saved; the launcher always builds native runners rather than offering a non-native fallback.

---

## Storage and reset behavior

- Preferences are stored with `QSettings` in the platform’s native format. Portable/INI builds may use an adjacent configuration file.
- Library entries, builds, checkpoints, history, and soundboard copies live under `QStandardPaths::AppDataLocation` (`RetroRoulette/RetroRoulette`), for example `~/.local/share/RetroRoulette/RetroRoulette/` on Linux.
- Importing a ROM copies the accepted dump into app data under `roms/` (named by its content ID), so building and checkpointing do not depend on the original file still being at the import path. The original file is left untouched. Removing a title from the library does not delete the app-data copy.
- **RESET ALL SETTINGS…** clears `QSettings` only. It does not delete ROMs, build directories, checkpoints, history files, or custom sounds already on disk. Because the library index is also a setting, the app reopens with an empty library and asks you to import again.
- Logs and support bundles can contain file paths and game titles. Review them before sharing publicly.

## Related documentation

- [README](../README.md) — feature overview and quick start.
- [Technical reference](TECHNICAL_REFERENCE.md) — internals and per-title behavior.
- [Twitch integration](TWITCH_INTEGRATION.md) — OAuth and OBS setup.
- [Host performance and the Rust question](RUST_EVALUATION.md) — why the host architecture stays C++/Qt.
