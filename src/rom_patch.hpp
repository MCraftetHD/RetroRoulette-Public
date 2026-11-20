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
// On the exact supported US Teenage Mutant Ninja Turtles IV image, apply the
// Game Genie scene-select enable (26C4-640F): the patched byte is the operand
// of the mode-dispatcher JSL at $00:$A628, retargeting it to the scene-select
// entry so the game's own loader starts an arbitrary scene. The drawn scene is
// delivered through $7E:1786 by the hosted module's read filter.
bool applyTmnt4SceneSelectPatch(std::vector<std::uint8_t>& rom);
} // namespace rr
