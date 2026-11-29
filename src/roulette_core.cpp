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
        } else if (const int count = sonicStageCount(games[gameIndex].title); count > 0) {
            gameLevel = chooseBiasedLevel(count - 1, std::max(2.0, count * 0.2), rampProgress, rng);
        }
        const int pressure = std::clamp(static_cast<int>(std::ceil(1.0 + rampProgress * 4.0)), 1, 5);
        result.push_back({gameIndex, i + 1, pressure, gameLevel});
    }
    return result;
}

namespace {
constexpr SonicStageSpec kSonic1Stages[] = {
    {0x0000, "Green Hill Zone, Act 1", false, false, true, 0xFFFFu},
    {0x0001, "Green Hill Zone, Act 2", false, false, true, 0xFFFFu},
    {0x0002, "Green Hill Zone, Act 3", false, false, true, 0xFFFFu},
    {0x0200, "Marble Zone, Act 1", false, false, true, 0xFFFFu},
    {0x0201, "Marble Zone, Act 2", false, false, true, 0xFFFFu},
    {0x0202, "Marble Zone, Act 3", false, false, true, 0xFFFFu},
    {0x0400, "Spring Yard Zone, Act 1", false, false, true, 0xFFFFu},
    {0x0401, "Spring Yard Zone, Act 2", false, false, true, 0xFFFFu},
    {0x0402, "Spring Yard Zone, Act 3", false, false, true, 0xFFFFu},
    {0x0100, "Labyrinth Zone, Act 1", false, false, true, 0xFFFFu},
    {0x0101, "Labyrinth Zone, Act 2", false, false, true, 0xFFFFu},
    {0x0102, "Labyrinth Zone, Act 3", false, false, true, 0xFFFFu},
    {0x0300, "Star Light Zone, Act 1", false, false, true, 0xFFFFu},
    {0x0301, "Star Light Zone, Act 2", false, false, true, 0xFFFFu},
    {0x0302, "Star Light Zone, Act 3", false, false, true, 0xFFFFu},
    {0x0500, "Scrap Brain Zone, Act 1", false, false, true, 0xFFFFu},
    {0x0501, "Scrap Brain Zone, Act 2", false, false, true, 0xFFFFu},
    {0x0103, "Scrap Brain Zone, Act 3", false, false, true, 0xFFFFu},
    {0x0502, "Final Zone", true, false, true, 0xFFFFu},
};

constexpr SonicStageSpec kSonic2Stages[] = {
    {0x0000, "Emerald Hill Zone, Act 1", false, false, false, 0xFFFFu},
    {0x0001, "Emerald Hill Zone, Act 2", false, false, false, 0xFFFFu},
    {0x0D00, "Chemical Plant Zone, Act 1", false, false, false, 0xFFFFu},
    {0x0D01, "Chemical Plant Zone, Act 2", false, false, false, 0xFFFFu},
    {0x0F00, "Aquatic Ruin Zone, Act 1", false, false, false, 0xFFFFu},
    {0x0F01, "Aquatic Ruin Zone, Act 2", false, false, false, 0xFFFFu},
    {0x0C00, "Casino Night Zone, Act 1", false, false, false, 0xFFFFu},
    {0x0C01, "Casino Night Zone, Act 2", false, false, false, 0xFFFFu},
    {0x0700, "Hill Top Zone, Act 1", false, false, false, 0xFFFFu},
    {0x0701, "Hill Top Zone, Act 2", false, false, false, 0xFFFFu},
    {0x0B00, "Mystic Cave Zone, Act 1", false, false, false, 0xFFFFu},
    {0x0B01, "Mystic Cave Zone, Act 2", false, false, false, 0xFFFFu},
    {0x0A00, "Oil Ocean Zone, Act 1", false, false, false, 0xFFFFu},
    {0x0A01, "Oil Ocean Zone, Act 2", false, false, false, 0xFFFFu},
    {0x0400, "Metropolis Zone, Act 1", false, false, false, 0xFFFFu},
    {0x0401, "Metropolis Zone, Act 2", false, false, false, 0xFFFFu},
    {0x0500, "Metropolis Zone, Act 3", false, false, false, 0xFFFFu},
    {0x1000, "Sky Chase Zone", false, false, false, 0xFFFFu},
    {0x0600, "Wing Fortress Zone", false, false, false, 0xFFFFu},
    {0x0E00, "Death Egg Zone", true, false, false, 0xFFFFu},
};

constexpr SonicStageSpec kSonic3Stages[] = {
    {0x0000, "Angel Island Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0001, "Angel Island Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0100, "Hydrocity Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0101, "Hydrocity Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0200, "Marble Garden Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0201, "Marble Garden Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0300, "Carnival Night Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0301, "Carnival Night Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0500, "IceCap Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0501, "IceCap Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0600, "Launch Base Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0601, "Launch Base Zone, Act 2", true, true, false, 0xFFFFu},
};

constexpr SonicStageSpec kSonicAndKnucklesStages[] = {
    {0x0700, "Mushroom Hill Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0701, "Mushroom Hill Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0400, "Flying Battery Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0401, "Flying Battery Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0800, "Sandopolis Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0801, "Sandopolis Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0900, "Lava Reef Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0901, "Lava Reef Zone, Act 2", false, true, false, 0x1600u},
    {0x1601, "Hidden Palace Zone", false, true, false, 0xFFFFu},
    {0x0A00, "Sky Sanctuary Zone", false, true, false, 0xFFFFu},
    {0x0B00, "Death Egg Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0B01, "Death Egg Zone, Act 2", true, true, false, 0x1700u},
    {0x0C00, "The Doomsday Zone", true, true, false, 0xFFFFu},
};

constexpr SonicStageSpec kSonic3AndKnucklesStages[] = {
    {0x0000, "Angel Island Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0001, "Angel Island Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0100, "Hydrocity Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0101, "Hydrocity Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0200, "Marble Garden Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0201, "Marble Garden Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0300, "Carnival Night Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0301, "Carnival Night Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0500, "IceCap Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0501, "IceCap Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0600, "Launch Base Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0601, "Launch Base Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0700, "Mushroom Hill Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0701, "Mushroom Hill Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0400, "Flying Battery Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0401, "Flying Battery Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0800, "Sandopolis Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0801, "Sandopolis Zone, Act 2", false, true, false, 0xFFFFu},
    {0x0900, "Lava Reef Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0901, "Lava Reef Zone, Act 2", false, true, false, 0x1600u},
    {0x1601, "Hidden Palace Zone", false, true, false, 0xFFFFu},
    {0x0A00, "Sky Sanctuary Zone", false, true, false, 0xFFFFu},
    {0x0B00, "Death Egg Zone, Act 1", false, true, false, 0xFFFFu},
    {0x0B01, "Death Egg Zone, Act 2", true, true, false, 0x1700u},
    {0x0C00, "The Doomsday Zone", true, true, false, 0xFFFFu},
};

std::pair<const SonicStageSpec*, int> sonicTableFor(std::string_view title) {
    if (title == "Sonic the Hedgehog") return {kSonic1Stages, static_cast<int>(std::size(kSonic1Stages))};
    if (title == "Sonic the Hedgehog 2" || title == "Knuckles in Sonic 2") {
        return {kSonic2Stages, static_cast<int>(std::size(kSonic2Stages))};
    }
    if (title == "Sonic the Hedgehog 3") return {kSonic3Stages, static_cast<int>(std::size(kSonic3Stages))};
    if (title == "Sonic & Knuckles") return {kSonicAndKnucklesStages, static_cast<int>(std::size(kSonicAndKnucklesStages))};
    if (title == "Sonic 3 & Knuckles") return {kSonic3AndKnucklesStages, static_cast<int>(std::size(kSonic3AndKnucklesStages))};
    return {nullptr, 0};
}
} // namespace

bool isSonicTitle(std::string_view title) {
    return sonicTableFor(title).first != nullptr;
}

int sonicStageCount(std::string_view title) {
    return sonicTableFor(title).second;
}

const SonicStageSpec* sonicStageFor(std::string_view title, int gameLevel) {
    const auto [table, count] = sonicTableFor(title);
    if (!table || gameLevel < 0 || gameLevel >= count) return nullptr;
    return &table[gameLevel];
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
