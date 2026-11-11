#include "roulette_core.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>

namespace rr {
std::uint32_t seedValue(const std::string& seed) {
    std::uint32_t value = 2166136261u;
    for (const unsigned char c : seed) {
        value ^= c;
        value *= 16777619u;
    }
    return value;
}

std::vector<Stage> makeRun(const std::vector<Game>& games,
                           const std::vector<std::size_t>& eligible,
                           int goal,
                           const std::string& seed) {
    if (eligible.empty()) throw std::invalid_argument("Select at least one game.");
    goal = std::clamp(goal, 1, 1000);
    int hardest = 1;
    for (const auto index : eligible) {
        if (index >= games.size()) throw std::out_of_range("Game selection is invalid.");
        hardest = std::max(hardest, std::clamp(games[index].difficulty, 1, 5));
    }

    std::mt19937 rng(seedValue(seed));
    std::vector<Stage> result;
    result.reserve(static_cast<std::size_t>(goal));
    for (int i = 0; i < goal; ++i) {
        const double progress = goal == 1 ? 1.0 : static_cast<double>(i) / (goal - 1);
        const double target = 1.0 + progress * (hardest - 1);
        std::vector<std::size_t> candidates;
        const bool hasAlternative = i > 0 && std::any_of(eligible.begin(), eligible.end(), [&](std::size_t index) {
            return index != result.back().gameIndex;
        });
        for (const auto index : eligible) {
            if (!hasAlternative || index != result.back().gameIndex) candidates.push_back(index);
        }

        std::vector<double> weights;
        weights.reserve(candidates.size());
        for (const auto index : candidates) {
            const int rating = std::clamp(games[index].difficulty, 1, 5);
            weights.push_back(std::exp(-std::abs(rating - target) * 1.4));
        }
        std::discrete_distribution<std::size_t> choose(weights.begin(), weights.end());
        const auto gameIndex = candidates[choose(rng)];
        const int gameLevel = games[gameIndex].title == "Pac-Man"
            ? std::min(static_cast<int>(i), 254) : -1;
        result.push_back({gameIndex, i + 1,
                          std::clamp(static_cast<int>(std::ceil(1.0 + progress * 4.0)), 1, 5),
                          gameLevel});
    }
    return result;
}

std::string startupInputScriptForGame(const std::string& gameTitle) {
    // Short, finite actions only; routed through the runner's action API so
    // player input remains independent and normal controls stay responsive.
    if (gameTitle == "Pac-Man") return "90 start\n180 a\n240 start\n";
    if (gameTitle == "Yoshi’s Cookie") return "90 start\n180 a\n";
    if (gameTitle == "Wario’s Woods") return "90 start\n180 a\n";
    return {};
}
} // namespace rr
