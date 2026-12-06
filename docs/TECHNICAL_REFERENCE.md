# Technical reference

This document holds implementation detail, validation notes, and experimental behavior that is intentionally kept out of the quick-start README.

## Launcher window

The launcher opens on one dashboard: the Retro Roulette wordmark and **Settings** across the top, then a three-column workspace. **Your Cartridges** on the left holds the import/scan actions, filters, sort controls, and the library table. **The Retro Game Gauntlet** in the centre holds goal, hearts, ramp style, the run summary, **SPIN UP A RUN**, **SAVE BLIND SEED**, and **OPEN BLIND SEED**. **Run Settings** on the right holds the seed field and generated-seed action, soundboard, practice-stage loaders, **Resume Saved Level**, and the launcher version. Settings now has seven pages: General, Runs & Rules, Audio & Cues, Controls, Games, Twitch, and Library & Advanced. See [Settings](SETTINGS.md).

The table reads as a catalogue: Name, Publisher and Release Year are separate columns, so a publisher or a year sorts or scans on its own instead of living in a subtitle line; Difficulty is the 1–5 star reference rating, and Weight is the editable selection percentage. Each installed row carries the game's **Rebuild Native** button, a ⋯ menu for the other build actions (report an issue, decompile only), and ✕ to remove it. Missing catalogued ROMs stay listed with **IMPORT** so the gap is visible.

## Catalog and runtime notes

Uncatalogued ROMs are rejected; there is no fallback rating or “try anyway” path. Donkey Kong Classics is catalogued by its original hash; its obsolete `DiskDude!` iNES header tail is cleared in a private derived file, and its damaged mapper field is repaired to mapper 3 (CNROM), required for the cartridge's four CHR banks. The imported original is never modified. **Settings → Library & Advanced** controls how many native builds may run at once (1–8, default 1) and whether `[performance]` timings are logged. Completion auto-advance is enabled by default; the **Auto-advance on detected stage clear** checkbox in the launcher’s **RUN SETUP** card turns it off. The run panel’s manual **Next Game · Level Cleared** control always works. Detectors use game-specific RAM signals for Pac-Man, Super Mario Bros., Wario’s Woods, Yoshi’s Cookie, Dr. Mario, Contra, Castlevania, Zelda II, and Kirby’s Adventure. Other titles use the stable-scene-change fallback, which can confuse room/menu/death transitions with completion. The per-game evidence review and known limitations are recorded below. Public releases must remove the private test ROM files; CMake installs the launcher and pinned recompilation sources/tools, not the ROM images.

ROM sizes, hashes, and mapper/chip references are listed in the [ROM fingerprint reference](ROM_CATALOG.md).

## Roulette rules

- Default goal: **30 levels**; configurable from 1 to 100.
- Default shared life pool: **3 hearts**; configurable from 1 to 20. The run panel draws them as hearts that scale to the pool: a large row for a small pool, shrinking together until twenty fill the width, with spent hearts as outlines.
- The run panel reads top to bottom as: the seed, the level counter (`LEVEL 01 / 50`), the game's title, the level detail line, the run clock, a level-progress bar, the hearts row, a status line and the actions. The clock is elapsed run time in Classic Hearts; in Softcore it carries the survival target underneath, and the Tetris countdown carries its line goal.
- Every game starts at **100%** selection weight, giving equal odds. Adjust a saved relative weight in the library table from **0% to 500%**: higher weights make a game more common, and **0%** removes it from roulette selection without removing it from the library. Weights—not catalog stars—determine game frequency; the fixed 1–5-star rating is reference only.
- Ramp pace can be **Steady**, **Gentle** (slow start), **Fast** (hard early), or **No ramp**. It shapes pressure and supported games’ level progression. A player-entered seed reproduces the same game order and level selections. Super Mario Bros. samples all 32 starts (World 1-1 through 8-4); Contra's eight stages and Tetris' 0–19 starting speeds are randomized with later, harder starts favored as the run ramps. Excitebike starts its default A-selection challenge race on track 1; Mario & Yoshi starts in its default game-A setting. Teenage Mutant Ninja Turtles IV draws its scene from the game's own ten scene records (`$7E:1786`, applied by the hosted module via `RR_TMNT4_TARGET_STAGE`), biased toward later scenes as the ramp climbs.
- With equal positive weights, the same game is not selected twice in a row when another weighted game is available; unequal weights use the requested relative chances directly and may produce consecutive picks. Donkey Kong Classics samples all four title-menu modes: Donkey Kong or Donkey Kong Jr, each with Game A (easier) or Game B (harder); a finite input schedule selects the mode and starts play. Pac-Man levels advance with each roulette level. Yoshi’s Cookie gets a seeded random round/stage (all 100 combinations are eligible on every level), Wario’s Woods gets a seeded round from 1–104, Dr. Mario gets a seeded level from 2–20 (the ramp opens at level 4, 20 viruses, and levels 0–1, 4 and 8 viruses, are never dealt), Metroid samples its five area-entry rooms, Punch-Out samples its 14 standard opponents, the supported US Ghosts’n Goblins ROM selects among 11 verified starts (1A, 1B, 1C, 2A, 2B, 2C, 3A, 3B, 4A, 5 and 6), Ninja Gaiden selects among 22 stages (1-1 through 6-5), Contra selects among eight stages, Nintendo Tetris selects a starting speed from levels 0–19, and Zelda II plans the opening area plus six palaces. These selection sets are seeded and progression-biased; Zelda II's planned palace choice and Lemmings' 120-level route are not yet applied by startup injection. Lemmings remains on its title/menu flow; its password/state path still needs implementation. Automation support is game-specific and documented below.
- **Save Blind Seed** writes a shareable `.rrseed` file with the seed, run settings, ordered eligible game fingerprints, and their selection weights—never ROM data. **Open Blind Seed** checks that every exact supported ROM and current native build is present before starting. The shared run uses the sender’s game order, weights, ramp, length, and hearts; the run panel labels it “BLIND SEED” instead of showing the seed or previewing the upcoming game order. The current game is revealed when its level starts. The file is a portable run recipe, not an encrypted secret; the blind behavior keeps the itinerary out of the app’s run panel. Recipients must separately import and build the same ROMs; see the [Blind Seed Sharing Guide](BLIND_SEED_GUIDE.md) for both sides of the workflow.
- **Next Game · Level Cleared** advances to the next native game. Timed Tetris failures are the life-loss mechanism: when its countdown expires, the game shows its native Game Over curtain for three seconds, spends one heart, then advances to the next seeded game; zero hearts ends the run. Other games retain manual clear acknowledgement. If a game window is closed unexpectedly, **Reopen Game** appears in the run panel to restart the current level.
- **Pause** freezes the run and the run clock. On NES and Genesis it uses the runner’s TCP pause bridge; on SNES and Game Boy, and as a fallback whenever that bridge is unavailable, the launcher suspends the native process itself. The button is usable as soon as the process starts. Each manually cleared level saves a runner state plus run metadata in app data. **Resume Saved Level** restores the latest checkpoint; clear the restored level again to continue. Current native runners are required.
- **Custom Soundboard** lets players import, preview, replace, or clear separate sounds for level clears, lost lives, and winning a run. No sounds are bundled or assigned by default. The launcher imports and stores user-selected files in app data; common WAV, MP3, OGG, FLAC, M4A, AAC, AIFF, and WMA formats are offered, with decoding dependent on the Qt Multimedia codecs available on the system.
- **Twitch** in **Settings → Twitch** can create Reset Game, Rewind, Skip, Invincibility, Slow Motion, Controller Chaos, Pixelate, Ink, and Zoom rewards, listen for EventSub redemptions, show alerts in the launcher, and provide a localhost OBS Browser Source overlay. Prices and effect durations are streamer-controlled. Rewind is off by default and must be enabled for the session in the 1337 Cheat & Testing Menu; it then supports NES, SNES and Genesis hosts (not Game Boy). See the [Twitch Integration Guide](TWITCH_INTEGRATION.md) for Client ID, OAuth redirect, reward, and OBS setup.
- Startup button schedules are finite and release back to live SDL controller input; automated ROM edits are hash-checked and written to private copies, leaving imported images unchanged. Donkey Kong Classics’ four-mode menu selection and automatic start were exercised in headless runs. Its catalogued dump advertises mapper 0 despite containing four switchable CHR banks; with mapper 0 the title/menu and gameplay tiles are visibly corrupted. The private runtime copy now clears the legacy `DiskDude!` tail and sets CNROM mapper 3. Headless native runs show the title/menu and both Donkey Kong / Donkey Kong Jr modes rendering with the expected graphics; all four Game A/B mode schedules remain supported. The US Ghosts’n Goblins ROM uses a private stage-selector patch and runtime selector byte to pick among 11 verified starts; three documented codes (2D, 4B and 7) produced blank screens in this runner and are excluded. The Europe ROM has been removed from the supported catalog for now. Contra's `$0030` stage selector and Nintendo Tetris' `$0047` starting-speed byte are now held during their title/menu start schedules, but those startup routes still need native end-to-end verification. Experimental auto-advance uses game-specific RAM completion signals for Pac-Man, Super Mario Bros., Wario’s Woods, Yoshi’s Cookie, Dr. Mario, Contra, and Castlevania; other games sample rendered frames for stable major scene changes. The generic heuristic may misinterpret room/menu/death transitions as clears; auto-advance is on by default (uncheck it in the launcher’s **RUN SETUP** card) and ignores the first stable scene transition for startup calibration. Ninja Gaiden holds its current-stage byte during its normal title/Act startup; stage 4-4 and 6-5 were confirmed headlessly, and its level list is seeded and ramp-biased. Metroid retains its five area-entry starts; the run panel frames each as a room traversal challenge (reach the exit), with the existing manual level-clear control used after crossing. Metroid’s per-area patch and Norfair start were confirmed headlessly. Metroid and Punch-Out!! compile/cache the selected area/opponent variant on first use rather than blocking roulette startup on a missing variant. The Punch-Out!! patch itself remains runtime-unverified. Excitebike and Mario & Yoshi retain their tested default starts. Teenage Mutant Hero Turtles was manually entered into Area 1 gameplay, but the generated planner-selected stage route is unverified. Zelda II’s manual registration/start sequence entered AAA and reached North Palace; the new launcher schedule and save detection remain unverified. The roulette planner’s Zelda II palace choice is not applied yet.
- Hold **Tab** (or the controller’s right trigger) to fast-forward. Newly built runners keep audio audible in fast-forward while capping queued sound to about 100 ms to avoid growing latency; at high speed, excess audio frames may be dropped. Rebuild existing native games after updating the launcher to use this audio behavior, full-pause controls, background gamepad input while the run panel is on top, and cheat-only startup schedules that preserve live controller input; rebuild existing native games to receive these runner fixes.
- Automatic completion is on by default; the **Auto-advance on detected stage clear** checkbox in the launcher’s **RUN SETUP** card turns it off. Game-specific RAM detectors currently cover Pac-Man, Super Mario Bros., Wario’s Woods, Yoshi’s Cookie, Dr. Mario, Contra, Castlevania, Zelda II, and Kirby’s Adventure. Super Mario Bros. now watches the actual stage-number byte `$075C` (not the separate area-selection byte `$0760`) together with world `$075F` and operation mode `$0770`. Contra arms only while the documented active-level routine `$0018 = $05` and selected stage `$0030` are present, then requires the boss-defeated flag `$003B` twice or a subsequent stage change. Castlevania arms during gameplay and requires two reads of scoring/map state `$0018 = $0C` with a changed stage byte `$0028`, or two ending-state `$0F` reads; same-stage doors, autowalk, and respawn transitions do not qualify. Kirby’s Adventure uses a private Bank 63 `$E3EE` startup patch (waiting one vblank via `$C067` so `--window-input` holds `$07C6–$07C9` take effect, initializing the task/sprite tables via `$CB71`, and clearing `$0516` before jumping straight to `$E452` without loading SRAM `$BD3E`), selects across 46 World 1–7 stages and bosses via `$0558`/`$056B`, and guards `$0521–$0527` / `$0529–$052F` / `$0531–$0537` with active-stage checks on `$0558`, `$0559`, and `$055F != $FF`. The other catalog titles still use the experimental large-scene-change fallback, which can mistake normal room/menu/death transitions for clears; confirmed transitions remain briefly visible before advancing. The complete research inventory and reasons for deferring other RAM signals are listed in the next section. Use **Next Game · Level Cleared** manually at any time.

### Completion-signal research inventory

The inventory below covers every supported ROM entry in the current catalog. RAM maps are leads, not proof that a signal is safe for a different revision; where possible, detector coverage is limited to the named catalog ROM and is not extrapolated across regional builds. “Deferred” means the source did not establish an unambiguous completion event, or the documented byte tracks intermediate gameplay rather than a clear. No game was launched or played as part of this research.

| Supported ROM entry | Research finding and decision |
| --- | --- |
| Pac-Man (repository test ROM) | Existing detector uses selected maze `$0068` and pellets remaining `$006A`; arms on a plausible positive count and requires stable zero. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Pac-Man_(NES,_Famicom_Disk_System)/RAM_map). |
| Wario’s Woods (repository test ROM) | Existing detector uses selected/current round `$6291` and waits for the immediate next-round value after active-play state `$6292`; source lead: [Wario’s Woods practice hack](https://github.com/SBDWolf/Warios-Woods-NES-Practice-Hack). |
| Yoshi’s Cookie (repository test ROM) | Existing detector uses gameplay `$03D9 = $02` then explicit stage-clear mode `$03D9 = $0F`; paired round/stage bytes are `$040B/$040C`. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Yoshi%27s_Cookie_(NES)/RAM_map). |
| Dr. Mario (Europe) | Implemented detector reads the game's own viruses-left byte `$0324` (BCD) and the frame state `$46` ($04 is play, $08 is a level being built). `$0324` is decremented by the virus-destruction routine at `$943A`–`$944D`, and the level ends when it reaches zero. Both were measured, not inferred: on this image in an emulator of the same patched ROM the launcher builds, level 0 starts at `$04`, level 5 at `$24`, level 12 at `$52`, level 20 at `$84`, and destroying one virus in play takes `$04` to `$03`. A level being built also reads zero, because `$0324` counts 0-1-2-3-4 across consecutive frames, so a zero is only counted outside setup mode, twice in a row, and only after the stage has been seen playing. A game over cannot fire it: the viruses are still on the board. The launcher holds three seconds after the count reaches zero, then advances. `$0316` is *not* used: it also moves on when a stage starts, which is what 0.14.85 mistook for a clear. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Dr._Mario_(NES)/RAM_map). |
| Super Mario Bros. (Europe alternate 1) | Detector arms on selected gameplay, then uses world `$075F` plus displayed stage `$075C` change or world-complete mode `$0770 = $02`; `$0760` is an area identifier, not the displayed stage. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Super_Mario_Bros./RAM_map); [SMB disassembly notes](https://redlinernotes.com/docs/smbdis.pdf). |
| Excitebike (Europe) | A current TAS/reverse-engineering project identifies `$0052` as the race-over flag, but not against this catalogued European image; defer until ROM/revision applicability and active-race arming are established. [exciteBot findings](https://github.com/ToolAssisted-run/exciteBot). |
| Mario & Yoshi (Europe) | Search did not identify a dependable RAM map for this exact puzzle title/ROM (similarly named Mario Bros. and SNES Yoshi sources are not applicable); deferred. |
| Metroid (Europe) | Maps identify rooms/areas, but room transitions are routine gameplay and no universal stage-clear event was substantiated; deferred. [NES Metroid RAM map](https://datacrystal.tcrf.net/wiki/Metroid/RAM_map). |
| Mike Tyson’s Punch-Out!! (Europe PRG 1) | Opponent ID `$0001`, fight/cutscene state `$0004`, and opponent health `$0398/$0399` are documented, but knockdowns, round breaks, and bout transitions make an unqualified health/ID transition unsafe; deferred. [TASVideos RAM map](https://tasvideos.org/GameResources/NES/MikeTysonsPunchout/RamMap), [Data Crystal map](https://datacrystal.tcrf.net/wiki/Mike_Tyson%27s_Punch-Out!!/RAM_map). |
| Teenage Mutant Hero Turtles (Europe) | US-family map documents scene ID `$00B5`, current side-scrolling area `$005D`, and mandatory-fight state `$005E`; it does not establish a safe European-ROM stage-clear value, and room/overworld transitions are not clears. Deferred. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Teenage_Mutant_Ninja_Turtles_(NES)/RAM_map). |
| Zelda II: The Adventure of Link (Europe PRG 2) | `$076C` documents ending/credits states, while palace/area and map fields describe locations; an exact per-palace clear signal was not established. Ending-only detection would miss intermediate roulette stages, so deferred. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Zelda_II:_The_Adventure_of_Link/RAM_map). |
| The Adventures of Bayou Billy (USA) | Removed from the catalog for now (`roms/nes/candidates/`). Available map documents menu mode `$002A`, lives, coordinates, and energy, but no stage-clear event. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/The_Adventures_of_Bayou_Billy/RAM_map). |
| Castlevania (USA PRG 1) | Implemented detector arms during gameplay and requires two consecutive `$0018 = $0C` score/map reads with `$0028` changed from the active stage, or two `$0F` ending reads. Same-stage room/door transitions do not qualify; no game was launched to exercise the stage-update timing. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Castlevania_(NES,_Famicom_Disk_System)/RAM_map), [USA RAM notes](http://www.romdetectives.com/Wiki/index.php?title=Castlevania_(NES)_-_RAM). |
| Contra (USA) | Implemented detector reads top-level routine `$0018`, current stage `$0030`, and boss-defeated flag `$003B`; it arms only in active level routine `$05` on the selected stage, then confirms the nonzero flag twice or a transition to another valid stage ID (0–7), excluding game-over value 9. Indoor core-clear `$0037` is not used as a whole-stage clear. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Contra_(NES)/RAM_map); [control-flow notes](https://github.com/vermiceli/nes-contra-us/blob/main/docs/Contra%20Control%20Flow.md). |
| Donkey Kong Classics (USA; Donkey Kong and Donkey Kong Jr, Game A/B) | Donkey Kong's zone/stage and Donkey Kong Jr's gameplay values are documented in separate maps, but the sources found no stable shared clear signal for both games and both difficulties. Preserve all four selectable modes; defer auto-clear. [Donkey Kong map](https://datacrystal.tcrf.net/wiki/Donkey_Kong_(NES,_Famicom_Disk_System)/RAM_map), [Donkey Kong Jr. map](https://datacrystal.tcrf.net/wiki/Donkey_Kong_Jr.:RAM_map). |
| Ghosts’n Goblins (USA) | Searches found stage-clear music documentation, not a dependable game-RAM completion flag for the supported US ROM; retain scene fallback. Europe version remains removed from the catalog. [VGMPF music reference](https://www.vgmpf.com/Wiki/index.php/Ghosts_'N_Goblins_(NES)). |
| Kirby’s Adventure (USA PRG 1) | Implemented across 46 World 1–7 stages and bosses: private Bank 63 `$E3EE` patch skips SRAM/title/file-select, waits one vblank (`$C067`) for `--window-input` selector bytes `$07C6–$07C9`, initializes the task/sprite allocator (`$CB71`), sets `$0558`/`$055E`/`$79E9`/`$056B` (`1-1` fallback when unarmed) with `$0516 = 0` for stage music, and jumps directly to `$E452`. `KirbyAdventureClearDetector` arms only inside the selected world `$0558`, stage-in-world `$0559` (`0..5` or `7`), and non-hub room `$055F != $FF` while clear bits are 0, then confirms two reads of `($0521+w \| $0529+w) & (1<<stage)` for stages or `$0531+w & $80` for bosses. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Kirby%27s_Adventure/RAM_map). |
| Lemmings (USA) | Sources confirm 120 levels and a whole-game ending, but no suitable exact-ROM CPU RAM clear flag was found; its unimplemented password/state path is also separate from completion detection. Deferred. [NES game-endings reference](https://gamefaqs.gamespot.com/nes/916386-nes/faqs/26831). |
| Metroid (USA) | Same NES-family finding as the Europe entry; no room/area transition is treated as a clear. Deferred. [NES Metroid RAM map](https://datacrystal.tcrf.net/wiki/Metroid/RAM_map). |
| Ninja Gaiden (USA alternate 2) | Implemented detector (`NinjaGaidenClearDetector`) reads HP `$0065`, stage index `$006D` (`0..21`), and stage-clear flag `$00BE` (bit 7 set by Bank 7 `$D618`/`$E89D` before `$E347`/`$E8A8` increments `$006D`). Startup `HOLD 006D` is released via `420 UNHOLD 006D` and on arming (`hp` in `1..16`, `$006D == selectedStage`, `($00BE & $80) == 0`); stage regression (`$006D < selectedStage`) disarms; clear fires on `$00BE` bit 7 or two consecutive polls with `$006D > selectedStage` (`<= 22`). |
| Teenage Mutant Ninja Turtles (USA) | Same family map documents `$005D` side-scrolling area, `$005E` mandatory fight, and scene `$00B5`; no safe stage-clear code was established. Deferred. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Teenage_Mutant_Ninja_Turtles_(NES)/RAM_map). |
| Tetris (USA, Nintendo) | Classic Hearts stages use the native runner overlay for a configurable countdown and line target; the launcher reads the packed-BCD line count at `$0050–$0051`. Timeout sets play phase `$0048 = $0A` and curtain row `$0058 = $F0`, leaves the native Game Over animation visible for three seconds, spends one life, and advances to the next seeded attempt. Seeds contain `goal + starting lives - 1` attempts (30 goals + 5 lives = 34). Implementation is present; native gameplay/tile timing still needs runtime verification. [Data Crystal RAM map](https://datacrystal.tcrf.net/wiki/Tetris_(NES,_Nintendo)/RAM_map), [mechanics analysis](https://meatfighter.com/nintendotetrisai/). |
| Donkey Kong Country (USA Rev 2) | Hosted: the launcher picks one of the game's 256 entrance IDs -- by the level's `difficulty` (1..10, world order) against the same easy-to-hard ramp Super Mario World's pool uses, so the opening stages of a run are the easy ones -- and gives the runtime that one entrance (`RR_DKC_TARGET_LEVEL`); the runtime holds it in `$003E`/`$0040` with `$0527` clear on every field until the level's own frame routine (`$9723`) runs, then gives `$7E:0508` the level start (`$8070`). The part of those thirty seconds that is the game waiting for a human -- the title screen, the file select -- is taken by **presses, not writes**: the module answers `rr_boot_press()` with Start and A taps (`SNES_PAD_START`, `SNES_PAD_A`), and `host_main.c` ORs them into the pad word it already hands the guest, so the game reads exactly what a player's hand would send. The taps stop on the first field the game's own frame routine is up. Nothing is written before the game runs its own frames (`$7E:001C` back to `$80A9`, which `$A98B` jumps through) -- forcing `$1C` from the boot sequence leaves `$051A = $0080` and the display blank, which is what 0.14.70 did. A clear is `$057D` bit 4 (`$BCB912` sets it, `$80CF21` clears it on entry); it ends that game's job: the launcher ends the process and moves the run on to the next drawn stage, which it shows and starts itself. One stage per process -- nothing is ever started over the exit sequence of the stage just cleared ("i think at the end i got sent into another level. Dont do that"), and since the launcher draws the stage the run never plays one it did not draw. `RR_DKC_SEQUENCE` remains as the module's own multi-stage mode, which the harness drives; the launcher no longer sends one. The aim is the stage start's, not the level's: `$003E`/`$0040`/`$0527` are held from the start until `$9723` first runs and are the game's from then on, so a bonus barrel's subarea -- a level the game loads itself with the subarea's entrance, and the level's from-bonus entrance on the way back -- loads where the game put it instead of at the start of the stage. A stage is decided in the loader, not in the running level: `$8279` is `LDA $40 / STA $3E`, with `$16` (Jungle Hijinxs) when that is zero, and the game's own level start -- the boot's, a game over's, the map's A press -- walks the same `$822C` then `$8279` fields, so a stage that is owed is asked for there and the boot's own 1-1 never comes up. The map's own load (`$82D2`, also `LDA $40 / STA $3E` with `$40` the square the Kong stands on) is never written, and what is running is ours only when the entrance it dispatches is the stage's and a load has run since the last start -- the world map runs the same `$9723` (`$81F0 = {$82D2, $9723}`), so a stage that has to be started again is started from the map's frames after 90 of them (the map's init is still running under the frame routine when it first appears, and it replaces `$0508` on the way), and a start the game replaces instead of calling is asked for again 45 fields later -- the "a start is in flight" flag is spent only when nothing is owed. A stage that has to be started again (a game over, a load the game throws away) is started on the first field outside the level set when there is one; DKC's own return to the map does not complete in this host (the game drops into its sound-engine handshake on `$2140` and then an IRQ storm), so the exit sequence is never waited for. In the module's own multi-stage mode that sequence is left twelve fields after a clear, while the exit animation is still playing and before the handshake begins. Every start re-arms the game's clear flag (`$057D` bit 4) the way the game does on the way into a level -- `$80CF21` is `TRB #$0010` -- because a stage taken over the exit sequence never passes through that door: the bit the exit door set would still be standing when the next level starts, and since a clear is only read once the bit is clear, the stage the run was moved into could never be completed. |
| Super Mario World (USA) | Hosted: one room per stage through the overworld's own position table, and a clear is read from `$1493`/`$0DD5` in the field the level leaves (modes `$14`, `$0C`, `$0D`; never on the map). Midway points are not clears. The room is drawn from the 61-room pool by the level's `difficulty` (1..10, world order) against a ramp that asks for 1 on the first stage and 10 on the last, so a run opens on the easy end and finishes on the hard end; the draw is weighted rather than filtered, and a level still only plays once until the pool is empty. See `docs/SNES_PORT_STATUS.md` for the slices behind each rule. |
| Super Metroid (USA/Europe VC image) | No SNES RAM completion detector or randomized start is integrated; room/door transitions are routine gameplay. Manual acknowledgement only. |
- Library filters cover genre, console, publisher, series, release-year range, minimum reference stars, native-build status, and run-pool state. Genre tags include sidescroller, platformer, beat ’em up, metroidvania, action-adventure, RPG, adventure, puzzle, and puzzle-adventure, plus arcade/action/maze/strategy. Filters only change row visibility; **USE** checkboxes decide run inclusion, and the checkbox in the **USE** header toggles only installed games visible under the current filters. Run-pool checkbox choices are saved. Sorting is a separate control: reorder the complete library by title, publisher, console, series, release year, stars, run weight, or build status, ascending or descending. Sorting never hides games or changes roulette selection order. The 22 supported NES ROMs match the racing/sports/boxing/arcade/action/maze/platformer/side-scroller/puzzle/strategy/beat ’em up/run-and-gun/adventure tags; three SNES entries add action/platformer/adventure. Release years mean the first console release year; stars are reference difficulty, not roulette odds. SNES builds are an experimental generic SNESRecomp path with manual clears and no roulette controls/checkpoints.
- ROMs, built executables, and settings are kept in per-user app-data directories.

## Manual game issue reports

### Self-test and run verdicts

The **⋯** menu beside BUILD NATIVE carries **SELF-TEST 30 S…**. It runs the
game's own compiled runner with the runner's diagnostics on, shows what the
guest did while it ran, and writes the same verdict to that session's support
log. It needs a current build, because it runs the binary rather than
generating one, and it is hands-off: a game that waits for input sits on its
title screen, which still separates "boots and runs" from the failure modes
below.

A SNES game gets three passes of twenty seconds, because a build can be healthy
and still fail. The first is the default configuration; the second turns off
access-exact SPC timing (`SNESRECOMP_SPC_ACCESS_CYCLES=0`) and the third moves
the sound CPU onto the master-clock timeline
(`SNESRECOMP_APU_MASTER_CLOCK=1`). Both switches change how the two processors
see each other's ports, which is the shape a chip-to-chip handshake fault takes:
a title that uploads a sound driver and then waits forever for a byte the SPC
has already written looks identical to one whose driver never started, and three
passes separate them in one action.

### The port-write anchor the sound CPU needs

`apu_runToGuestCycle()` can only move the SPC if `apu_schedulePortWrite()` has
established the guest-cycle to SPC-cycle anchor first. A port write that applies
the latch directly, without scheduling it, leaves that anchor unset, and then
every read sync returns immediately: the SPC advances only on the coarse
per-frame catch-up and falls further behind guest time every second. The
`[apu_lag]` meter measures exactly that, and TMNT IV's per-byte IPL handshake
answers later and later until the upload never finishes.

So a write schedules at the guest cycle that made it and then runs the SPC to
that cycle, which keeps the anchor and makes the latch visible at the write's
own cycle. With the anchor in place the lag stops growing and settles at one
fixed offset (about one field of SPC cycles, from the per-frame rebasing clamp):
`lag_now` pinned at 15626 across 114688 writes is the healthy shape, and a
climbing `lag_worst` is the fault this patch exists for. `[apu_hs]` carries `y=` on both sides of a handshake -- the index the
boot ROM will accept next beside the byte the CPU just wrote -- so a lost byte
is visible on the line that lost it instead of in a stall minutes later.

### Interrupts nest, and TMNT IV needs them to

The frame driver keeps one record per suspended interrupt handler, and a
handler paused at its field slice no longer blocks the next vblank: the NMI is
delivered on top of it, as the console does, because the I flag does not mask
NMI (only NMITIMEN does). This is not a special case for one game. TMNT IV at
`$008174` writes `$01` to `$003C` and takes its long NMI path; that path reaches
`$008324`, writes `$80` to the same word and spins:

```
$008331 AD 3C 00  LDA $003C
$008334 30 FB     BMI $008331
```

The word is only cleared by the *next* vblank's NMI, which finds it busy, runs
the short service path and RTIs into the older handler. A driver with a single
record can only continue the spin, which is why a run could sit in that handler
with `nmi=0`, `hresume=60 hslice=60`, and a frozen picture.

`hnested` counts the second deliveries in the window, `hnestret` the ones that
returned into the older handler, and `depth` how many outer records are held
(capped at four). A run that still freezes with `hnested=60 hnestret=60` is
waiting on something that is not the vblank NMI.

### The token is what the guest compares, not what it keeps

A stalled upload ends in a poll such as TMNT IV's at `$009F21`:

```
$009F21 CD 40 21  CMP $2140
$009F24 D0 FB     BNE $009F21
$009F26 60        RTS
```

`CMP $2140` compares the accumulator with the port, so the awaited byte is A, not
the direct-page word the loader also keeps beside the call. Reading the direct
page instead reports a plausible token that the guest may not be comparing at
all. The spin report prints both, plus `a_seen`: if the poll has already returned
A and the loop still spins, the guest is not comparing A, and the 64-byte code
window (with the poll marked `*`) is the only thing that can say what it does
compare.

### A crash and a hang look the same on a screenshot

TMNT IV's frozen bars are not a wait. The guest executes at `$84:5406` — bank
`$84`, address `$5406`, which on a LoROM cartridge is not memory at all — reads
open bus (`$00`, BRK) and is gone. Every subsequent trace is a record of the
wreckage, so the off-rails check runs before every other reading and the verdict
says `GUEST WENT OFF THE RAILS` first. The check is one comparison per
interpreted instruction; `s_rr_from` keeps the preceding instruction so the
landing site and the jump that made it appear on one line.

### A moving counter is not a stuck handshake

The verdict distinguishes two faults that used to read the same. `[apu_spin]`
carries the boot ROM's transfer index `spc_y` at every report, and if it moves
between reports the bytes *are* reaching the SPC: the transfer is running, it
just never finishes, and the report says `SOUND UPLOAD NOT FINISHING` with the
index range. If it never moves, the handshake itself is stuck and the report
says `SOUND HANDSHAKE STALLED`. TMNT IV's log is the first kind: 33,146 port-0
writes against 139,180 SPC reads of the same port with the index running
`$01 -> $2D -> $72`, so no byte is being lost -- the question moved to why the
guest keeps sending.

### Reading a sound-handshake log

Everything below is written automatically in a verbose run; nothing has to be
turned on per case.

| Line | What it answers |
|---|---|
| `[apu_hs] cpu>spc p0=$CC` | The CPU wrote a port, with the queue depth at that moment. Consecutive repeats are folded. |
| `[apu_hs] spc>cpu p0=$AA pc=$FFE2` | The sound CPU wrote a port, and the instruction that did it. |
| `[apu_hs] spc< p0=$02` | The sound CPU read the CPU's latch. |
| `[apu_hs] totals: … cpu_w=… spc_r=…` | Per port: bytes the CPU wrote versus times the SPC read. Equal means delivery is intact. |
| `[apu_hs] cpu>spc p2=… p3=…` | Writes to the boot ROM's block address, which is how a transfer is *ended* and how the uploaded code is entered. These escape the trace cap: three in a whole run is normal, a fourth is a restart. |
| `[apu_lag] writes=… lag_now=… lag_worst=…` | How far behind guest time the sound CPU is when a write lands. Growing means it cannot keep up. |
| `[spc_hist] $05B3=… $FFE2=…` | Where the sound CPU spends its opcodes since the previous dump. Names the loop that owns it: driver, receive loop or boot ROM. |
| `[spc_pc] apu_spin …` | The 16 program counters before a stall, with both latches and the boot ROM's transfer base pointer. |
| `[spc_jmp] from=… target=…` | Every indirect jump, since that is the only way the boot ROM's entry comes back. |
| `[apu_ring] …` | The last 256 port events before a stall, oldest first. |
| `[apu_spin] … a=$… a_seen=…` | The guest's own registers at the poll. A is the byte `CMP $2140` actually compares, so it names the token; `a_seen` says whether the poll has already returned A (0 means the token never arrived, 1 means it did and the guest is comparing something else). |
| `[brk] architectural BRK at $84:5406` | The guest executed a BRK. In an unmapped bank every fetch reads open bus, which is `$00`, so this line is usually the *consequence* of a bad jump rather than a real BRK. |
| `[off_rails] executing at $… after $…` | The first instructions executed where no memory is mapped, with the instruction that jumped there. This is the line that names a crash site instead of its symptom. |
| `[apu_loader] src=$… len=$… idx=$… left=$…` | The uploader's own words: source bank/address, block length, read index, bytes left, the counter it sends on port 0 and the base it will send next. `left` reaching zero is a block that ends; a length that is never reached while `idx` keeps marching is one huge block. |
| `[apu_spin_code] from=$… poll_at=+$20` | 64 bytes of the guest's code with the polled instruction marked `*`, 32 bytes of run-up included, so the loop that feeds the poll is in the same window. Followed by 16 bytes of its direct page. |
| `hnested=… hnestret=… depth=…` | How many fields pushed a second interrupt frame above a suspended handler, how many of those returned into the older handler, and how many outer records are still held. |
| `[interrupt_nest] return resume=… depth=…` | A nested delivery reached its RTI and control went back into the older handler. |

The framework also writes the handshake itself to the log, in order, from
power-on: `[apu_hs]` lines record one line per change on either side — the IPL
boot count, CPU→SPC writes, SPC→CPU writes with the SPC program counter that
made them, and the SPC reading the CPU's latch. Consecutive repeats are folded
and the trace is capped at 600 lines, so a latch polled 32,000 times costs one
line. A second `[apu_hs] spc wrote $AA again` means the boot ROM ran from its
entry again — not a reset, since the boot count is on the first line — and the
`[spc_pc]` block that follows names the programme counters that led there, with
the transfer base pointer (`base=$____`) the boot ROM jumps through. `[spc_pc]`
read the boot ROM instead of the zeroed work RAM under it since 0.14.93, and
`[spc_jmp]` names every `JMP [$abs+X]` with its pointer, index and target, since
that instruction is the only way the boot ROM's entry comes back.

Each `[apu_hs] totals` line ends with what each side actually saw: how many
bytes the CPU wrote and how many the SPC read, per port. A handshake that stalls
with more writes than reads is a lost-write fault; equal counts mean both sides
saw everything and the disagreement is in the protocol, not the delivery. The
echo in the boot ROM's transfer loop writes `$AA` as a byte index (170), so only
a `$AA` written from the boot ROM's own entry counts as a re-entry.

The verdict is computed from the framework's own traces — the
`[heartbeat]` window the runner prints every 60 fields, `[apu_spin]` when the
guest polls the sound CPU without an answer, and `[frame-pixels]` whenever a
field is presented:

| Verdict | Meaning |
|---|---|
| `OFF THE RAILS` | The guest executed from `$7E`/`$7F` — recompiled code left its own text and ran data. |
| `STUCK` | An interrupt handler never returned, or no NMI was delivered in any window. |
| `FROZEN PICTURE` | The guest runs but presents the same field hash every time. |
| `SOUND HANDSHAKE STALLED` | The guest is polling `$2140` for a byte the sound CPU never wrote; the line names the byte it expects, the byte it reads and where the SPC is, so `$FFC0`–`$FFFF` (IPL ROM) means no driver of the guest's ever started. |
| `NO HEARTBEAT` | The runner produced no field window at all: it did not boot, or the run was too short. |
| `HEALTHY` | Own code, interrupts delivered, new fields presented. |

### APU port writes are lock-stepped (0.14.96)

A port write takes effect only once the sound CPU has run to the guest cycle
that wrote it: the runner syncs the APU forward, then applies the byte. Reads
already worked this way. Without it the CPU can stream a sound driver through a
one-byte latch faster than the SPC samples it, so the boot ROM's transfer loop
sees an index it never echoed and a per-byte handshake desyncs permanently —
which looks exactly like "the game shows some text and freezes". The evidence
that named it: `[apu_hs] totals` showed 517 CPU writes against 518 SPC reads (so
nothing was lost) while the guest polled `$2140` for a driver reply that could
never arrive and both sides waited on `$2143`.

### A store that survives one field proves nothing (0.14.105)

A host hook runs between fields; the guest writes in the middle of one. Substituting
a guest variable from the host therefore has to be a standing rule, not a one-shot
store. Revision `rr-tmnt4-stage-22` wrote the drawn TMNT IV stage over `$7E:1782`
and stopped as soon as it read its own value back — and the title screen holds
zero, so that happened at field 3, a twentieth of a second after boot and long
before the player pressed Start. The guest's own new-game `STZ` then ran, put the
index back to zero, and nothing replaced it: the run played stage 1 while its log
said the stage was settled at field 3.

The rule now: re-apply every field the variable reads the value the guest's start
writes, and report the variable's life (`change` lines) instead of success. A
substitution is confirmed by the value holding for two seconds with no change
*after* the guest's own store, never by a single read-back.

A second lesson sits on top of it, from the run that followed: holding a variable
proves only that nothing else writes it. `$7E:1782` held the drawn stage for a
whole game and the game still played scene 1, because it was a state word that
merely looked like the stage — a table of ten entries indexed by it, a store of
zero at start. The identifier that actually decided the level was `$7E:1786`,
found by reading the routine that advances the game (`INC $1786`) and the code
that turns it into the scene's record (`LDA $1786 / STA $82 / LDA table,Y`).
Pick the variable from the instruction that *advances* the game, not from one
that is merely convenient to observe.

And a third, from the release after that: **a host hook between fields cannot
substitute anything the guest consumes in the same frame.** Guest WRAM stores in
this framework go through `cpu_write8`/`cpu_write16`, which write `cpu->ram`
directly and never call `snes_write` — so the framework's WRAM store hook fires
only for host writes, and a module in `rr_beat_frame` always sees the previous
frame. When a value is both written and read inside one frame, the substitution
has to happen at the store: `g_rr_host_store_filter` (installed by
`patch_framework_tmnt4_store_filter`) is called from inside `cpu_write8/16` and
returns the value to store. Reach for that seam before concluding a variable is
wrong — three releases blamed the variable first and were wrong to.

Every native stage writes the same `[triage]` block to the log when the game
exits, so a support log answers the question without anyone reading 7,000
register lines.

To prepare a report after manually trying a game, open that game's **⋯** menu beside BUILD NATIVE and choose **REPORT GAME ISSUE…**. The separate window has checklists for 18 manual test areas and 25 possible symptoms (boot/menu, graphics, audio, controls, gameplay, level selection, saves/pause, performance, crashes, build/launcher integration, and more), plus mode/level, reproducibility, and free-text reproduction details. Retro Roulette does not launch or automatically test the game from this form.

**GENERATE + COPY REPORT** saves a plain-text report under the per-user `diagnostic-reports` folder and copies it to the clipboard so you can paste it into a message. **SAVE AS…** writes a copy wherever you choose. The report includes your selected checklist, notes, app and operating-system versions, the supported ROM fingerprint, and native-build availability/fingerprint. It never includes the ROM image, executable, save data, or screenshots. Review your notes before sharing; they may contain information you entered yourself.

## NESRecomp integration and compatibility

The app uses the pinned NESRecomp submodule's own `runner/cyc/project` CMake entry point rather than just running the standalone code generator. That entry point builds the host compiler, translates a user-selected ROM, links the generated code with the NES runtime, and produces a native game executable. See upstream [cycle backend project instructions](https://github.com/mstan/nesrecomp/blob/master/runner/cyc/PROJECTS.md), [mapper support](https://github.com/mstan/nesrecomp#mapper-support), and [license](https://github.com/mstan/nesrecomp/blob/master/LICENSE).

Pac-Man is useful for difficulty progression, but it does **not** provide a different maze layout for every level: its level counter changes difficulty, ghost behavior, and fruit progression while using the same basic maze. The catalogued dump exposes the level at CPU RAM `$0068`; Retro Roulette holds that byte at the roulette level’s zero-based selection through the local debug interface. To skip the title wait without synthesizing input, the launcher verifies the original ROM hash, makes a user-data copy, and redirects the title-loop jump at file offset `$0501` (`JMP $C250`) to the ROM’s existing `$C4FD` Start-transition path. The ROM’s natural reset and initialization still run first; its original image is left untouched. An input-free headless run showed READY at frame 400 and an active maze/game scene by frame 850, with demo flag `$0048=00`; this verifies the startup bypass but is not a claim of full-playthrough testing. See the [Pac-Man NES RAM map](https://datacrystal.tcrf.net/wiki/Pac-Man_(NES,_Famicom_Disk_System)/RAM_map).

The exact supported Yoshi’s Cookie ROM exposes round `$040B`, stage `$040C`, and paired mode/transition bytes `$03D9/$03DA`. For every roulette level, the seeded planner independently samples a round/stage from all 100 combinations, using a soft probability bias toward later combinations as the run progresses rather than unlocking them linearly. Because the game resets these bytes during its natural boot path, the launcher holds the selected values from connection and confirms them by readback. After the title finishes initializing, paired RAM writes advance the mode/transition bytes (`$03D9/$03DA`) from the title state through the one-player setup and push-Start state (`$14`) into gameplay (`$02`), without touching controller input. The SDL runner keeps its window visible but holds the last complete title frame during those transitions, then resumes presentation after the selected-stage start screen is confirmed and has had time to settle. It releases the selection holds after confirming play. Exact-ROM headless runs confirmed Round 08 / Stage 07 survives startup and appears in the active game. See the [Yoshi’s Cookie NES RAM map](https://datacrystal.tcrf.net/wiki/Yoshi%27s_Cookie_(NES)/RAM_map).

**Wario's Woods: what is verified about the addresses.** Disassembling the
catalogued ROM confirms the mechanism rather than assuming it. `$6291` is
referenced 25 times, and the game itself executes `inc $6291` -- that increment
is the progression the clear detector watches. `$6292` is dispatched through a
jump table of 16-bit pointers at `$8015` indexed by `asl a`/`tay`, so it is
bounded: the launcher's values `04`, `07` and `17` are all in range, and `$17`'s
handler (`$8CC9`) writes `$70DE` and then `inc $6292` itself. `$6291` and `$6292`
sit in cartridge PRG-RAM, not internal RAM: this ROM's iNES header does *not*
declare PRG-RAM (flags6 bit 1 is clear), but the runner allocates it from the
mapper table (`{ 4, "MMC3", 1, 1 }`, final field `wram = 1`), so `read_ram` and
`cheat POKE` both reach it. The pokes are also applied on every frame --
`cyc_cheat_frame()` runs immediately before `cyc_run_frame()` -- so a value the
game writes back is restored within one frame, which is what makes a hold work.

Because every one of those writes is a request the game or the runner can
refuse, the launcher now reads the reply to each control command instead of
firing and forgetting: a refusal is logged with the runner's own reason, and the
runner is pinged at launch so an unresponsive channel cannot masquerade as
broken per-game logic.

Wario’s Woods supports randomized round starts on the exact catalogued US ROM. Holding `$6291` through the normal menu/startup path selects the corresponding zero-based round byte; sample rounds 1, 2, 5, 100, and 104 were confirmed in headless runs, including both boundaries. The launcher instead reads the original title/round-selection state at `$6292` and advances it with RAM writes (`$04`, `$07`, then `$17`) to enter Round Game; the selected value in `$6291` remains held throughout initialization. It releases that hold when the game reaches active state `$00`. No controller buttons or timed input route are used, so normal controller input remains available. The community [practice hack](https://github.com/SBDWolf/Warios-Woods-NES-Practice-Hack) was a research lead, not a dependency.

The Dr. Mario integration targets only the catalogued European dump (full-file SHA-1 above). I assembled the region-specific [Dr. Mario disassembly](https://github.com/Nostaljipi/dr-mario-disassembly) in its EU configuration and confirmed its complete output matches that ROM byte-for-byte. The verified option values are `$0316` (virus level 0–20) and `$030B` (pill fall speed: `0=LOW`, `1=MED`, `2=HI`, configurable per-title via **Game Options** and held alongside `$0316` until frame 100); the private runtime patch at file offset `$1923` replaces the title loop's start-button test/back edge with the game's own mode-state increments, reaching its normal level-init path without modifying controller state. Input-free CYC runs confirmed displayed levels 0, 5, and 20 with the corresponding 4, 24, and 84 viruses, and confirmed that releasing the RAM hold after frame 100 preserves the selected level. This validates startup and the range boundaries, not full-game completion.

Super Mario Bros. targets only the catalogued 40,976-byte Europe alternate-1 image (full-file SHA-1 above). Its verified private patch at file offset `$025F` sets A to zero and jumps from the title-menu input check to the original new-game routine at `$82D8`, so the game's own initialization still runs and a held controller cannot select the continue-world path. A startup schedule holds the chosen zero-based world at `$075F`, area at `$0760`, and displayed level at `$075C` through initialization, then releases those RAM holds after 120 frames. The planner maps levels 0–31 to World 1-1 through 8-4 and biases later selections as the run progresses. This automated title/world-level path is specific to the exact catalogued image; the user's original ROM remains unchanged. Completion monitoring reads world `$075F`, displayed stage `$075C`, and operation mode `$0770` (area selection is stored separately at `$0760`); see the [Super Mario Bros. NES RAM map](https://datacrystal.tcrf.net/wiki/Super_Mario_Bros./RAM_map).

The catalog additions from the repository are Metroid (Europe, mapper 1), Mike Tyson’s Punch-Out!! (Europe PRG 1, mapper 9), Teenage Mutant Hero Turtles (Europe, mapper 1), and Zelda II (Europe PRG 2, mapper 1). Each unmodified exact dump passed a NESRecomp headless build. Metroid’s patch at file offset `$D3D` forces the `InArea` initialization value; Norfair was confirmed. Punch-Out’s patch at `$1AAFD` is implemented with an exact-byte check, but the patched ROM has not been recompiled or runtime-verified; opponent-specific starts remain experimental. Both patches are designed to use exact-ROM private copies and build/cache a native variant for the selected planner value. The US Ghosts’n Goblins runtime stage byte has been checked in native headless startup runs; the Europe revision has been removed from the catalog for now. Teenage Mutant Hero Turtles was manually started through its first map selection into Area 1 gameplay, but planner-selected stages and the launcher’s generated sequence are unverified. Zelda II’s manually tested registration sequence entered `AAA` and started North Palace. The new launcher schedule, save-file location/detection, and later palace selection remain unverified. These are headless startup checks, not full-game completion or physical controller testing.

## SNESRecomp hosted titles (Arkanoid, Bust-A-Move, Contra III, DKC2/3, Mega Man 7/X/X2/X3)

- **Arkanoid: Doh It Again (USA)** (`RR_ARKANOID_TARGET_STAGE` `00..62` hex, 99 rounds): `patch_framework_new_snes_host()` pulses Start past title/demo (`$0116 == 0 && ($0A83 != 0 || $1808 == 1)`), intercepts the 1P start write to `$0154` (`(saw_title || $0A83 != 0) && $0116 == 0 && $0158 == 0`), arms during active round play (`($0160 > 0 || $010C == 1) && $0164/$0165 == 0` for 30+ fields), and emits `[rr_ark] level_complete` when `$0154 == target + 1` with `$0164/$0165 == 0`.
- **Bust-A-Move (USA)** (`RR_BAM_TARGET_STAGE` `01..64` hex, 100 rounds): `patch_framework_new_snes_host()` pulses Start through the 1P Puzzle mode menu, intercepts the 1P Puzzle round init write to `$0992` (`$0A6E == 0 && $0A46 == 4 && $0824 == 0`), arms on active play (`$0A6E == 0 && $0824 == 0 && ($0839 & 0x80) == 0 && $0992 == target`), and emits `[rr_bam] level_complete` on `($0839 & 0x80) != 0` or `$0992 == target + 1` in active 1P mode.
- **Contra III: The Alien Wars (USA)** (`RR_C3_TARGET_STAGE` `1..6` dec, 6 stages): `patch_framework_new_snes_host()` pulses Start past the Konami/title flow, intercepts the new-game stage write to `$0086` (`$0032 == 0x06`), arms during active gameplay (`$0032 == 0x08 && $0086 == target`, or `$0032 == 0x09` stage-clear transition), and emits `[rr_c3] level_complete` when `$0032` transitions out of `0x09` to `0x0A` (stage intro), `0x0E` (ending), or `0x08` on final stage 6.
- **Donkey Kong Country 2: Diddy’s Kong Quest (USA Rev 1)** (`RR_DKC2_TARGET_STAGE` hex ID across 46 main + boss stages): `patch_framework_new_snes_host()` pulses Start past the Rareware/title/save screens into world map, intercepts `$08A8` at `$35:D47C` to set `$00D3 = target` and `$00D4 = 0`, arms when `$00D3 == target && $08A8 == target && $0591 != 0`, and emits `[rr_dkc2] level_complete` on clear write `$06D7` at `$3B:C112` when `$059D != 0xFF`.
- **Donkey Kong Country 3: Dixie Kong’s Double Trouble! (USA)** (`RR_DKC3_TARGET_STAGE` hex ID across 48 main + boss stages): `patch_framework_new_snes_host()` pulses Start/A/B past the intro/file-select/Wrinkly dialog to Lake Orangatanga, intercepts `$004B` (`0x83` at `$00:838B` with `$004A == 0x62 && $00C0 == 0x01`) to warp `$00C0 = target`, arms on `$00C0 == target && ($004A == 0x2B || $004A == 0x48) && $195B == 0 && $195C == 0`, and emits `[rr_dkc3] level_complete` on `$05E7` (`$3B:A358`) or `$0655` (`$3B:A3A6`).
- **Mega Man 7 (USA)** (`RR_MM7_TARGET_STAGE` `00..0D` hex, 14 stages): `patch_framework_new_snes_host()` pulses Start past title/intro/stage-select, intercepts `$0B73` at `$40:0C54` to load the target stage, arms on `$00DF == 0x06 && $00E0 == 0x02 && $0B73 == target && $0C2E > 0`, and emits `[rr_mm7] level_complete` on the ROM clear writes at `$40:0DA8`/`$40:0DCD`/`$40:0DD7`/`$40:0DFC`.
- **Mega Man X (USA Rev 1)** (`RR_MMX_TARGET_STAGE` `00..0C` hex, 13 stages): `patch_framework_new_snes_host()` pulses Start past title/stage-select, intercepts `$1F7A` at `$00:9567`, arms on `$00D1 == 0x02 && $00D2 == 0x04 && $00D3 == 0x04 && $1F7A == target`, and emits `[rr_mmx] level_complete` on `$00D3 = 0x0A` (`$00:9AF6`/`$00:9B88`) or `$1F82` (`$00:9B9C`).
- **Mega Man X2 (USA)** (`RR_MMX2_TARGET_STAGE` `00..0C` hex, 13 stages): `patch_framework_new_snes_host()` pulses Start past title/intro/stage-select, intercepts `$1FAD` at `$00:96D6`, arms on `$00D1 == 0x04 && $00D2 == 0x04 && $1FAD == target`, and emits `[rr_mmx2] level_complete` on `$00D2 = 0x0A` (`$00:9A08`) or `$1FB5` (`$00:9A36`).
- **Mega Man X3 (USA)** (`RR_MMX3_TARGET_STAGE` `00..0E` hex, 15 stages): `patch_framework_new_snes_host()` pulses Start past title/intro/stage-select, intercepts `$1FAE` at `$00:9A21`, arms on `$00D1 == 0x04 && $00D2 == 0x04 && $1FAE == target`, and emits `[rr_mmx3] level_complete` on `$00D2 = 0x0A` (`$00:9D74`) or `$1FB6` (`$00:9DA2`).
- **The Jungle Book (USA)** (`RR_JB_TARGET_STAGE` `00..0A` hex, 11 main levels): `patch_framework_new_snes_host()` pulses A/Start past title/menu, warps `$014F` via both the WRAM store filter (`$00:E2BD`/`$00:E5F2`/`$00:E5FF`) and pre-opcode hook at `$00:80B0`, arms on `$010F == 0x00`, and emits `[rr_jb] level_complete` on the level-advance `$015E` store at `$00:F185`/`$00:F34F`.
- **Kirby Super Star (USA)** (`RR_KSS_TARGET_STAGE` `(sub<<4)|(lvl<<1)|room` hex, 31 stages across Spring Breeze, Dyna Blade, Gourmet Race, Great Cave Offensive, Revenge of Meta Knight, and Milky Way Wishes): enables `RtlApuUseMasterClock(true, 10000)` for SA-1 SPC handshake compatibility, installs `sa1_set_observer` to write SA-1 I-RAM `$32EA/$32EC/$32EE/$32F2` at `$00:C653`/`$00:C1D8`, arms on BW-RAM `$7390 == 0x03`, and emits `[rr_kss] level_complete` at `$00:C3A8`/`$00:C49A`.
- **Kirby’s Dream Course (USA)** (`RR_KDC_TARGET_STAGE` `00..7F` hex, 128 holes across Courses 1–8 and Extra Courses 1–8): pre-opcode hooks skip the menu at `$80:F0FF` -> `$80:F1DB`, populate course/hole/extra at `$80:F1DF` and `$80:C168`, arm while `$00C2 != 0`, and emit `[rr_kdc] level_complete` on hole clear at `$80:F4C4` / `$80:F4F0`.
- **Super Castlevania IV (USA)** (`RR_SCIV_TARGET_STAGE` `00..43` hex block ID, 12 stage/boss blocks across Stages 1–11 + Dracula): pulses Start into a new game, intercepts `STZ $86` at `$00:94D5`, arms on `$0070 == 0x06`, and emits `[rr_sciv] level_complete` when `$0070` receives `0x0B` at `$02:BB69`/`$04:E813`/`$05:FF43`/`$06:C19A`.
- **Super Ghouls ’N Ghosts (USA)** (`RR_SGNG_TARGET_STAGE` `00..03, 06..09` hex, 8 stages; `09` sets Loop 2 `$0291 = 1`): pulses Start past title, intercepts `STZ $028D` at `$01:AADE`, arms on `$0278 == 0x04`, and emits `[rr_sgng] level_complete` on clear `STA $0278` writes at `$01:DC08`/`$03:9DC4`/`$03:D095`.
- **Super Mario All-Stars (USA)** (`RR_SMAS_TARGET_STAGE` `00..AC` hex, 173 stages across SMB1 1-1..8-4, Lost Levels 1-1..D-4, SMB2 1-1..7-2, and SMB3 W1..W8 ground map stages + fortresses): drives PPU-verified title/carousel navigation via `$7FFF00`, warps SMB1/LL (`$075F`/`$075C`/`$0760`/`$0750`), SMB2 (`$0533`/`$0635`), or SMB3 world map (`$0727` + `$2000` metatile lookup into `$0043/$0045/$0047`), and emits `[rr_smas] level_complete` on per-game clear signals.
