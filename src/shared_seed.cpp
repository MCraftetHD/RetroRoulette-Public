#include "shared_seed.hpp"
#include "rom_catalog.hpp"

#include <algorithm>
#include <array>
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
    if (package.startingLives < 1 || package.startingLives > 20) {
        error = "The shared run must start with 1–20 hearts.";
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
    if (package.blind) out << "blind\t1\n";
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
        } else if (fields.size() == 2 && fields[0] == "blind") {
            int value = -1;
            if (!parseInteger(fields[1], value) || (value != 0 && value != 1)) {
                error = "The shared blind-mode setting is invalid.";
                return std::nullopt;
            }
            package.blind = (value == 1);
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

namespace {
constexpr std::string_view kSharePrefix = "RR1-";
constexpr char kB64Url[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::uint16_t crc16(const std::vector<std::uint8_t>& data) {
    std::uint16_t crc = 0xFFFFu;
    for (const std::uint8_t byte : data) {
        crc ^= static_cast<std::uint16_t>(byte) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000u) ? static_cast<std::uint16_t>((crc << 1) ^ 0x1021u)
                                    : static_cast<std::uint16_t>(crc << 1);
        }
    }
    return crc;
}

std::string encodeBase64Url(const std::vector<std::uint8_t>& bytes) {
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::uint32_t b0 = bytes[i];
        const bool hasB1 = i + 1 < bytes.size();
        const bool hasB2 = i + 2 < bytes.size();
        const std::uint32_t b1 = hasB1 ? bytes[i + 1] : 0u;
        const std::uint32_t b2 = hasB2 ? bytes[i + 2] : 0u;
        const std::uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kB64Url[(triple >> 18) & 0x3Fu]);
        out.push_back(kB64Url[(triple >> 12) & 0x3Fu]);
        if (hasB1) out.push_back(kB64Url[(triple >> 6) & 0x3Fu]);
        if (hasB2) out.push_back(kB64Url[triple & 0x3Fu]);
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> decodeBase64Url(std::string_view encoded) {
    if (encoded.empty() || (encoded.size() % 4) == 1) return std::nullopt;
    const auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-') return 62;
        if (c == '_') return 63;
        return -1;
    };
    std::vector<std::uint8_t> out;
    out.reserve((encoded.size() * 3) / 4);
    for (std::size_t i = 0; i < encoded.size(); i += 4) {
        const std::size_t rem = encoded.size() - i;
        const int v0 = val(encoded[i]);
        const int v1 = val(encoded[i + 1]);
        const int v2 = rem >= 3 ? val(encoded[i + 2]) : 0;
        const int v3 = rem >= 4 ? val(encoded[i + 3]) : 0;
        if (v0 < 0 || v1 < 0 || (rem >= 3 && v2 < 0) || (rem >= 4 && v3 < 0)) return std::nullopt;
        const std::uint32_t triple = (static_cast<std::uint32_t>(v0) << 18) |
                                     (static_cast<std::uint32_t>(v1) << 12) |
                                     (static_cast<std::uint32_t>(v2) << 6) |
                                     static_cast<std::uint32_t>(v3);
        out.push_back(static_cast<std::uint8_t>((triple >> 16) & 0xFFu));
        if (rem >= 3) out.push_back(static_cast<std::uint8_t>((triple >> 8) & 0xFFu));
        if (rem >= 4) out.push_back(static_cast<std::uint8_t>(triple & 0xFFu));
    }
    return out;
}

std::string_view trimView(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}
} // namespace

bool looksLikeShareCode(std::string_view text) {
    const auto trimmed = trimView(text);
    return trimmed.size() > kSharePrefix.size() && trimmed.substr(0, kSharePrefix.size()) == kSharePrefix;
}

std::optional<std::string> encodeShareCode(const SharedSeedPackage& package,
                                           std::string& error) {
    if (!validate(package, error)) return std::nullopt;
    std::vector<std::uint8_t> bytes;
    bytes.reserve(8 + package.seed.size() + package.games.size() * 10);
    bytes.push_back(0x01u);
    const std::uint8_t flags = static_cast<std::uint8_t>(
        (package.blind ? 0x01u : 0x00u) |
        ((static_cast<unsigned>(package.rampStyle) & 0x03u) << 1));
    bytes.push_back(flags);
    bytes.push_back(static_cast<std::uint8_t>(package.goal));
    bytes.push_back(static_cast<std::uint8_t>(package.startingLives));
    bytes.push_back(static_cast<std::uint8_t>(package.seed.size()));
    bytes.insert(bytes.end(), package.seed.begin(), package.seed.end());
    bytes.push_back(static_cast<std::uint8_t>(package.games.size()));
    for (const auto& game : package.games) {
        const auto hexNibble = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        for (std::size_t i = 0; i < 16; i += 2) {
            const int hi = hexNibble(game.sha1[i]);
            const int lo = hexNibble(game.sha1[i + 1]);
            if (hi < 0 || lo < 0) {
                error = "A shared game entry has an invalid ROM fingerprint.";
                return std::nullopt;
            }
            bytes.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
        }
        const std::uint16_t weight = static_cast<std::uint16_t>(game.selectionWeight);
        bytes.push_back(static_cast<std::uint8_t>((weight >> 8) & 0xFFu));
        bytes.push_back(static_cast<std::uint8_t>(weight & 0xFFu));
    }
    const std::uint16_t sum = crc16(bytes);
    bytes.push_back(static_cast<std::uint8_t>((sum >> 8) & 0xFFu));
    bytes.push_back(static_cast<std::uint8_t>(sum & 0xFFu));
    error.clear();
    return std::string(kSharePrefix) + encodeBase64Url(bytes);
}

std::optional<SharedSeedPackage> decodeShareCode(std::string_view text,
                                                 std::string& error) {
    const auto trimmed = trimView(text);
    if (!looksLikeShareCode(trimmed)) {
        error = "Not a Retro Roulette share code (expected an RR1-... code).";
        return std::nullopt;
    }
    const auto decoded = decodeBase64Url(trimmed.substr(kSharePrefix.size()));
    if (!decoded || decoded->size() < 9) {
        error = "The share code is invalid or incomplete.";
        return std::nullopt;
    }
    const std::vector<std::uint8_t> payload(decoded->begin(), decoded->end() - 2);
    const std::uint16_t expectedCrc = static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>((*decoded)[decoded->size() - 2]) << 8) |
        static_cast<std::uint16_t>((*decoded)[decoded->size() - 1]));
    if (crc16(payload) != expectedCrc) {
        error = "The share code failed its integrity check; make sure the entire code was copied.";
        return std::nullopt;
    }
    if (payload[0] != 0x01u) {
        error = "This share code uses an unsupported format version.";
        return std::nullopt;
    }
    const std::uint8_t flags = payload[1];
    SharedSeedPackage package;
    package.blind = (flags & 0x01u) != 0u;
    package.rampStyle = static_cast<RampStyle>((flags >> 1) & 0x03u);
    package.goal = payload[2];
    package.startingLives = payload[3];
    const std::size_t seedLen = payload[4];
    std::size_t cursor = 5;
    if (seedLen == 0 || cursor + seedLen + 1 > payload.size()) {
        error = "The share code is truncated.";
        return std::nullopt;
    }
    package.seed.assign(reinterpret_cast<const char*>(payload.data() + cursor), seedLen);
    cursor += seedLen;
    const std::size_t gameCount = payload[cursor++];
    if (gameCount == 0 || cursor + gameCount * 10 != payload.size()) {
        error = "The share code has an invalid game list.";
        return std::nullopt;
    }
    const auto& catalog = supportedRoms();
    constexpr char hexDigits[] = "0123456789abcdef";
    package.games.reserve(gameCount);
    for (std::size_t i = 0; i < gameCount; ++i) {
        std::string prefixHex;
        prefixHex.reserve(16);
        for (int b = 0; b < 8; ++b) {
            const std::uint8_t byte = payload[cursor++];
            prefixHex.push_back(hexDigits[byte >> 4]);
            prefixHex.push_back(hexDigits[byte & 0x0Fu]);
        }
        const int weight = (static_cast<int>(payload[cursor]) << 8) | static_cast<int>(payload[cursor + 1]);
        cursor += 2;
        const auto found = std::find_if(catalog.begin(), catalog.end(), [&](const SupportedRom& rom) {
            return rom.sha1.size() >= 16 && rom.sha1.compare(0, 16, prefixHex) == 0;
        });
        if (found == catalog.end()) {
            error = "This share code includes a game not supported by this version of Retro Roulette.";
            return std::nullopt;
        }
        package.games.push_back({found->fileSize, found->sha1, weight});
    }
    if (!validate(package, error)) return std::nullopt;
    error.clear();
    return package;
}
} // namespace rr
