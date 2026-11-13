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
    int difficulty = 1; // Catalog reference only; not used to select games.
    std::string romPath;
    std::string executablePath;
    std::string buildFlavor;
    int selectionWeight = 100; // Relative chance; 0 disables a selected game.
    std::string publisher = {};
    std::string series = {};
    int releaseYear = 0;
    std::vector<std::string> genres = {};
};

struct Stage {
    std::size_t gameIndex = 0;
    int number = 0;
    int pressure = 1;
    // Zero-based game-specific selection where implemented: Pac-Man, puzzle
    // rounds, SMB world/level, Metroid area, Punch-Out opponent, and the
    // game's built-in level/stage selectors. -1 if a game has no selector.
    int gameLevel = -1;
};

enum class RampStyle { Steady, Gentle, Fast, None };

struct RunSettings {
    RampStyle rampStyle = RampStyle::Steady;
};

std::vector<Stage> makeRun(const std::vector<Game>& games,
                           const std::vector<std::size_t>& eligible,
                           int goal,
                           const std::string& seed,
                           const RunSettings& settings = {});
std::uint32_t seedValue(const std::string& seed);

} // namespace rr
