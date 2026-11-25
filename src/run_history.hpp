#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rr {

enum class RunOutcome {
    Won = 0,
    OutOfHearts = 1,
    SeedExhausted = 2,
    Quit = 3,
    MedalEarned = 4,
};

enum class StageOutcome {
    Cleared = 0,
    LifeLost = 1,
    Abandoned = 2,
};

struct StageSplitRecord {
    int stageNumber = 0;
    std::string gameId;
    std::string gameTitle;
    std::string console;
    std::string targetLabel;
    std::int64_t durationMs = 0;
    StageOutcome outcome = StageOutcome::Cleared;
};

struct RunHistoryEntry {
    std::string timestampUtc;
    std::string seed;
    bool blindMode = false;
    bool softcore = false;
    int goal = 30;
    int startingLives = 3;
    int levelsCleared = 0;
    int heartsRemaining = 0;
    int bestMedalTier = 0;
    std::int64_t totalDurationMs = 0;
    RunOutcome outcome = RunOutcome::Quit;
    std::vector<StageSplitRecord> splits;
};

struct GameCareerStats {
    std::string gameId;
    std::string gameTitle;
    std::string console;
    int appearances = 0;
    int clears = 0;
    int lifeLosses = 0;
    std::int64_t totalClearDurationMs = 0;
    std::int64_t fastestClearMs = -1;
};

struct CareerStatsSummary {
    int totalRuns = 0;
    int classicRuns = 0;
    int classicWins = 0;
    int softcoreRuns = 0;
    int totalStagesCleared = 0;
    int totalLifeLosses = 0;
    int currentWinStreak = 0;
    int bestWinStreak = 0;
    std::int64_t fastestWinMs = -1;
    std::vector<GameCareerStats> perGame;
};

std::string runOutcomeLabel(RunOutcome outcome);
std::string stageOutcomeLabel(StageOutcome outcome);
std::string formatDurationMs(std::int64_t durationMs);

std::string serializeRunHistory(const std::vector<RunHistoryEntry>& entries);
std::vector<RunHistoryEntry> parseRunHistory(std::string_view text);
CareerStatsSummary computeCareerStats(const std::vector<RunHistoryEntry>& entries);
std::string formatRunSummaryText(const RunHistoryEntry& entry);

} // namespace rr
