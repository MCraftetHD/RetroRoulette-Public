#pragma once

#include <cstdint>
#include <vector>

namespace rr {
// Redirect the exact supported Pac-Man ROM's title-loop jump to its existing
// start-transition path. This never modifies the user's original ROM.
bool applyPacmanStartupPatch(std::vector<std::uint8_t>& rom);
// On the exact catalogued European Dr. Mario dump, return from the title loop
// directly into the game's normal level-start state without simulating input.
bool applyDrMarioStartupPatch(std::vector<std::uint8_t>& rom);
// On the exact catalogued Super Mario Bros. dump, call the game's own new-game
// start path when its title menu is ready, without simulating controller input.
bool applySuperMarioBrosStartupPatch(std::vector<std::uint8_t>& rom);
bool applyDonkeyKongClassicsHeaderFix(std::vector<std::uint8_t>& rom);
// Read the selected Metroid start area from the startup selector byte at
// $00FC in the exact European image's normal InArea initializer.
bool applyMetroidAreaStartupPatch(std::vector<std::uint8_t>& rom);
// Read the selected opponent from startup selector byte $00FC in the exact
// European PRG-1 Punch-Out fight initializer.
bool applyPunchOutOpponentStartupPatch(std::vector<std::uint8_t>& rom);
// On the exact supported US Ghosts'n Goblins image, source the normal stage
// selector immediate from $00FC so one native build can enter any stage.
bool applyGhostsNGoblinsStageStartupPatch(std::vector<std::uint8_t>& rom);
// On the exact supported US Teenage Mutant Ninja Turtles IV image, patch the
// startup path at $00:A603 so the initial area is derived from $7E:1786 (the
// drawn scene) instead of always incrementing area from 0. The hosted read
// filter answers $1786 reads with the drawn scene index, so area = scene + 1
// and the game loads the drawn scene through its own startup code.
bool applyTmnt4AreaPatch(std::vector<std::uint8_t>& rom);
// On the exact Europe (PRG 2) Zelda II image, fix iNES1 WRAM size (8 KiB so
// CHR bank >= $10 in Palaces 3-6 does not switch WRAM bank), pre-register slot 0
// ("LINK    "), and hook b0:$AA3F to read stage/loadout parameters from
// $06E0..$06FD so one native executable can launch any curated stage.
bool applyZelda2StageStartupPatch(std::vector<std::uint8_t>& rom);
// On the exact USA PRG 1 Kirby's Adventure image, clean-initialize CPU RAM in
// Bank 24 ($18) $A761 (preserving $07C6..$07C9, leaving $00F6=0 to bypass
// first-time tutorial popups, and re-initializing the sound driver via $F804),
// bypass the title/file-select loop at Bank 63 $E3EE, wait one clean NMI
// ($C067) so --window-input HOLD bytes $07C6..$07C9 are live, and jump directly
// into the chosen stage via Bank 63 $E452.
bool applyKirbyAdventureStageStartupPatch(std::vector<std::uint8_t>& rom);
// On the exact US Mega Man 1-6 ROMs, skip title/stage-select menus, wait via
// the game's own frame-wait routine until $0180 == $5A, load the chosen stage
// from $0181 (pre-unlocking Robot Master weapons for Fortress stages), and
// launch directly into stage entry (cleaning MM1's DiskDude! iNES header).
bool applyMegaMan1StageStartupPatch(std::vector<std::uint8_t>& rom);
bool applyMegaMan2StageStartupPatch(std::vector<std::uint8_t>& rom);
bool applyMegaMan3StageStartupPatch(std::vector<std::uint8_t>& rom);
bool applyMegaMan4StageStartupPatch(std::vector<std::uint8_t>& rom);
bool applyMegaMan5StageStartupPatch(std::vector<std::uint8_t>& rom);
bool applyMegaMan6StageStartupPatch(std::vector<std::uint8_t>& rom);
} // namespace rr
