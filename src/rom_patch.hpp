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
// Select a start area in the exact supported European Metroid image by
// changing the verified InArea initialization immediate in a private copy.
bool applyMetroidAreaStartupPatch(std::vector<std::uint8_t>& rom, int areaCode);
// Force the selected opponent index in the exact European PRG-1 Punch-Out
// fight initializer; the game's own opponent table loads the matching data.
bool applyPunchOutOpponentStartupPatch(std::vector<std::uint8_t>& rom, int opponent);
} // namespace rr
