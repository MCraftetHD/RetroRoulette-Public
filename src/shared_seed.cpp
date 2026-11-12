#include "shared_seed.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <sstream>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace rr {
namespace {
constexpr std::string_view kHeader = "RETRO-ROULETTE-SEED\t1";
constexpr std::size_t kMaxPackageBytes = 16 * 1024;
constexpr std::size_t kMaxSeedBytes = 128;
constexpr std::size_t kMaxGames = 32;

bool validHex(std::string_view text, std::size_t length) {
    return text.size() == length && std::all_of(text.begin(), text.end(), [](unsigned char c) {
        return std::isxdigit(c) != 0;
    });
}
std::string toHex(std::string_view text) {
    constexpr char digits[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(text.size() * 2);
    for (const unsigned char c : text) {
        result.push_back(digits[c >> 4]);
        result.push_back(digits[c & 0x0F]);
    }
    return result;
}
std::optional<std::string> fromHex(std::string_view text) {
    if ((text.size() & 1u) != 0 || text.size() > kMaxSeedBytes * 2) return std::nullopt;
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    std::string result;
    result.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const int high = digit(text[i]);
        const int low = digit(text[i + 1]);
        if (high < 0 || low < 0) return std::nullopt;
        result.push_back(static_cast<char>((high << 4) | low));
    }
    if (result.empty()) return std::nullopt;
    return result;
}
template<typename T>
bool parseInteger(std::string_view text, T& value) {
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
bool validate(const SharedSeedPackage& package, std::string& error) {
    if (package.seed.empty() || package.seed.size() > kMaxSeedBytes) {
        error = "The shared seed must contain 1–128 bytes.";
        return false;
    }
    if (package.goal < 1 || package.goal > 100) {
        error = "The shared run must contain 1–100 levels.";
        return false;
    }
    if (package.startingLives < 1 || package.startingLives > 9) {
        error = "The shared run must start with 1–9 hearts.";
        return false;
    }
    if (package.rampStyle < RampStyle::Steady || package.rampStyle > RampStyle::None) {
        error = "The shared seed has an unknown ramp setting.";
        return false;
    }
    if (package.games.empty() || package.games.size() > kMaxGames) {
        error = "The shared seed must include 1–32 games.";
        return false;
    }
    bool hasPositiveWeight = false;
    std::unordered_set<std::string> seen;
    for (const auto& game : package.games) {
        std::string sha1 = game.sha1;
        std::transform(sha1.begin(), sha1.end(), sha1.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (game.fileSize <= 16 || !validHex(sha1, 40)) {
            error = "A shared game entry has an invalid ROM fingerprint.";
            return false;
        }
        if (!seen.insert(sha1).second) {
            error = "The shared seed lists the same ROM more than once.";
            return false;
        }
        if (game.selectionWeight < 0 || game.selectionWeight > 500) {
            error = "A shared game weight must be between 0% and 500%.";
            return false;
        }
        hasPositiveWeight = hasPositiveWeight || game.selectionWeight > 0;
    }
    if (!hasPositiveWeight) {
        error = "At least one shared game must have a positive weight.";
        return false;
    }
    return true;
}
} // namespace

std::optional<std::string> serializeSharedSeed(const SharedSeedPackage& package,
                                               std::string& error) {
    if (!validate(package, error)) return std::nullopt;
    std::ostringstream out;
    out << kHeader << '\n'
        << "seed\t" << toHex(package.seed) << '\n'
        << "goal\t" << package.goal << '\n'
        << "hearts\t" << package.startingLives << '\n'
        << "ramp\t" << static_cast<int>(package.rampStyle) << '\n';
    for (const auto& game : package.games) {
        std::string sha1 = game.sha1;
        std::transform(sha1.begin(), sha1.end(), sha1.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        out << "game\t" << game.fileSize << '\t' << sha1 << '\t'
            << game.selectionWeight << '\n';
    }
    out << "end\n";
    const std::string text = out.str();
    if (text.size() > kMaxPackageBytes) {
        error = "The shared seed file is too large.";
        return std::nullopt;
    }
    error.clear();
    return text;
}

std::optional<SharedSeedPackage> parseSharedSeed(const std::string& text,
                                                 std::string& error) {
    if (text.size() > kMaxPackageBytes) {
        error = "The shared seed file is too large.";
        return std::nullopt;
    }
    std::istringstream input(text);
    std::string line;
    if (!std::getline(input, line)) {
        error = "Not a supported Retro Roulette seed file (format version 1 expected).";
        return std::nullopt;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != kHeader) {
        error = "Not a supported Retro Roulette seed file (format version 1 expected).";
        return std::nullopt;
    }
    SharedSeedPackage package;
    bool gotSeed = false, gotGoal = false, gotHearts = false, gotRamp = false, gotEnd = false;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "end") {
            gotEnd = true;
            break;
        }
        const auto fields = splitTabs(line);
        if (fields.size() == 2 && fields[0] == "seed" && !gotSeed) {
            const auto value = fromHex(fields[1]);
            if (!value) { error = "The shared seed value is invalid."; return std::nullopt; }
            package.seed = *value;
            gotSeed = true;
        } else if (fields.size() == 2 && fields[0] == "goal" && !gotGoal) {
            if (!parseInteger(fields[1], package.goal)) { error = "The shared level count is invalid."; return std::nullopt; }
            gotGoal = true;
        } else if (fields.size() == 2 && fields[0] == "hearts" && !gotHearts) {
            if (!parseInteger(fields[1], package.startingLives)) { error = "The shared heart count is invalid."; return std::nullopt; }
            gotHearts = true;
        } else if (fields.size() == 2 && fields[0] == "ramp" && !gotRamp) {
            int value = -1;
            if (!parseInteger(fields[1], value)) { error = "The shared ramp setting is invalid."; return std::nullopt; }
            package.rampStyle = static_cast<RampStyle>(value);
            gotRamp = true;
        } else if (fields.size() == 4 && fields[0] == "game") {
            SharedSeedGame game;
            if (!parseInteger(fields[1], game.fileSize) || !parseInteger(fields[3], game.selectionWeight)) {
                error = "A shared game entry is invalid.";
                return std::nullopt;
            }
            game.sha1.assign(fields[2]);
            package.games.push_back(std::move(game));
        } else {
            error = "The shared seed file contains an unknown or duplicate field.";
            return std::nullopt;
        }
    }
    std::string extra;
    while (std::getline(input, extra)) {
        if (!extra.empty() && extra.back() == '\r') extra.pop_back();
        if (!extra.empty()) {
            error = "The shared seed file has data after its end marker.";
            return std::nullopt;
        }
    }
    if (!gotEnd || !gotSeed || !gotGoal || !gotHearts || !gotRamp) {
        error = "The shared seed file is incomplete.";
        return std::nullopt;
    }
    if (!validate(package, error)) return std::nullopt;
    error.clear();
    return package;
}
} // namespace rr
