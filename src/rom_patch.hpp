#pragma once

#include <cstdint>
#include <vector>

namespace rr {
// Redirect the exact supported Pac-Man ROM's title-loop jump to its existing
// start-transition path. This never modifies the user's original ROM.
bool applyPacmanStartupPatch(std::vector<std::uint8_t>& rom);
} // namespace rr
