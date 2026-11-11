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
    std::string buildFlavor;
};

struct Stage {
    std::size_t gameIndex = 0;
    int number = 0;
    int pressure = 1;
    // Pac-Man's zero-based level or Yoshi's Cookie's zero-based round/stage
    // index (10 rounds x 10 stages); -1 where the original ROM is not mapped.
    int gameLevel = -1;
};

std::vector<Stage> makeRun(const std::vector<Game>& games,
                           const std::vector<std::size_t>& eligible,
                           int goal,
                           const std::string& seed);
std::uint32_t seedValue(const std::string& seed);

} // namespace rr
