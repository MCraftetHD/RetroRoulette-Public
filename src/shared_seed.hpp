#pragma once

#include "roulette_core.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rr {
struct SharedSeedGame {
    std::uint64_t fileSize = 0;
    std::string sha1;
    int selectionWeight = 100;
};

struct SharedSeedPackage {
    std::string seed;
    int goal = 30;
    int startingLives = 3;
    RampStyle rampStyle = RampStyle::Steady;
    // Game order is significant: it is the exact candidate order used by the
    // sender's seeded planner. Entries contain fingerprints, never ROM data.
    std::vector<SharedSeedGame> games;
};

std::optional<std::string> serializeSharedSeed(const SharedSeedPackage& package,
                                               std::string& error);
std::optional<SharedSeedPackage> parseSharedSeed(const std::string& text,
                                                 std::string& error);
} // namespace rr
