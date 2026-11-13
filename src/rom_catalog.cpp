#include "rom_catalog.hpp"

#include <algorithm>
#include <cctype>

namespace rr {
const std::vector<SupportedRom>& supportedRoms() {
    // Exact files provided in the Retro Roulette repository as the initial
    // native-recompilation test set. Do not broaden this allowlist by filename
    // or mapper: each accepted image needs an explicit reviewed hash entry.
    static const std::vector<SupportedRom> catalog{
        {"Pac-Man", "Repository test ROM", 24592, "e7d818e128593109b5c480497a050facc0744f1b", 1,
         "Namco", "Pac-Man", 1984, {"Action", "Arcade", "Maze"}},
        {"Wario’s Woods", "Repository test ROM", 524304, "f0ba657b91d96062d9dbfbaea81bf6ad4b3e5023", 3,
         "Nintendo", "Wario", 1994, {"Action", "Puzzle"}},
        {"Yoshi’s Cookie", "Repository test ROM", 196624, "f766507accc0976202c0124d991ddac182cd1aa8", 2,
         "Nintendo", "Yoshi", 1992, {"Puzzle", "Strategy"}},
        {"Dr. Mario", "Europe", 65552, "5911a6fe7a20a514f130fbca3b9ef5e8481fd9f2", 4,
         "Nintendo", "Dr. Mario", 1990, {"Puzzle", "Strategy"}},
        {"Super Mario Bros.", "Europe (alternate 1)", 40976, "353bc2203f8626c5a52cf1e47264acad07503c01", 3,
         "Nintendo", "Super Mario Bros.", 1987, {"Action", "Platformer", "Side-scroller"}},
    };
    return catalog;
}

const SupportedRom* findSupportedRom(std::uint64_t fileSize, const std::string& sha1) {
    std::string normalized = sha1;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto& catalog = supportedRoms();
    const auto found = std::find_if(catalog.begin(), catalog.end(), [&](const SupportedRom& rom) {
        return rom.fileSize == fileSize && rom.sha1 == normalized;
    });
    return found == catalog.end() ? nullptr : &*found;
}
} // namespace rr
