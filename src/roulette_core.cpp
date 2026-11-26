#include "roulette_core.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>

namespace rr {
std::optional<int> decodeTetrisLineCount(std::uint8_t lowBcd, std::uint8_t highBcd) {
    const auto decodeByte = [](std::uint8_t value) -> std::optional<int> {
        const int tens = (value >> 4) & 0x0F;
        const int ones = value & 0x0F;
        if (tens > 9 || ones > 9) return std::nullopt;
        return tens * 10 + ones;
    };
    const auto low = decodeByte(lowBcd);
    const auto high = decodeByte(highBcd);
    if (!low || !high) return std::nullopt;
    return *high * 100 + *low;
}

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
                           const std::string& seed,
                           const RunSettings& settings,
                           int extraStages) {
    if (eligible.empty()) throw std::invalid_argument("Select at least one game.");
    goal = std::clamp(goal, 1, 1000);
    const int stageCount = goal + std::clamp(extraStages, 0, 1000);
    for (const auto index : eligible) {
        if (index >= games.size()) throw std::out_of_range("Game selection is invalid.");
    }
    const bool hasWeightedGame = std::any_of(eligible.begin(), eligible.end(), [&](std::size_t index) {
        return games[index].selectionWeight > 0;
    });
    if (!hasWeightedGame) throw std::invalid_argument("At least one selected game must have a positive weight.");
    int firstWeight = -1;
    bool equalWeights = true;
    for (const auto index : eligible) {
        if (games[index].selectionWeight <= 0) continue;
        const int weight = std::clamp(games[index].selectionWeight, 0, 10000);
        if (firstWeight < 0) firstWeight = weight;
        else if (weight != firstWeight) equalWeights = false;
    }

    const auto shapedProgress = [&](double progress) {
        switch (settings.rampStyle) {
        case RampStyle::Gentle: return progress * progress;
        case RampStyle::Fast: return std::sqrt(progress);
        case RampStyle::None: return 0.0;
        case RampStyle::Steady: default: return progress;
        }
    };
    const auto chooseBiasedLevel = [&](int maxLevel, double scale, double rampProgress, auto& rng) {
        std::vector<double> levelWeights;
        levelWeights.reserve(static_cast<std::size_t>(maxLevel + 1));
        const double targetLevel = rampProgress * maxLevel;
        for (int level = 0; level <= maxLevel; ++level)
            levelWeights.push_back(std::exp(-std::abs(level - targetLevel) / scale));
        std::discrete_distribution<int> chooseLevel(levelWeights.begin(), levelWeights.end());
        return chooseLevel(rng);
    };

    std::mt19937 rng(seedValue(seed));
    std::vector<Stage> result;
    result.reserve(static_cast<std::size_t>(stageCount));
    for (int i = 0; i < stageCount; ++i) {
        const double progress = stageCount == 1 ? 1.0 : static_cast<double>(i) / (stageCount - 1);
        const double rampProgress = shapedProgress(progress);
        std::vector<std::size_t> candidates;
        // Preserve the old no-repeat default for equal weights. Once the player
        // sets unequal weights, sample the requested relative chances directly.
        const bool hasAlternative = equalWeights && i > 0 && std::any_of(eligible.begin(), eligible.end(), [&](std::size_t index) {
            return index != result.back().gameIndex && games[index].selectionWeight > 0;
        });
        for (const auto index : eligible) {
            if (games[index].selectionWeight <= 0) continue;
            if (!hasAlternative || index != result.back().gameIndex) candidates.push_back(index);
        }

        std::vector<double> weights;
        weights.reserve(candidates.size());
        for (const auto index : candidates)
            weights.push_back(static_cast<double>(std::clamp(games[index].selectionWeight, 0, 10000)));
        std::discrete_distribution<std::size_t> choose(weights.begin(), weights.end());
        const auto gameIndex = candidates[choose(rng)];
        int gameLevel = -1;
        if (games[gameIndex].title == "Donkey Kong Classics") {
            // All four built-in modes stay selectable: Donkey Kong / Donkey
            // Kong Jr, each with Game A (easier) or Game B (harder).
            gameLevel = chooseBiasedLevel(3, 0.8, rampProgress, rng);
        } else if (games[gameIndex].title == "Pac-Man") {
            gameLevel = std::min(static_cast<int>(i), 254);
        } else if (games[gameIndex].title == "Yoshi’s Cookie") {
            // Sample every one of the 100 round/stage combinations at every
            // screen. A broad exponential weight shifts the odds toward later,
            // harder combinations as the run progresses without a linear lock.
            std::vector<double> levelWeights;
            levelWeights.reserve(100);
            const double targetLevel = rampProgress * 99.0;
            for (int level = 0; level < 100; ++level)
                levelWeights.push_back(std::exp(-std::abs(level - targetLevel) / 16.0));
            std::discrete_distribution<int> chooseLevel(levelWeights.begin(), levelWeights.end());
            gameLevel = chooseLevel(rng);
        } else if (games[gameIndex].title == "Wario’s Woods") {
            // The supported US ROM accepts a zero-based round byte at $6291;
            // values 0..103 map to the game's visible rounds 1..104.
            std::vector<double> levelWeights;
            levelWeights.reserve(104);
            const double targetLevel = rampProgress * 103.0;
            for (int level = 0; level < 104; ++level)
                levelWeights.push_back(std::exp(-std::abs(level - targetLevel) / 16.0));
            std::discrete_distribution<int> chooseLevel(levelWeights.begin(), levelWeights.end());
            gameLevel = chooseLevel(rng);
        } else if (games[gameIndex].title == "Dr. Mario") {
            // The exact European ROM accepts levels 0..20, and each level adds
            // four viruses: 4 on level 0, 84 on level 20. The ramp opens at
            // level 4 (20 viruses) instead of 0 so a run stops dealing out the
            // empty bottle at the easy end -- that was 22% of first stages and
            // in 37% of ten-stage runs -- and it still reaches level 20 on the
            // last stage. The spread is three levels wide rather than four, so
            // a draw sits near the ramp instead of drifting down towards 0.
            std::vector<double> levelWeights;
            levelWeights.reserve(21);
            const double targetLevel = 4.0 + rampProgress * 16.0;
            // Levels 0 and 1 (4 and 8 viruses) are not dealt out at all. Level
            // 0 was what the run kept landing on at the easy end of the ramp.
            constexpr int kDrMarioFloor = 2;
            for (int level = 0; level <= 20; ++level)
                levelWeights.push_back(level < kDrMarioFloor
                    ? 0.0
                    : std::exp(-std::abs(level - targetLevel) / 3.0));
            std::discrete_distribution<int> chooseLevel(levelWeights.begin(), levelWeights.end());
            gameLevel = chooseLevel(rng);
        } else if (games[gameIndex].title == "Super Mario Bros.") {
            // The supported ROM contains eight worlds of four levels each.
            // Sample all 32 starts, with the ramp biasing toward later worlds.
            std::vector<double> levelWeights;
            levelWeights.reserve(32);
            const double targetLevel = rampProgress * 31.0;
            for (int level = 0; level < 32; ++level)
                levelWeights.push_back(std::exp(-std::abs(level - targetLevel) / 5.0));
            std::discrete_distribution<int> chooseLevel(levelWeights.begin(), levelWeights.end());
            gameLevel = chooseLevel(rng);
        } else if (games[gameIndex].title == "Metroid") {
            // Brinstar, Norfair, Kraid, Tourian, and Ridley areas on the exact
            // PAL ROM; its private startup route uses the normal new-game path.
            gameLevel = chooseBiasedLevel(4, 1.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Ninja Gaiden") {
            // The supported alternate-2 ROM exposes 22 stages (1-1 through
            // 6-5) via current-stage byte $006D. The launcher biases later
            // selections toward later, tougher acts as the gauntlet advances.
            gameLevel = chooseBiasedLevel(21, 3.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Mike Tyson’s Punch-Out!!") {
            // The exact PRG-1 ROM's supported opponent table has 14 standard
            // match IDs (Glass Joe through Tyson), keyed by RAM $0001.
            gameLevel = chooseBiasedLevel(13, 2.5, rampProgress, rng);
        } else if (games[gameIndex].title == "Ghosts’n Goblins (USA)") {
            // Eleven stage starts (1A, 1B, 1C, 2A, 2B, 2C, 3A, 3B,
            // 4A, 5 and 6) were verified in the native runner. Bias later
            // stages as the roulette ramps; unrendered starts are excluded.
            gameLevel = chooseBiasedLevel(10, 2.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Teenage Mutant Hero Turtles") {
            // The European original has six stages and a title-screen stage code.
            gameLevel = chooseBiasedLevel(5, 1.2, rampProgress, rng);
        } else if (games[gameIndex].title == "Zelda II: The Adventure of Link") {
            // Thirteen curated encounters, palace item rooms, palace bosses,
            // and the Great Palace finale (Thunderbird & Dark Link).
            gameLevel = chooseBiasedLevel(12, 2.4, rampProgress, rng);
        } else if (games[gameIndex].title == "Kirby’s Adventure") {
            // 46 stages + world bosses across Worlds 1-7 (ordered 1-1 .. 7-Boss).
            gameLevel = chooseBiasedLevel(45, 8.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Mega Man") {
            // 6 Robot Masters (0..5) + 4 Wily Fortress stages (6..9).
            gameLevel = chooseBiasedLevel(9, 2.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Mega Man 2") {
            // 8 Robot Masters (0..7) + 6 Wily Castle stages (8..13).
            gameLevel = chooseBiasedLevel(13, 2.5, rampProgress, rng);
        } else if (games[gameIndex].title == "Mega Man 3") {
            // 8 Robot Masters (0..7) + 4 Doc Robot stages (8..11) + 6 Wily Castle stages (12..17).
            gameLevel = chooseBiasedLevel(17, 3.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Mega Man 4") {
            // 8 Robot Masters (0..7) + 4 Cossack Citadel stages (8..11) + 4 Wily Castle stages (12..15).
            gameLevel = chooseBiasedLevel(15, 3.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Mega Man 5") {
            // 8 Robot Masters (0..7) + 4 Proto Man's Castle stages (8..11) + 4 Wily Castle stages (12..15).
            gameLevel = chooseBiasedLevel(15, 3.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Mega Man 6") {
            // 8 Robot Masters (0..7) + 4 Mr. X's Fortress stages (8..11) + 4 Wily Castle stages (12..15).
            gameLevel = chooseBiasedLevel(15, 3.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Teenage Mutant Ninja Turtles IV: Turtles in Time") {
            // Ten scenes, zero-based, matching the ten scene records the game
            // selects out of the table at $81:F429 (see
            // docs/SNES_PORT_STATUS.md). All ten are in the pool: index 0 is the
            // game's own start, which is what a run gets anyway, so nothing is
            // written for it and the draw still covers every scene.
            std::vector<double> levelWeights;
            levelWeights.reserve(10);
            const double targetLevel = rampProgress * 9.0;
            for (int level = 0; level <= 9; ++level)
                levelWeights.push_back(std::exp(-std::abs(level - targetLevel) / 1.8));
            std::discrete_distribution<int> chooseLevel(levelWeights.begin(), levelWeights.end());
            gameLevel = chooseLevel(rng);
        } else if (games[gameIndex].title == "Contra") {
            // RAM $0030 selects one of the eight stages (0-based).
            gameLevel = chooseBiasedLevel(7, 1.4, rampProgress, rng);
        } else if (games[gameIndex].title == "Tetris") {
            // Nintendo Tetris starts at speed levels 0..19; bias toward faster
            // starting speeds later in the gauntlet.
            gameLevel = chooseBiasedLevel(19, 3.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Lemmings") {
            // 120 levels across Fun, Tricky, Taxing and Mayhem; later sections
            // are progressively more demanding.
            gameLevel = chooseBiasedLevel(119, 12.0, rampProgress, rng);
        }
        const int pressure = std::clamp(static_cast<int>(std::ceil(1.0 + rampProgress * 4.0)), 1, 5);
        result.push_back({gameIndex, i + 1, pressure, gameLevel});
    }
    return result;
}

std::string formatNextStageBanner(std::string_view nextTitle,
                                  std::string_view nextTarget,
                                  bool blindMode,
                                  bool isFinalClearStage) {
    if (isFinalClearStage) {
        return "FINAL CLEAR · Clear this stage to win the run!";
    }
    if (blindMode) {
        return "NEXT UP: ??? · Blind Seed";
    }
    if (nextTitle.empty()) {
        return {};
    }
    std::string out = "NEXT UP: ";
    out.append(nextTitle);
    if (!nextTarget.empty()) {
        out.append(" · ");
        out.append(nextTarget);
    }
    return out;
}

bool shouldConfirmQuitRun(bool historyRecorded,
                          int levelsCleared,
                          std::int64_t elapsedMs,
                          std::size_t stageIndex) {
    if (historyRecorded) return false;
    return levelsCleared > 0 || stageIndex > 0 || elapsedMs >= 8000;
}

} // namespace rr
