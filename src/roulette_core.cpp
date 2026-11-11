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
        int gameLevel = -1;
        if (games[gameIndex].title == "Pac-Man") {
            gameLevel = std::min(static_cast<int>(i), 254);
        } else if (games[gameIndex].title == "Yoshi’s Cookie") {
            // Sample every one of the 100 round/stage combinations at every
            // screen. A broad exponential weight shifts the odds toward later,
            // harder combinations as the run progresses without a linear lock.
            std::vector<double> levelWeights;
            levelWeights.reserve(100);
            const double targetLevel = progress * 99.0;
            for (int level = 0; level < 100; ++level)
                levelWeights.push_back(std::exp(-std::abs(level - targetLevel) / 16.0));
            std::discrete_distribution<int> chooseLevel(levelWeights.begin(), levelWeights.end());
            gameLevel = chooseLevel(rng);
        }
        result.push_back({gameIndex, i + 1,
                          std::clamp(static_cast<int>(std::ceil(1.0 + progress * 4.0)), 1, 5),
                          gameLevel});
    }
    return result;
}

} // namespace rr
