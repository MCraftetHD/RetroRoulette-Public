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
};

std::vector<Stage> makeRun(const std::vector<Game>& games,
                           const std::vector<std::size_t>& eligible,
                           int goal,
                           const std::string& seed);
std::uint32_t seedValue(const std::string& seed);

// Best-effort startup button schedule for the supported titles. The schedule
// format is accepted by NESRecomp's --window-input option.
std::string startupInputScriptForGame(const std::string& gameTitle);
} // namespace rr
