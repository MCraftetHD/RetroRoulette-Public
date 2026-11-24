# Blind Seed Sharing Guide

A `.rrseed` file lets a sender define a reproducible roulette run and lets a recipient start that same run without the launcher showing the upcoming game order. The file is a small run recipe; it does **not** contain ROMs or game executables.

## Before you begin

- Both players need a Retro Roulette version that supports the seed-file format and all games in the file.
- Each player must have a legal copy of every exact supported ROM in the seed and a current **BUILD NATIVE** result for each one.
- Do not send ROMs with the seed file. Each player obtains/imports their own files.
- A blind seed is not encrypted. “Blind” means the app's run panel does not display the seed or preview the upcoming game order; someone who inspects the file or calculates the run can still work it out.

## Sender: share a code or `.rrseed` file

1. Open Retro Roulette and import/build the games you want to make eligible. Only checked games with a positive weight are included in the shared pool; 0% games are left out.
2. Select the games using the library checkboxes. The visible table order is saved and is part of reproducing the same run.
3. Set the run length, shared starting hearts, ramp pace, and relative weights. These settings are copied into the shared seed, so the recipient does not use their personal settings for this run.
4. Enter the seed in **RUN SEED OR SHARE CODE** or generate one with the dice button.
5. Choose **SHARE SEED…**, toggle **Blind mode** if you want to hide the seed and game list during the run, then click **COPY SHARE CODE** (`RR1-…`) or **SAVE .RRSEED FILE…**.

Both formats record the seed, blind toggle, and settings plus the ordered fingerprints and weights of the eligible ROMs. Neither contains any game ROM data, save data, native executable, or personal file paths.

## Recipient: check and start the run

1. Obtain your own copies of the exact ROM revisions required by the sender. Import each one with **ADD ROMS**; the supported-ROM hash check will confirm the revision.
2. Build or refresh a native runner for every required game with **BUILD** / **REBUILD**. Shared seeds intentionally cannot make a runner or ROM appear on your PC.
3. Choose **LOAD SEED…** (or paste an `RR1-…` share code directly into **RUN SEED OR SHARE CODE**), paste the share code or click **OPEN .RRSEED FILE…**, and review the readiness preview.
4. If the preview reports missing ROMs or builds, import/build the listed games and load the seed again. If it reports an unsupported fingerprint or invalid format, ask the sender to generate a new share code or `.rrseed` file from a compatible Retro Roulette version.
5. Once the check passes, click **START SHARED RUN** (or **APPLY TO LAUNCHER** for non-blind seeds to inspect settings first). In Blind mode, the panel shows **BLIND SEED**, not the seed text or an upcoming-game list; each game's identity is revealed as its level starts.

The package's weights apply only to that run; they do not change the recipient's saved library weights or checkbox selection. The recipient can have other games imported—the seed run uses only the fingerprint list in the file.

## What to expect during play

- The run uses the normal shared-heart and manual **Next Game · Level Cleared** controls.
- The current game appears when its level begins; the app does not reveal later picks in advance.
- If a game window closes, use the usual **Reopen Game** control to retry the current level.
- The seed file shares the run configuration, not the results. Players still record or compare their own outcome/time separately if they want to compare runs.

## Troubleshooting

| Message or situation | What to do |
| --- | --- |
| A required game is missing | Import the exact catalogued ROM. Filenames do not identify a match; the file size and SHA-1 must match. |
| A native build is missing/stale | Select **BUILD NATIVE** for that game, wait for success, then reopen the seed file. |
| Unsupported ROM fingerprint | The seed was made for a ROM that this Retro Roulette version does not support. Update the app or ask for a seed made with a supported game pool. |
| Invalid or incomplete seed file | Ask the sender to export again using **SAVE BLIND SEED**; do not edit the file by hand. |
| The runs don't line up | Use the exact same seed file and compatible app/planner version. The package carries the original game order, relative weights, ramp, goal, and starting hearts. Check that the sender did not alter the file after exporting. |
| I want to keep my own game weights | No change is needed: weights in the seed file are copied into temporary run-game copies and do not overwrite library settings. |

For Windows prerequisites and game-building steps, see the [Windows Guide](WINDOWS_GUIDE.md).
