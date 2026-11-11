#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rr {
struct Game {
    std::string id;
    std::string title;
    std::string console = "NES";
    int difficulty = 1;
    std::string romPath;
    std::string executablePath;
};

struct Stage {
    std::size_t gameIndex = 0;
    int number = 0;
    int pressure = 1;
    // Pac-Man's in-ROM level counter (zero-based); -1 for other titles.
    int gameLevel = -1;
};

std::vector<Stage> makeRun(const std::vector<Game>& games,
                           const std::vector<std::size_t>& eligible,
                           int goal,
                           const std::string& seed);
std::uint32_t seedValue(const std::string& seed);

// Best-effort title/menu actions for the supported games, in emulated frames.
// The launcher sends these through NESRecomp's local debug action interface so
// they compose with physical keyboard/controller input.
std::string startupInputScriptForGame(const std::string& gameTitle);
} // namespace rr
