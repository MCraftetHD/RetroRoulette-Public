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
        } else if (games[gameIndex].title == "Arkanoid: Doh It Again") {
            gameLevel = chooseBiasedLevel(kArkanoidStageCount - 1, 16.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Bust-A-Move") {
            gameLevel = chooseBiasedLevel(kBustAMoveStageCount - 1, 16.0, rampProgress, rng);
        } else if (games[gameIndex].title == "Contra III: The Alien Wars") {
            gameLevel = chooseBiasedLevel(kContra3StageCount - 1, 1.2, rampProgress, rng);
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
        } else if (const int count = superBombermanStageCount(games[gameIndex].title); count > 0) {
            gameLevel = chooseBiasedLevel(count - 1, std::max(4.0, count * 0.16), rampProgress, rng);
        } else if (const int count = snesStageCount(games[gameIndex].title); count > 0) {
            gameLevel = chooseBiasedLevel(count - 1, std::max(2.0, count * 0.18), rampProgress, rng);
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

constexpr SuperBombermanStageSpec kSb1Stages[] = {
    {0x00, "World 1-1"}, {0x01, "World 1-2"}, {0x02, "World 1-3"}, {0x03, "World 1-4"},
    {0x04, "World 1-5"}, {0x05, "World 1-6"}, {0x06, "World 1-7"}, {0x07, "World 1-8 (Boss)"},
    {0x08, "World 2-1"}, {0x09, "World 2-2"}, {0x0A, "World 2-3"}, {0x0B, "World 2-4"},
    {0x0C, "World 2-5"}, {0x0D, "World 2-6"}, {0x0E, "World 2-7"}, {0x0F, "World 2-8 (Boss)"},
    {0x10, "World 3-1"}, {0x11, "World 3-2"}, {0x12, "World 3-3"}, {0x13, "World 3-4"},
    {0x14, "World 3-5"}, {0x15, "World 3-6"}, {0x16, "World 3-7"}, {0x17, "World 3-8 (Boss)"},
    {0x18, "World 4-1"}, {0x19, "World 4-2"}, {0x1A, "World 4-3"}, {0x1B, "World 4-4"},
    {0x1C, "World 4-5"}, {0x1D, "World 4-6"}, {0x1E, "World 4-7"}, {0x1F, "World 4-8 (Boss)"},
    {0x20, "World 5-1"}, {0x21, "World 5-2"}, {0x22, "World 5-3"}, {0x23, "World 5-4"},
    {0x24, "World 5-5"}, {0x25, "World 5-6"}, {0x26, "World 5-7"}, {0x27, "World 5-8 (Boss)"},
    {0x28, "World 6-1"}, {0x29, "World 6-2"}, {0x2A, "World 6-3"}, {0x2B, "World 6-4"},
    {0x2C, "World 6-5"}, {0x2D, "World 6-6"}, {0x2E, "World 6-7"}, {0x2F, "World 6-8 (Final Boss)"},
};

constexpr SuperBombermanStageSpec kSb2Stages[] = {
    {0x10, "World 1-1"}, {0x11, "World 1-2"}, {0x12, "World 1-3"}, {0x13, "World 1-4"},
    {0x14, "World 1-5"}, {0x15, "World 1-6"}, {0x16, "World 1-7"}, {0x17, "World 1-8 (Boss)"},
    {0x20, "World 2-1"}, {0x21, "World 2-2"}, {0x22, "World 2-3"}, {0x23, "World 2-4"},
    {0x24, "World 2-5"}, {0x25, "World 2-6"}, {0x26, "World 2-7"}, {0x27, "World 2-8 (Boss)"},
    {0x30, "World 3-1"}, {0x31, "World 3-2"}, {0x32, "World 3-3"}, {0x33, "World 3-4"},
    {0x34, "World 3-5"}, {0x35, "World 3-6"}, {0x36, "World 3-7"}, {0x37, "World 3-8 (Boss)"},
    {0x40, "World 4-1"}, {0x41, "World 4-2"}, {0x42, "World 4-3"}, {0x43, "World 4-4"},
    {0x44, "World 4-5"}, {0x45, "World 4-6"}, {0x46, "World 4-7"}, {0x47, "World 4-8 (Boss)"},
    {0x50, "World 5-1"}, {0x51, "World 5-2"}, {0x52, "World 5-3"}, {0x53, "World 5-4"},
    {0x54, "World 5-5"}, {0x55, "World 5-6"}, {0x56, "World 5-7"}, {0x57, "World 5-8 (Final Boss)"},
};

constexpr SuperBombermanStageSpec kSb3Stages[] = {
    // World 1 (0x0B..0x11)
    {0x0B, "World 1-1"}, {0x0C, "World 1-2"}, {0x0D, "World 1-3"}, {0x0E, "World 1-4"},
    {0x0F, "World 1-5"}, {0x10, "World 1-6"}, {0x11, "World 1-7 (Boss)"},
    // World 2 (0x12..0x1A)
    {0x12, "World 2-1"}, {0x13, "World 2-2"}, {0x14, "World 2-3"}, {0x15, "World 2-4"},
    {0x16, "World 2-5"}, {0x17, "World 2-6"}, {0x18, "World 2-7"}, {0x19, "World 2-8"},
    {0x1A, "World 2-9 (Boss)"},
    // World 3 (0x1B..0x24)
    {0x1B, "World 3-1"}, {0x1C, "World 3-2"}, {0x1D, "World 3-3"}, {0x1E, "World 3-4"},
    {0x1F, "World 3-5"}, {0x20, "World 3-6"}, {0x21, "World 3-7"}, {0x22, "World 3-8"},
    {0x23, "World 3-9"}, {0x24, "World 3-10 (Boss)"},
    // World 4 (0x25..0x30)
    {0x25, "World 4-1"}, {0x26, "World 4-2"}, {0x27, "World 4-3"}, {0x28, "World 4-4"},
    {0x29, "World 4-5"}, {0x2A, "World 4-6"}, {0x2B, "World 4-7"}, {0x2C, "World 4-8"},
    {0x2D, "World 4-9"}, {0x2E, "World 4-10"}, {0x2F, "World 4-11"}, {0x30, "World 4-12 (Boss)"},
    // World 5 (0x31..0x3E)
    {0x31, "World 5-1"}, {0x32, "World 5-2"}, {0x33, "World 5-3"}, {0x34, "World 5-4"},
    {0x35, "World 5-5"}, {0x36, "World 5-6"}, {0x37, "World 5-7"}, {0x38, "World 5-8"},
    {0x39, "World 5-9"}, {0x3A, "World 5-10"}, {0x3B, "World 5-11"}, {0x3C, "World 5-12"},
    {0x3D, "World 5-13"}, {0x3E, "World 5-14 (Boss)"},
    // World 6 (0x3F..0x46)
    {0x3F, "World 6-1"}, {0x40, "World 6-2"}, {0x41, "World 6-3"}, {0x42, "World 6-4"},
    {0x43, "World 6-5"}, {0x44, "World 6-6"}, {0x45, "World 6-7"}, {0x46, "World 6-8 (Final Boss)"},
};

constexpr SuperBombermanStageSpec kSb4Stages[] = {
    // World 1 (0x00..0x07)
    {0x00, "World 1-1"}, {0x01, "World 1-2"}, {0x02, "World 1-3"}, {0x03, "World 1-4"},
    {0x04, "World 1-5"}, {0x05, "World 1-6"}, {0x06, "World 1-7 (Mid-Boss)"}, {0x07, "World 1-8 (Boss)"},
    // World 2 (0x08..0x0F)
    {0x08, "World 2-1"}, {0x09, "World 2-2"}, {0x0A, "World 2-3"}, {0x0B, "World 2-4"},
    {0x0C, "World 2-5"}, {0x0D, "World 2-6"}, {0x0E, "World 2-7 (Mid-Boss)"}, {0x0F, "World 2-8 (Boss)"},
    // World 3 (0x10..0x17)
    {0x10, "World 3-1"}, {0x11, "World 3-2"}, {0x12, "World 3-3"}, {0x13, "World 3-4"},
    {0x14, "World 3-5"}, {0x15, "World 3-6"}, {0x16, "World 3-7 (Mid-Boss)"}, {0x17, "World 3-8 (Boss)"},
    // World 4 (0x18..0x1F)
    {0x18, "World 4-1"}, {0x19, "World 4-2"}, {0x1A, "World 4-3"}, {0x1B, "World 4-4"},
    {0x1C, "World 4-5"}, {0x1D, "World 4-6"}, {0x1E, "World 4-7 (Mid-Boss)"}, {0x1F, "World 4-8 (Boss)"},
    // World 5 (0x20..0x25)
    {0x20, "World 5-1"}, {0x21, "World 5-2"}, {0x22, "World 5-3"}, {0x23, "World 5-4"},
    {0x24, "World 5-5 (Mid-Boss)"}, {0x25, "World 5-6 (Final Boss)"},
};

constexpr SuperBombermanStageSpec kSb5Stages[] = {
    // Zone 1 (16 stages: 0x0D..0x1B, 0x67)
    {0x0D, "Zone 1-01"}, {0x0E, "Zone 1-02"}, {0x0F, "Zone 1-03"}, {0x10, "Zone 1-04"},
    {0x11, "Zone 1-05"}, {0x12, "Zone 1-06"}, {0x13, "Zone 1-07"}, {0x14, "Zone 1-08"},
    {0x15, "Zone 1-09"}, {0x16, "Zone 1-10"}, {0x17, "Zone 1-11"}, {0x18, "Zone 1-12"},
    {0x19, "Zone 1-13"}, {0x1A, "Zone 1-14"}, {0x1B, "Zone 1-15"}, {0x67, "Zone 1-Boss"},
    // Zone 2 (17 stages: 0x1C..0x2A, 0x68..0x69)
    {0x1C, "Zone 2-01"}, {0x1D, "Zone 2-02"}, {0x1E, "Zone 2-03"}, {0x1F, "Zone 2-04"},
    {0x20, "Zone 2-05"}, {0x21, "Zone 2-06"}, {0x22, "Zone 2-07"}, {0x23, "Zone 2-08"},
    {0x24, "Zone 2-09"}, {0x25, "Zone 2-10"}, {0x26, "Zone 2-11"}, {0x27, "Zone 2-12"},
    {0x28, "Zone 2-13"}, {0x29, "Zone 2-14"}, {0x2A, "Zone 2-15"},
    {0x68, "Zone 2-Boss A"}, {0x69, "Zone 2-Boss B"},
    // Zone 3 (17 stages: 0x2B..0x39, 0x6A..0x6B)
    {0x2B, "Zone 3-01"}, {0x2C, "Zone 3-02"}, {0x2D, "Zone 3-03"}, {0x2E, "Zone 3-04"},
    {0x2F, "Zone 3-05"}, {0x30, "Zone 3-06"}, {0x31, "Zone 3-07"}, {0x32, "Zone 3-08"},
    {0x33, "Zone 3-09"}, {0x34, "Zone 3-10"}, {0x35, "Zone 3-11"}, {0x36, "Zone 3-12"},
    {0x37, "Zone 3-13"}, {0x38, "Zone 3-14"}, {0x39, "Zone 3-15"},
    {0x6A, "Zone 3-Boss A"}, {0x6B, "Zone 3-Boss B"},
    // Zone 4 (18 stages: 0x3A..0x48, 0x6C..0x6E)
    {0x3A, "Zone 4-01"}, {0x3B, "Zone 4-02"}, {0x3C, "Zone 4-03"}, {0x3D, "Zone 4-04"},
    {0x3E, "Zone 4-05"}, {0x3F, "Zone 4-06"}, {0x40, "Zone 4-07"}, {0x41, "Zone 4-08"},
    {0x42, "Zone 4-09"}, {0x43, "Zone 4-10"}, {0x44, "Zone 4-11"}, {0x45, "Zone 4-12"},
    {0x46, "Zone 4-13"}, {0x47, "Zone 4-14"}, {0x48, "Zone 4-15"},
    {0x6C, "Zone 4-Boss A"}, {0x6D, "Zone 4-Boss B"}, {0x6E, "Zone 4-Boss C"},
    // Zone 5 (32 stages: 0x49..0x66, 0x6F..0x70)
    {0x49, "Zone 5-01"}, {0x4A, "Zone 5-02"}, {0x4B, "Zone 5-03"}, {0x4C, "Zone 5-04"},
    {0x4D, "Zone 5-05"}, {0x4E, "Zone 5-06"}, {0x4F, "Zone 5-07"}, {0x50, "Zone 5-08"},
    {0x51, "Zone 5-09"}, {0x52, "Zone 5-10"}, {0x53, "Zone 5-11"}, {0x54, "Zone 5-12"},
    {0x55, "Zone 5-13"}, {0x56, "Zone 5-14"}, {0x57, "Zone 5-15"}, {0x58, "Zone 5-16"},
    {0x59, "Zone 5-17"}, {0x5A, "Zone 5-18"}, {0x5B, "Zone 5-19"}, {0x5C, "Zone 5-20"},
    {0x5D, "Zone 5-21"}, {0x5E, "Zone 5-22"}, {0x5F, "Zone 5-23"}, {0x60, "Zone 5-24"},
    {0x61, "Zone 5-25"}, {0x62, "Zone 5-26"}, {0x63, "Zone 5-27"}, {0x64, "Zone 5-28"},
    {0x65, "Zone 5-29"}, {0x66, "Zone 5-30"},
    {0x6F, "Zone 5-Boss A"}, {0x70, "Zone 5-Boss B"},
};

std::pair<const SuperBombermanStageSpec*, int> superBombermanTableFor(std::string_view title) {
    if (title == "Super Bomberman") return {kSb1Stages, static_cast<int>(std::size(kSb1Stages))};
    if (title == "Super Bomberman 2") return {kSb2Stages, static_cast<int>(std::size(kSb2Stages))};
    if (title == "Super Bomberman 3") return {kSb3Stages, static_cast<int>(std::size(kSb3Stages))};
    if (title == "Super Bomberman 4") return {kSb4Stages, static_cast<int>(std::size(kSb4Stages))};
    if (title == "Super Bomberman 5") return {kSb5Stages, static_cast<int>(std::size(kSb5Stages))};
    return {nullptr, 0};
}

constexpr SnesStageSpec kDkc2Stages[] = {
    {0x03, "1-1 · Pirate Panic"},
    {0x0C, "1-2 · Mainbrace Mayhem"},
    {0x04, "1-3 · Gangplank Galley"},
    {0x15, "1-4 · Lockjaw's Locker"},
    {0x0B, "1-5 · Topsail Trouble"},
    {0x09, "1-Boss · Krow's Nest"},
    {0x07, "2-1 · Hot-Head Hop"},
    {0x25, "2-2 · Kannon's Klaim"},
    {0x14, "2-3 · Lava Lagoon"},
    {0x08, "2-4 · Red-Hot Ride"},
    {0x24, "2-5 · Squawks's Shaft"},
    {0x21, "2-Boss · Kleever's Kiln"},
    {0x28, "3-1 · Barrel Bayou"},
    {0x01, "3-2 · Glimmer's Galleon"},
    {0x29, "3-3 · Krockhead Klamber"},
    {0x05, "3-4 · Rattle Battle"},
    {0x0A, "3-5 · Slime Climb"},
    {0x2D, "3-6 · Bramble Blast"},
    {0x63, "3-Boss · Kudgel's Kontest"},
    {0x11, "4-1 · Hornet Hole"},
    {0x0E, "4-2 · Target Terror"},
    {0x2E, "4-3 · Bramble Scramble"},
    {0x0F, "4-4 · Rickety Race"},
    {0x2C, "4-5 · Mudhole Marsh"},
    {0x02, "4-6 · Rambi Rumble"},
    {0x60, "4-Boss · King Zing Sting"},
    {0x19, "5-1 · Ghostly Grove"},
    {0x10, "5-2 · Haunted Hall"},
    {0x18, "5-3 · Gusty Glade"},
    {0x13, "5-4 · Parrot Chute Panic"},
    {0x17, "5-5 · Web Woods"},
    {0x0D, "5-Boss · Kreepy Krow"},
    {0x6C, "6-1 · Arctic Abyss"},
    {0x23, "6-2 · Windy Well"},
    {0x62, "6-3 · Castle Crush"},
    {0x8F, "6-4 · Clapper's Cavern"},
    {0x6D, "6-5 · Chain Link Chamber"},
    {0x6E, "6-6 · Toxic Tower"},
    {0x2F, "7-1 · Screech's Sprint"},
    {0x61, "7-Boss · K. Rool Duel"},
    {0x99, "8-1 · Jungle Jinx"},
    {0x96, "8-2 · Black Ice Battle"},
    {0x80, "8-3 · Klobber Karnage"},
    {0x16, "8-4 · Fiery Furnace"},
    {0x9A, "8-5 · Animal Antics"},
    {0x6B, "8-Boss · Krocodile Kore"},
};

constexpr SnesStageSpec kDkc3Stages[] = {
    {0x25, "1-1 · Lakeside Limbo"},
    {0x28, "1-2 · Doorstop Dash"},
    {0x27, "1-3 · Tidal Trouble"},
    {0x2B, "1-4 · Skidda's Row"},
    {0x2A, "1-5 · Murky Mill"},
    {0x1D, "1-Boss · Belcha's Barn"},
    {0x30, "2-1 · Barrel Shield Bust-Up"},
    {0x32, "2-2 · Riverside Race"},
    {0x29, "2-3 · Squeals on Wheels"},
    {0x2F, "2-4 · Springin' Spiders"},
    {0x34, "2-5 · Bobbing Barrel Brawl"},
    {0x1E, "2-Boss · Arich's Ambush"},
    {0x35, "3-1 · Bazza's Blockade"},
    {0x38, "3-2 · Rocket Barrel Ride"},
    {0x26, "3-3 · Kreeping Klasps"},
    {0x39, "3-4 · Tracker Barrel Trek"},
    {0x36, "3-5 · Fish Food Frenzy"},
    {0x1F, "3-Boss · Squirt's Showdown"},
    {0x3B, "4-1 · Fire-Ball Frenzy"},
    {0x40, "4-2 · Demolition Drain-Pipe"},
    {0x2E, "4-3 · Ripsaw Rage"},
    {0x3C, "4-4 · Blazing Bazukas"},
    {0x3E, "4-5 · Low-G Labyrinth"},
    {0x20, "4-Boss · KAOS Karnage"},
    {0x41, "5-1 · Krevice Kreepers"},
    {0x2D, "5-2 · Tearaway Toboggan"},
    {0x3A, "5-3 · Barrel Drop Bounce"},
    {0x3D, "5-4 · Krack-Shot Kroc"},
    {0x2C, "5-5 · Lemguin Lunge"},
    {0x21, "5-Boss · Bleak's House"},
    {0x44, "6-1 · Buzzer Barrage"},
    {0x42, "6-2 · Kong-Fused Cliffs"},
    {0x37, "6-3 · Floodlit Fish"},
    {0x45, "6-4 · Pot Hole Panic"},
    {0x43, "6-5 · Ropey Rumpus"},
    {0x22, "6-Boss · Barbos's Barrier"},
    {0x48, "7-1 · Konveyor Rope Klash"},
    {0x46, "7-2 · Creepy Caverns"},
    {0x33, "7-3 · Lightning Look-Out"},
    {0x47, "7-4 · Koindozer Klamber"},
    {0x3F, "7-5 · Poisonous Pipeline"},
    {0x23, "7-Boss · Kastle KAOS"},
    {0x49, "8-1 · Stampede Sprint"},
    {0x4A, "8-2 · Criss Kross Cliffs"},
    {0x4B, "8-3 · Tyrant Twin Tussle"},
    {0x31, "8-4 · Swoopy Salvo"},
    {0x4C, "8-5 · Rocket Rush"},
    {0x24, "8-Boss · Knautilus"},
};

constexpr SnesStageSpec kMegaMan7Stages[] = {
    {0x00, "Intro · Highway"},
    {0x01, "Freeze Man"},
    {0x02, "Junk Man"},
    {0x03, "Burst Man"},
    {0x04, "Cloud Man"},
    {0x05, "Spring Man"},
    {0x06, "Slash Man"},
    {0x07, "Shade Man"},
    {0x08, "Turbo Man"},
    {0x09, "Robot Museum"},
    {0x0A, "Wily Fortress 1"},
    {0x0B, "Wily Fortress 2"},
    {0x0C, "Wily Fortress 3"},
    {0x0D, "Wily Fortress 4"},
};

constexpr SnesStageSpec kMegaManXStages[] = {
    {0x00, "Intro · Central Highway"},
    {0x01, "Launch Octopus"},
    {0x02, "Sting Chameleon"},
    {0x03, "Armored Armadillo"},
    {0x04, "Flame Mammoth"},
    {0x05, "Storm Eagle"},
    {0x06, "Spark Mandrill"},
    {0x07, "Boomer Kuwanger"},
    {0x08, "Chill Penguin"},
    {0x09, "Sigma Fortress 1"},
    {0x0A, "Sigma Fortress 2"},
    {0x0B, "Sigma Fortress 3"},
    {0x0C, "Sigma Fortress 4"},
};

constexpr SnesStageSpec kMegaManX2Stages[] = {
    {0x00, "Intro · Maverick Factory"},
    {0x01, "Morph Moth"},
    {0x02, "Wire Sponge"},
    {0x03, "Bubble Crab"},
    {0x04, "Flame Stag"},
    {0x05, "Magna Centipede"},
    {0x06, "Crystal Snail"},
    {0x07, "Overdrive Ostrich"},
    {0x08, "Wheel Gator"},
    {0x09, "X-Hunter Base 1"},
    {0x0A, "X-Hunter Base 2"},
    {0x0B, "X-Hunter Base 3"},
    {0x0C, "X-Hunter Base 4"},
};

constexpr SnesStageSpec kMegaManX3Stages[] = {
    {0x00, "Intro · Hunter Base"},
    {0x01, "Blast Hornet"},
    {0x02, "Blizzard Buffalo"},
    {0x03, "Gravity Beetle"},
    {0x04, "Toxic Seahorse"},
    {0x05, "Volt Catfish"},
    {0x06, "Crush Crawfish"},
    {0x07, "Tunnel Rhino"},
    {0x08, "Neon Tiger"},
    {0x09, "Doppler Lab 1"},
    {0x0A, "Doppler Lab 2"},
    {0x0B, "Doppler Lab 3"},
    {0x0C, "Doppler Lab 4"},
    {0x0D, "Vile's Stage"},
    {0x0E, "Final Stage · Sigma"},
};

constexpr SnesStageSpec kJungleBookStages[] = {
    {0x00, "Level 1 · Jungle Canopy"},
    {0x01, "Level 2 · Kaa's Lair"},
    {0x02, "Level 3 · Dawn Patrol"},
    {0x03, "Level 4 · Tree Tops"},
    {0x04, "Level 5 · Ancient Ruins"},
    {0x05, "Level 6 · King Louie's Temple"},
    {0x06, "Level 7 · Moonlight Jungle"},
    {0x07, "Level 8 · Fallen Ruins"},
    {0x08, "Level 9 · Wastelands"},
    {0x09, "Level 10 · Dark Jungle"},
    {0x0A, "Level 11 · Shere Khan"},
};

constexpr SnesStageSpec kLionKingStages[] = {
    {0x00, "Level 1 · The Pridelands"},
    {0x01, "Level 2 · Can't Wait to Be King"},
    {0x02, "Level 3 · The Elephant Graveyard"},
    {0x03, "Level 4 · The Stampede"},
    {0x04, "Level 5 · Simba's Exile"},
    {0x05, "Level 6 · Hakuna Matata"},
    {0x06, "Level 7 · Simba's Destiny"},
    {0x07, "Level 8 · Be Prepared"},
    {0x08, "Level 9 · Simba's Return"},
    {0x09, "Level 10 · Pride Rock"},
};

constexpr SnesStageSpec kKirbySuperStarStages[] = {
    {0x01, "Spring Breeze · Green Greens"},
    {0x02, "Spring Breeze · Float Islands"},
    {0x04, "Spring Breeze · Bubbly Clouds"},
    {0x06, "Spring Breeze · Mt. Dedede"},
    {0x10, "Dyna Blade · Peanut Plains"},
    {0x12, "Dyna Blade · Mallow Castle"},
    {0x14, "Dyna Blade · Cocoa Cave"},
    {0x16, "Dyna Blade · Candy Mountain"},
    {0x18, "Dyna Blade · Dyna Blade's Nest"},
    {0x20, "Gourmet Race · Pumpkin Grand"},
    {0x22, "Gourmet Race · Corn Hall"},
    {0x24, "Gourmet Race · Onion Ocean"},
    {0x30, "Great Cave Offensive · Sub-Tree"},
    {0x32, "Great Cave Offensive · Crystal"},
    {0x34, "Great Cave Offensive · Old Tower"},
    {0x36, "Great Cave Offensive · Garden"},
    {0x40, "Revenge of Meta Knight · Chapter 1"},
    {0x42, "Revenge of Meta Knight · Chapter 2"},
    {0x44, "Revenge of Meta Knight · Chapter 3"},
    {0x46, "Revenge of Meta Knight · Chapter 4"},
    {0x48, "Revenge of Meta Knight · Chapter 5"},
    {0x4A, "Revenge of Meta Knight · Chapter 6"},
    {0x4C, "Revenge of Meta Knight · Chapter 7"},
    {0x50, "Milky Way Wishes · Floria"},
    {0x52, "Milky Way Wishes · Aqualiss"},
    {0x54, "Milky Way Wishes · Skyhigh"},
    {0x56, "Milky Way Wishes · Hotbeat"},
    {0x58, "Milky Way Wishes · Cavios"},
    {0x5A, "Milky Way Wishes · Mecheye"},
    {0x5C, "Milky Way Wishes · Halfmoon"},
    {0x5E, "Milky Way Wishes · Galactic Nova"},
};

constexpr SnesStageSpec kKirbyDreamCourseStages[] = {
    {0x00, "Course 1 · Hole 1"},
    {0x01, "Course 1 · Hole 2"},
    {0x02, "Course 1 · Hole 3"},
    {0x03, "Course 1 · Hole 4"},
    {0x04, "Course 1 · Hole 5"},
    {0x05, "Course 1 · Hole 6"},
    {0x06, "Course 1 · Hole 7"},
    {0x07, "Course 1 · Hole 8"},
    {0x08, "Course 2 · Hole 1"},
    {0x09, "Course 2 · Hole 2"},
    {0x0A, "Course 2 · Hole 3"},
    {0x0B, "Course 2 · Hole 4"},
    {0x0C, "Course 2 · Hole 5"},
    {0x0D, "Course 2 · Hole 6"},
    {0x0E, "Course 2 · Hole 7"},
    {0x0F, "Course 2 · Hole 8"},
    {0x10, "Course 3 · Hole 1"},
    {0x11, "Course 3 · Hole 2"},
    {0x12, "Course 3 · Hole 3"},
    {0x13, "Course 3 · Hole 4"},
    {0x14, "Course 3 · Hole 5"},
    {0x15, "Course 3 · Hole 6"},
    {0x16, "Course 3 · Hole 7"},
    {0x17, "Course 3 · Hole 8"},
    {0x18, "Course 4 · Hole 1"},
    {0x19, "Course 4 · Hole 2"},
    {0x1A, "Course 4 · Hole 3"},
    {0x1B, "Course 4 · Hole 4"},
    {0x1C, "Course 4 · Hole 5"},
    {0x1D, "Course 4 · Hole 6"},
    {0x1E, "Course 4 · Hole 7"},
    {0x1F, "Course 4 · Hole 8"},
    {0x20, "Course 5 · Hole 1"},
    {0x21, "Course 5 · Hole 2"},
    {0x22, "Course 5 · Hole 3"},
    {0x23, "Course 5 · Hole 4"},
    {0x24, "Course 5 · Hole 5"},
    {0x25, "Course 5 · Hole 6"},
    {0x26, "Course 5 · Hole 7"},
    {0x27, "Course 5 · Hole 8"},
    {0x28, "Course 6 · Hole 1"},
    {0x29, "Course 6 · Hole 2"},
    {0x2A, "Course 6 · Hole 3"},
    {0x2B, "Course 6 · Hole 4"},
    {0x2C, "Course 6 · Hole 5"},
    {0x2D, "Course 6 · Hole 6"},
    {0x2E, "Course 6 · Hole 7"},
    {0x2F, "Course 6 · Hole 8"},
    {0x30, "Course 7 · Hole 1"},
    {0x31, "Course 7 · Hole 2"},
    {0x32, "Course 7 · Hole 3"},
    {0x33, "Course 7 · Hole 4"},
    {0x34, "Course 7 · Hole 5"},
    {0x35, "Course 7 · Hole 6"},
    {0x36, "Course 7 · Hole 7"},
    {0x37, "Course 7 · Hole 8"},
    {0x38, "Course 8 · Hole 1"},
    {0x39, "Course 8 · Hole 2"},
    {0x3A, "Course 8 · Hole 3"},
    {0x3B, "Course 8 · Hole 4"},
    {0x3C, "Course 8 · Hole 5"},
    {0x3D, "Course 8 · Hole 6"},
    {0x3E, "Course 8 · Hole 7"},
    {0x3F, "Course 8 · Hole 8"},
    {0x40, "Extra Course 1 · Hole 1"},
    {0x41, "Extra Course 1 · Hole 2"},
    {0x42, "Extra Course 1 · Hole 3"},
    {0x43, "Extra Course 1 · Hole 4"},
    {0x44, "Extra Course 1 · Hole 5"},
    {0x45, "Extra Course 1 · Hole 6"},
    {0x46, "Extra Course 1 · Hole 7"},
    {0x47, "Extra Course 1 · Hole 8"},
    {0x48, "Extra Course 2 · Hole 1"},
    {0x49, "Extra Course 2 · Hole 2"},
    {0x4A, "Extra Course 2 · Hole 3"},
    {0x4B, "Extra Course 2 · Hole 4"},
    {0x4C, "Extra Course 2 · Hole 5"},
    {0x4D, "Extra Course 2 · Hole 6"},
    {0x4E, "Extra Course 2 · Hole 7"},
    {0x4F, "Extra Course 2 · Hole 8"},
    {0x50, "Extra Course 3 · Hole 1"},
    {0x51, "Extra Course 3 · Hole 2"},
    {0x52, "Extra Course 3 · Hole 3"},
    {0x53, "Extra Course 3 · Hole 4"},
    {0x54, "Extra Course 3 · Hole 5"},
    {0x55, "Extra Course 3 · Hole 6"},
    {0x56, "Extra Course 3 · Hole 7"},
    {0x57, "Extra Course 3 · Hole 8"},
    {0x58, "Extra Course 4 · Hole 1"},
    {0x59, "Extra Course 4 · Hole 2"},
    {0x5A, "Extra Course 4 · Hole 3"},
    {0x5B, "Extra Course 4 · Hole 4"},
    {0x5C, "Extra Course 4 · Hole 5"},
    {0x5D, "Extra Course 4 · Hole 6"},
    {0x5E, "Extra Course 4 · Hole 7"},
    {0x5F, "Extra Course 4 · Hole 8"},
    {0x60, "Extra Course 5 · Hole 1"},
    {0x61, "Extra Course 5 · Hole 2"},
    {0x62, "Extra Course 5 · Hole 3"},
    {0x63, "Extra Course 5 · Hole 4"},
    {0x64, "Extra Course 5 · Hole 5"},
    {0x65, "Extra Course 5 · Hole 6"},
    {0x66, "Extra Course 5 · Hole 7"},
    {0x67, "Extra Course 5 · Hole 8"},
    {0x68, "Extra Course 6 · Hole 1"},
    {0x69, "Extra Course 6 · Hole 2"},
    {0x6A, "Extra Course 6 · Hole 3"},
    {0x6B, "Extra Course 6 · Hole 4"},
    {0x6C, "Extra Course 6 · Hole 5"},
    {0x6D, "Extra Course 6 · Hole 6"},
    {0x6E, "Extra Course 6 · Hole 7"},
    {0x6F, "Extra Course 6 · Hole 8"},
    {0x70, "Extra Course 7 · Hole 1"},
    {0x71, "Extra Course 7 · Hole 2"},
    {0x72, "Extra Course 7 · Hole 3"},
    {0x73, "Extra Course 7 · Hole 4"},
    {0x74, "Extra Course 7 · Hole 5"},
    {0x75, "Extra Course 7 · Hole 6"},
    {0x76, "Extra Course 7 · Hole 7"},
    {0x77, "Extra Course 7 · Hole 8"},
    {0x78, "Extra Course 8 · Hole 1"},
    {0x79, "Extra Course 8 · Hole 2"},
    {0x7A, "Extra Course 8 · Hole 3"},
    {0x7B, "Extra Course 8 · Hole 4"},
    {0x7C, "Extra Course 8 · Hole 5"},
    {0x7D, "Extra Course 8 · Hole 6"},
    {0x7E, "Extra Course 8 · Hole 7"},
    {0x7F, "Extra Course 8 · Hole 8"},
};

constexpr SnesStageSpec kSuperCastlevania4Stages[] = {
    {0x00, "Stage 1 · Courtyard & Hall"},
    {0x08, "Stage 2 · Caves & Bridge"},
    {0x0C, "Stage 3 · Cavern & Waterfall"},
    {0x12, "Stage 4 · Rotating Room & Tower"},
    {0x18, "Stage 5 · Castle Entrance"},
    {0x1A, "Stage 6 · Ballroom & Chandelier"},
    {0x23, "Stage 7 · Library"},
    {0x2A, "Stage 8 · Dungeon & Catacombs"},
    {0x2E, "Stage 9 · Treasury"},
    {0x37, "Stage 10 · Clock Tower"},
    {0x3C, "Stage 11 · Keep"},
    {0x42, "Stage 11 · Dracula's Chamber"},
};

constexpr SnesStageSpec kSuperGhoulsNGhostsStages[] = {
    {0x00, "Stage 1 · Graveyard & Haunted Forest"},
    {0x01, "Stage 2 · Ghost Ship & Stormy Sea"},
    {0x02, "Stage 3 · Tower of Storms & Lava"},
    {0x03, "Stage 4 · Ghoul's Stomach"},
    {0x06, "Stage 5 · Ice Mountain & Cave"},
    {0x07, "Stage 6 · Castle Entrance"},
    {0x08, "Stage 7 · Castle Hall & Boss Rush"},
    {0x09, "Stage 8 · Emperor Sardius (Loop 2)"},
};

constexpr SnesStageSpec kSuperMarioAllStarsStages[] = {
    {0x00, "SMB1 · World 1-1"},
    {0x01, "SMB1 · World 1-2"},
    {0x02, "SMB1 · World 1-3"},
    {0x03, "SMB1 · World 1-4"},
    {0x04, "SMB1 · World 2-1"},
    {0x05, "SMB1 · World 2-2"},
    {0x06, "SMB1 · World 2-3"},
    {0x07, "SMB1 · World 2-4"},
    {0x08, "SMB1 · World 3-1"},
    {0x09, "SMB1 · World 3-2"},
    {0x0A, "SMB1 · World 3-3"},
    {0x0B, "SMB1 · World 3-4"},
    {0x0C, "SMB1 · World 4-1"},
    {0x0D, "SMB1 · World 4-2"},
    {0x0E, "SMB1 · World 4-3"},
    {0x0F, "SMB1 · World 4-4"},
    {0x10, "SMB1 · World 5-1"},
    {0x11, "SMB1 · World 5-2"},
    {0x12, "SMB1 · World 5-3"},
    {0x13, "SMB1 · World 5-4"},
    {0x14, "SMB1 · World 6-1"},
    {0x15, "SMB1 · World 6-2"},
    {0x16, "SMB1 · World 6-3"},
    {0x17, "SMB1 · World 6-4"},
    {0x18, "SMB1 · World 7-1"},
    {0x19, "SMB1 · World 7-2"},
    {0x1A, "SMB1 · World 7-3"},
    {0x1B, "SMB1 · World 7-4"},
    {0x1C, "SMB1 · World 8-1"},
    {0x1D, "SMB1 · World 8-2"},
    {0x1E, "SMB1 · World 8-3"},
    {0x1F, "SMB1 · World 8-4"},
    {0x20, "Lost Levels · World 1-1"},
    {0x21, "Lost Levels · World 1-2"},
    {0x22, "Lost Levels · World 1-3"},
    {0x23, "Lost Levels · World 1-4"},
    {0x24, "Lost Levels · World 2-1"},
    {0x25, "Lost Levels · World 2-2"},
    {0x26, "Lost Levels · World 2-3"},
    {0x27, "Lost Levels · World 2-4"},
    {0x28, "Lost Levels · World 3-1"},
    {0x29, "Lost Levels · World 3-2"},
    {0x2A, "Lost Levels · World 3-3"},
    {0x2B, "Lost Levels · World 3-4"},
    {0x2C, "Lost Levels · World 4-1"},
    {0x2D, "Lost Levels · World 4-2"},
    {0x2E, "Lost Levels · World 4-3"},
    {0x2F, "Lost Levels · World 4-4"},
    {0x30, "Lost Levels · World 5-1"},
    {0x31, "Lost Levels · World 5-2"},
    {0x32, "Lost Levels · World 5-3"},
    {0x33, "Lost Levels · World 5-4"},
    {0x34, "Lost Levels · World 6-1"},
    {0x35, "Lost Levels · World 6-2"},
    {0x36, "Lost Levels · World 6-3"},
    {0x37, "Lost Levels · World 6-4"},
    {0x38, "Lost Levels · World 7-1"},
    {0x39, "Lost Levels · World 7-2"},
    {0x3A, "Lost Levels · World 7-3"},
    {0x3B, "Lost Levels · World 7-4"},
    {0x3C, "Lost Levels · World 8-1"},
    {0x3D, "Lost Levels · World 8-2"},
    {0x3E, "Lost Levels · World 8-3"},
    {0x3F, "Lost Levels · World 8-4"},
    {0x40, "Lost Levels · World 9-1"},
    {0x41, "Lost Levels · World 9-2"},
    {0x42, "Lost Levels · World 9-3"},
    {0x43, "Lost Levels · World 9-4"},
    {0x44, "Lost Levels · World A-1"},
    {0x45, "Lost Levels · World A-2"},
    {0x46, "Lost Levels · World A-3"},
    {0x47, "Lost Levels · World A-4"},
    {0x48, "Lost Levels · World B-1"},
    {0x49, "Lost Levels · World B-2"},
    {0x4A, "Lost Levels · World B-3"},
    {0x4B, "Lost Levels · World B-4"},
    {0x4C, "Lost Levels · World C-1"},
    {0x4D, "Lost Levels · World C-2"},
    {0x4E, "Lost Levels · World C-3"},
    {0x4F, "Lost Levels · World C-4"},
    {0x50, "Lost Levels · World D-1"},
    {0x51, "Lost Levels · World D-2"},
    {0x52, "Lost Levels · World D-3"},
    {0x53, "Lost Levels · World D-4"},
    {0x54, "SMB2 · World 1-1"},
    {0x55, "SMB2 · World 1-2"},
    {0x56, "SMB2 · World 1-3"},
    {0x57, "SMB2 · World 2-1"},
    {0x58, "SMB2 · World 2-2"},
    {0x59, "SMB2 · World 2-3"},
    {0x5A, "SMB2 · World 3-1"},
    {0x5B, "SMB2 · World 3-2"},
    {0x5C, "SMB2 · World 3-3"},
    {0x5D, "SMB2 · World 4-1"},
    {0x5E, "SMB2 · World 4-2"},
    {0x5F, "SMB2 · World 4-3"},
    {0x60, "SMB2 · World 5-1"},
    {0x61, "SMB2 · World 5-2"},
    {0x62, "SMB2 · World 5-3"},
    {0x63, "SMB2 · World 6-1"},
    {0x64, "SMB2 · World 6-2"},
    {0x65, "SMB2 · World 6-3"},
    {0x66, "SMB2 · World 7-1"},
    {0x67, "SMB2 · World 7-2"},
    {0x68, "SMB3 · World 1-1"},
    {0x69, "SMB3 · World 1-2"},
    {0x6A, "SMB3 · World 1-3"},
    {0x6B, "SMB3 · World 1-4"},
    {0x6C, "SMB3 · World 1-5"},
    {0x6D, "SMB3 · World 1-6"},
    {0x6E, "SMB3 · World 1-Fortress"},
    {0x6F, "SMB3 · World 2-1"},
    {0x70, "SMB3 · World 2-2"},
    {0x71, "SMB3 · World 2-3"},
    {0x72, "SMB3 · World 2-4"},
    {0x73, "SMB3 · World 2-5"},
    {0x74, "SMB3 · World 2-Fortress"},
    {0x75, "SMB3 · World 3-1"},
    {0x76, "SMB3 · World 3-2"},
    {0x77, "SMB3 · World 3-3"},
    {0x78, "SMB3 · World 3-4"},
    {0x79, "SMB3 · World 3-5"},
    {0x7A, "SMB3 · World 3-6"},
    {0x7B, "SMB3 · World 3-7"},
    {0x7C, "SMB3 · World 3-8"},
    {0x7D, "SMB3 · World 3-9"},
    {0x7E, "SMB3 · World 3-Fortress 1"},
    {0x7F, "SMB3 · World 3-Fortress 2"},
    {0x80, "SMB3 · World 4-1"},
    {0x81, "SMB3 · World 4-2"},
    {0x82, "SMB3 · World 4-3"},
    {0x83, "SMB3 · World 4-4"},
    {0x84, "SMB3 · World 4-5"},
    {0x85, "SMB3 · World 4-6"},
    {0x86, "SMB3 · World 4-Fortress 1"},
    {0x87, "SMB3 · World 4-Fortress 2"},
    {0x88, "SMB3 · World 5-1"},
    {0x89, "SMB3 · World 5-2"},
    {0x8A, "SMB3 · World 5-3"},
    {0x8B, "SMB3 · World 5-4"},
    {0x8C, "SMB3 · World 5-5"},
    {0x8D, "SMB3 · World 5-6"},
    {0x8E, "SMB3 · World 5-7"},
    {0x8F, "SMB3 · World 5-8"},
    {0x90, "SMB3 · World 5-9"},
    {0x91, "SMB3 · World 5-Fortress"},
    {0x92, "SMB3 · World 6-1"},
    {0x93, "SMB3 · World 6-2"},
    {0x94, "SMB3 · World 6-3"},
    {0x95, "SMB3 · World 6-4"},
    {0x96, "SMB3 · World 6-5"},
    {0x97, "SMB3 · World 6-6"},
    {0x98, "SMB3 · World 6-7"},
    {0x99, "SMB3 · World 6-8"},
    {0x9A, "SMB3 · World 6-9"},
    {0x9B, "SMB3 · World 6-10"},
    {0x9C, "SMB3 · World 6-Fortress 1"},
    {0x9D, "SMB3 · World 6-Fortress 2"},
    {0x9E, "SMB3 · World 6-Fortress 3"},
    {0x9F, "SMB3 · World 7-1"},
    {0xA0, "SMB3 · World 7-2"},
    {0xA1, "SMB3 · World 7-3"},
    {0xA2, "SMB3 · World 7-4"},
    {0xA3, "SMB3 · World 7-5"},
    {0xA4, "SMB3 · World 7-6"},
    {0xA5, "SMB3 · World 7-7"},
    {0xA6, "SMB3 · World 7-8"},
    {0xA7, "SMB3 · World 7-9"},
    {0xA8, "SMB3 · World 7-Fortress 1"},
    {0xA9, "SMB3 · World 7-Fortress 2"},
    {0xAA, "SMB3 · World 8-1"},
    {0xAB, "SMB3 · World 8-2"},
    {0xAC, "SMB3 · World 8-Fortress"},
};

std::pair<const SnesStageSpec*, int> snesTableFor(std::string_view title) {
    if (title == "Donkey Kong Country 2: Diddy’s Kong Quest") {
        return {kDkc2Stages, static_cast<int>(std::size(kDkc2Stages))};
    }
    if (title == "Donkey Kong Country 3: Dixie Kong’s Double Trouble!") {
        return {kDkc3Stages, static_cast<int>(std::size(kDkc3Stages))};
    }
    if (title == "Mega Man 7") {
        return {kMegaMan7Stages, static_cast<int>(std::size(kMegaMan7Stages))};
    }
    if (title == "Mega Man X") {
        return {kMegaManXStages, static_cast<int>(std::size(kMegaManXStages))};
    }
    if (title == "Mega Man X2") {
        return {kMegaManX2Stages, static_cast<int>(std::size(kMegaManX2Stages))};
    }
    if (title == "Mega Man X3") {
        return {kMegaManX3Stages, static_cast<int>(std::size(kMegaManX3Stages))};
    }
    if (title == "The Jungle Book") {
        return {kJungleBookStages, static_cast<int>(std::size(kJungleBookStages))};
    }
    if (title == "The Lion King") {
        return {kLionKingStages, static_cast<int>(std::size(kLionKingStages))};
    }
    if (title == "Kirby Super Star") {
        return {kKirbySuperStarStages, static_cast<int>(std::size(kKirbySuperStarStages))};
    }
    if (title == "Kirby’s Dream Course") {
        return {kKirbyDreamCourseStages, static_cast<int>(std::size(kKirbyDreamCourseStages))};
    }
    if (title == "Super Castlevania IV") {
        return {kSuperCastlevania4Stages, static_cast<int>(std::size(kSuperCastlevania4Stages))};
    }
    if (title == "Super Ghouls ’N Ghosts") {
        return {kSuperGhoulsNGhostsStages, static_cast<int>(std::size(kSuperGhoulsNGhostsStages))};
    }
    if (title == "Super Mario All-Stars") {
        return {kSuperMarioAllStarsStages, static_cast<int>(std::size(kSuperMarioAllStarsStages))};
    }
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

bool isSuperBombermanTitle(std::string_view title) {
    return superBombermanTableFor(title).first != nullptr;
}

int superBombermanStageCount(std::string_view title) {
    return superBombermanTableFor(title).second;
}

const SuperBombermanStageSpec* superBombermanStageFor(std::string_view title, int gameLevel) {
    const auto [table, count] = superBombermanTableFor(title);
    if (!table || gameLevel < 0 || gameLevel >= count) return nullptr;
    return &table[gameLevel];
}

const char* contra3StageName(int gameLevel) {
    static constexpr const char* kContra3Stages[kContra3StageCount] = {
        "Stage 1 · Neo City",
        "Stage 2 · Highway",
        "Stage 3 · Alien's Lair",
        "Stage 4 · Battle of the Blazing Sky",
        "Stage 5 · Desert",
        "Stage 6 · Alien Fortress",
    };
    if (gameLevel < 0 || gameLevel >= kContra3StageCount) return "Stage 1 · Neo City";
    return kContra3Stages[gameLevel];
}

bool isSnesHostedStageTitle(std::string_view title) {
    return snesTableFor(title).first != nullptr;
}

int snesStageCount(std::string_view title) {
    return snesTableFor(title).second;
}

const SnesStageSpec* snesStageFor(std::string_view title, int gameLevel) {
    const auto [table, count] = snesTableFor(title);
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
