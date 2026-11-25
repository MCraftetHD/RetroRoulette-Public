#include "run_history.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace rr {
namespace {

constexpr std::string_view kHistoryHeader = "RETRO-ROULETTE-HISTORY\t1";
constexpr std::size_t kMaxHistoryEntries = 200;
constexpr std::size_t kMaxFieldBytes = 512;

std::string toHex(std::string_view text) {
    constexpr char digits[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() * 2);
    for (const unsigned char c : text) {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 0x0F]);
    }
    return out;
}

std::optional<std::string> fromHex(std::string_view text) {
    if ((text.size() & 1u) != 0 || text.size() > kMaxFieldBytes * 2) return std::nullopt;
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    std::string out;
    out.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const int hi = digit(text[i]);
        const int lo = digit(text[i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return out;
}

template <typename T>
bool parseInt(std::string_view text, T& value) {
    if (text.empty()) return false;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

std::vector<std::string_view> splitTabs(std::string_view line) {
    std::vector<std::string_view> fields;
    std::size_t start = 0;
    while (true) {
        const auto end = line.find('\t', start);
        fields.push_back(line.substr(start, end == std::string_view::npos ? end : end - start));
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return fields;
}

std::string clampField(std::string_view text) {
    if (text.size() <= kMaxFieldBytes) return std::string(text);
    return std::string(text.substr(0, kMaxFieldBytes));
}

} // namespace

std::string runOutcomeLabel(RunOutcome outcome) {
    switch (outcome) {
    case RunOutcome::Won: return "WON";
    case RunOutcome::OutOfHearts: return "OUT OF HEARTS";
    case RunOutcome::SeedExhausted: return "SEED EXHAUSTED";
    case RunOutcome::Quit: return "ENDED EARLY";
    case RunOutcome::MedalEarned: return "MEDAL RUN";
    }
    return "UNKNOWN";
}

std::string stageOutcomeLabel(StageOutcome outcome) {
    switch (outcome) {
    case StageOutcome::Cleared: return "CLEARED";
    case StageOutcome::LifeLost: return "LIFE LOST";
    case StageOutcome::Abandoned: return "STOPPED";
    }
    return "UNKNOWN";
}

std::string formatDurationMs(std::int64_t durationMs) {
    const std::int64_t totalSeconds = std::max<std::int64_t>(0, durationMs / 1000);
    const std::int64_t hours = totalSeconds / 3600;
    const std::int64_t minutes = (totalSeconds / 60) % 60;
    const std::int64_t seconds = totalSeconds % 60;
    char buf[32]{};
    if (hours > 0) {
        std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld",
                      static_cast<long long>(hours),
                      static_cast<long long>(minutes),
                      static_cast<long long>(seconds));
    } else {
        std::snprintf(buf, sizeof(buf), "%02lld:%02lld",
                      static_cast<long long>(totalSeconds / 60),
                      static_cast<long long>(seconds));
    }
    return std::string(buf);
}

std::string serializeRunHistory(const std::vector<RunHistoryEntry>& entries) {
    std::ostringstream out;
    out << kHistoryHeader << '\n';
    const std::size_t start = entries.size() > kMaxHistoryEntries
        ? entries.size() - kMaxHistoryEntries : 0;
    for (std::size_t i = start; i < entries.size(); ++i) {
        const auto& e = entries[i];
        out << "run\t"
            << toHex(clampField(e.timestampUtc)) << '\t'
            << toHex(clampField(e.seed)) << '\t'
            << (e.blindMode ? 1 : 0) << '\t'
            << (e.softcore ? 1 : 0) << '\t'
            << std::max(0, e.goal) << '\t'
            << std::max(0, e.startingLives) << '\t'
            << std::max(0, e.levelsCleared) << '\t'
            << std::max(0, e.heartsRemaining) << '\t'
            << std::clamp(e.bestMedalTier, 0, 3) << '\t'
            << std::max<std::int64_t>(0, e.totalDurationMs) << '\t'
            << static_cast<int>(e.outcome) << '\n';
        for (const auto& s : e.splits) {
            out << "split\t"
                << std::max(0, s.stageNumber) << '\t'
                << toHex(clampField(s.gameId)) << '\t'
                << toHex(clampField(s.gameTitle)) << '\t'
                << toHex(clampField(s.console)) << '\t'
                << toHex(clampField(s.targetLabel)) << '\t'
                << std::max<std::int64_t>(0, s.durationMs) << '\t'
                << static_cast<int>(s.outcome) << '\n';
        }
        out << "endrun\n";
    }
    return out.str();
}

std::vector<RunHistoryEntry> parseRunHistory(std::string_view text) {
    std::vector<RunHistoryEntry> entries;
    std::size_t pos = 0;
    auto nextLine = [&]() -> std::optional<std::string_view> {
        if (pos >= text.size()) return std::nullopt;
        const auto end = text.find('\n', pos);
        std::string_view line = end == std::string_view::npos
            ? text.substr(pos)
            : text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        pos = end == std::string_view::npos ? text.size() : end + 1;
        return line;
    };

    const auto header = nextLine();
    if (!header || *header != kHistoryHeader) return entries;

    std::optional<RunHistoryEntry> current;
    while (const auto lineOpt = nextLine()) {
        const std::string_view line = *lineOpt;
        if (line.empty()) continue;
        const auto fields = splitTabs(line);
        if (fields[0] == "run" && fields.size() == 12) {
            current.reset();
            auto ts = fromHex(fields[1]);
            auto seed = fromHex(fields[2]);
            int blindInt = 0, softInt = 0, goal = 0, startLives = 0;
            int cleared = 0, heartsLeft = 0, medal = 0, outcomeInt = 0;
            std::int64_t durationMs = 0;
            if (!ts || !seed ||
                !parseInt(fields[3], blindInt) || (blindInt != 0 && blindInt != 1) ||
                !parseInt(fields[4], softInt) || (softInt != 0 && softInt != 1) ||
                !parseInt(fields[5], goal) || goal < 0 ||
                !parseInt(fields[6], startLives) || startLives < 0 ||
                !parseInt(fields[7], cleared) || cleared < 0 ||
                !parseInt(fields[8], heartsLeft) || heartsLeft < 0 ||
                !parseInt(fields[9], medal) || medal < 0 || medal > 3 ||
                !parseInt(fields[10], durationMs) || durationMs < 0 ||
                !parseInt(fields[11], outcomeInt) || outcomeInt < 0 || outcomeInt > 4) {
                continue;
            }
            RunHistoryEntry entry;
            entry.timestampUtc = std::move(*ts);
            entry.seed = std::move(*seed);
            entry.blindMode = blindInt == 1;
            entry.softcore = softInt == 1;
            entry.goal = goal;
            entry.startingLives = startLives;
            entry.levelsCleared = cleared;
            entry.heartsRemaining = heartsLeft;
            entry.bestMedalTier = medal;
            entry.totalDurationMs = durationMs;
            entry.outcome = static_cast<RunOutcome>(outcomeInt);
            current = std::move(entry);
        } else if (fields[0] == "split" && fields.size() == 8 && current.has_value()) {
            auto id = fromHex(fields[2]);
            auto title = fromHex(fields[3]);
            auto console = fromHex(fields[4]);
            auto target = fromHex(fields[5]);
            int stageNum = 0, outcomeInt = 0;
            std::int64_t dur = 0;
            if (!id || !title || !console || !target ||
                !parseInt(fields[1], stageNum) || stageNum < 0 ||
                !parseInt(fields[6], dur) || dur < 0 ||
                !parseInt(fields[7], outcomeInt) || outcomeInt < 0 || outcomeInt > 2) {
                continue;
            }
            StageSplitRecord split;
            split.stageNumber = stageNum;
            split.gameId = std::move(*id);
            split.gameTitle = std::move(*title);
            split.console = std::move(*console);
            split.targetLabel = std::move(*target);
            split.durationMs = dur;
            split.outcome = static_cast<StageOutcome>(outcomeInt);
            current->splits.push_back(std::move(split));
        } else if (fields[0] == "endrun" && current.has_value()) {
            entries.push_back(std::move(*current));
            current.reset();
        }
    }
    if (entries.size() > kMaxHistoryEntries) {
        entries.erase(entries.begin(),
                      entries.begin() + static_cast<std::ptrdiff_t>(entries.size() - kMaxHistoryEntries));
    }
    return entries;
}

CareerStatsSummary computeCareerStats(const std::vector<RunHistoryEntry>& entries) {
    CareerStatsSummary summary;
    summary.totalRuns = static_cast<int>(entries.size());
    std::unordered_map<std::string, std::size_t> gameIndexByKey;
    int activeStreak = 0;

    for (const auto& entry : entries) {
        if (entry.softcore) {
            ++summary.softcoreRuns;
        } else {
            ++summary.classicRuns;
            if (entry.outcome == RunOutcome::Won) {
                ++summary.classicWins;
                ++activeStreak;
                summary.bestWinStreak = std::max(summary.bestWinStreak, activeStreak);
                if (summary.fastestWinMs < 0 || entry.totalDurationMs < summary.fastestWinMs) {
                    summary.fastestWinMs = entry.totalDurationMs;
                }
            } else {
                activeStreak = 0;
            }
        }
        for (const auto& split : entry.splits) {
            if (split.outcome == StageOutcome::Cleared) ++summary.totalStagesCleared;
            else if (split.outcome == StageOutcome::LifeLost) ++summary.totalLifeLosses;

            const std::string key = !split.gameId.empty() ? split.gameId : split.gameTitle;
            if (key.empty()) continue;
            auto it = gameIndexByKey.find(key);
            std::size_t idx = 0;
            if (it == gameIndexByKey.end()) {
                idx = summary.perGame.size();
                gameIndexByKey.emplace(key, idx);
                GameCareerStats stats;
                stats.gameId = split.gameId;
                stats.gameTitle = split.gameTitle;
                stats.console = split.console;
                summary.perGame.push_back(std::move(stats));
            } else {
                idx = it->second;
            }
            auto& g = summary.perGame[idx];
            if (g.gameTitle.empty() && !split.gameTitle.empty()) g.gameTitle = split.gameTitle;
            if (g.console.empty() && !split.console.empty()) g.console = split.console;
            ++g.appearances;
            if (split.outcome == StageOutcome::Cleared) {
                ++g.clears;
                g.totalClearDurationMs += std::max<std::int64_t>(0, split.durationMs);
                if (g.fastestClearMs < 0 || split.durationMs < g.fastestClearMs) {
                    g.fastestClearMs = split.durationMs;
                }
            } else if (split.outcome == StageOutcome::LifeLost) {
                ++g.lifeLosses;
            }
        }
    }
    summary.currentWinStreak = activeStreak;
    std::sort(summary.perGame.begin(), summary.perGame.end(),
              [](const GameCareerStats& a, const GameCareerStats& b) {
                  if (a.appearances != b.appearances) return a.appearances > b.appearances;
                  return a.gameTitle < b.gameTitle;
              });
    return summary;
}

std::string formatRunSummaryText(const RunHistoryEntry& entry) {
    std::ostringstream out;
    out << "Retro Roulette · " << (entry.softcore ? "Softcore Medals" : "Classic Hearts")
        << " · " << runOutcomeLabel(entry.outcome) << '\n';
    if (!entry.seed.empty()) {
        out << "Seed: " << entry.seed << (entry.blindMode ? " (Blind)" : "") << '\n';
    }
    if (entry.softcore) {
        const char* medalName = entry.bestMedalTier == 3 ? "GOLD"
                              : entry.bestMedalTier == 2 ? "SILVER"
                              : entry.bestMedalTier == 1 ? "BRONZE"
                                                         : "NONE";
        out << "Time: " << formatDurationMs(entry.totalDurationMs)
            << " · Medal: " << medalName << '\n';
    } else {
        out << "Cleared: " << entry.levelsCleared << "/" << entry.goal
            << " · Hearts left: " << entry.heartsRemaining << "/" << entry.startingLives
            << " · Time: " << formatDurationMs(entry.totalDurationMs) << '\n';
    }
    if (!entry.splits.empty()) {
        out << "\nStage Splits:\n";
        for (const auto& split : entry.splits) {
            out << "  #" << split.stageNumber << " " << split.gameTitle;
            if (!split.targetLabel.empty()) out << " (" << split.targetLabel << ")";
            out << " — " << stageOutcomeLabel(split.outcome)
                << " [" << formatDurationMs(split.durationMs) << "]\n";
        }
    }
    return out.str();
}

} // namespace rr
