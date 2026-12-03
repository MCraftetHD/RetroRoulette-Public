#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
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
    // What produced the native binary: the generation flavour plus a digest of
    // the build scripts and the launcher version that drove them.
    std::string buildStamp = {};
    // What the build was made of, as "patch=identity" lines, so a later
    // launcher run can name the patches that moved instead of only reporting
    // that some revision changed. Empty for builds made before per-title scopes.
    std::string buildPatchIdentities = {};
    // Human-readable runner build version (e.g. "v18" for NES, "v56" for SNES).
    // Launching is allowed whenever this matches what Retro Roulette requires.
    std::string buildVersion = {};
    // Verified lowercase SHA-1 cached on load/import to avoid re-hashing on UI refreshes.
    std::string romSha1 = {};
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
                           const RunSettings& settings = {},
                           int extraStages = 0);
// Nintendo Tetris stores its cumulative line count as two packed-BCD bytes,
// with the low two decimal digits first.
std::optional<int> decodeTetrisLineCount(std::uint8_t lowBcd, std::uint8_t highBcd);
std::uint32_t seedValue(const std::string& seed);

// Formats the subtle "on-deck" preview line during a run while honoring Blind Mode
// and final-stage victory state.
std::string formatNextStageBanner(std::string_view nextTitle,
                                  std::string_view nextTarget,
                                  bool blindMode,
                                  bool isFinalClearStage);

// Returns true when closing or escaping from a run should ask for confirmation
// to prevent accidental loss of progress.
bool shouldConfirmQuitRun(bool historyRecorded,
                          int levelsCleared,
                          std::int64_t elapsedMs,
                          std::size_t stageIndex);

struct SonicStageSpec {
    std::uint16_t zoneAct = 0;
    const char* name = "";
    bool isFinalStage = false;
    bool isSonic3Family = false;
    bool isSonic1 = false;
    std::uint16_t continuationZoneAct = 0xFFFFu;
};

bool isSonicTitle(std::string_view title);
int sonicStageCount(std::string_view title);
const SonicStageSpec* sonicStageFor(std::string_view title, int gameLevel);

struct SuperBombermanStageSpec {
    std::uint8_t stageId = 0;
    const char* name = "";
};

bool isSuperBombermanTitle(std::string_view title);
int superBombermanStageCount(std::string_view title);
const SuperBombermanStageSpec* superBombermanStageFor(std::string_view title, int gameLevel);

inline constexpr int kArkanoidStageCount = 99;
inline constexpr int kBustAMoveStageCount = 100;
inline constexpr int kContra3StageCount = 6;
const char* contra3StageName(int gameLevel);

struct SnesStageSpec {
    std::uint8_t stageId = 0;
    const char* name = "";
};

bool isSnesHostedStageTitle(std::string_view title);
int snesStageCount(std::string_view title);
const SnesStageSpec* snesStageFor(std::string_view title, int gameLevel);

} // namespace rr
