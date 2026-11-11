#include "roulette_core.hpp"
#include "rom_catalog.hpp"

#include <cstdlib>
#include <stdexcept>
#include <set>
#include <vector>

namespace {
void check(bool condition) { if (!condition) std::abort(); }
}

int main() {
    const auto* pacman = rr::findSupportedRom(24592, "ef76cebddc57b7c96cfc95b55dcc712fd5934b2c");
    check(pacman && pacman->gameTitle == "Pac-Man" && pacman->difficulty == 1);
    const auto* cookie = rr::findSupportedRom(196624, "b19b67e59dd6bab7977e24e0052de7b48ae214a4");
    check(cookie && cookie->gameTitle == "Yoshi’s Cookie" && cookie->difficulty == 2);
    const auto* woods = rr::findSupportedRom(524304, "0d6bc457ca0da0210ff45f966dc8116e407e1336");
    check(woods && woods->gameTitle == "Wario’s Woods" && woods->difficulty == 3);
    check(rr::findSupportedRom(24592, "0000000000000000000000000000000000000000") == nullptr);
    check(rr::findSupportedRom(24593, "ef76cebddc57b7c96cfc95b55dcc712fd5934b2c") == nullptr);
    std::set<std::string> catalogTitles;
    for (const auto& rom : rr::supportedRoms()) {
        check(rom.sha1.size() == 40 && rom.fileSize > 16 && rom.difficulty >= 1 && rom.difficulty <= 5);
        check(rr::findSupportedRom(rom.fileSize, rom.sha1) == &rom);
        catalogTitles.insert(rom.gameTitle);
    }
    check(catalogTitles.size() == 13);
    const std::vector<rr::Game> games{
        {"pac", "Pac-Man", "NES", 1, "", ""},
        {"cookie", "Yoshi's Cookie", "NES", 2, "", ""},
        {"woods", "Wario's Woods", "NES", 3, "", ""},
    };
    const std::vector<std::size_t> all{0, 1, 2};
    const auto first = rr::makeRun(games, all, 30, "fixed-seed");
    const auto second = rr::makeRun(games, all, 30, "fixed-seed");
    check(first.size() == 30);
    check(first.front().number == 1 && first.back().number == 30);
    for (std::size_t i = 0; i < first.size(); ++i) {
        check(first[i].gameIndex == second[i].gameIndex);
        check(first[i].pressure >= 1 && first[i].pressure <= 5);
        check(first[i].gameIndex < games.size());
    }
    const auto solo = rr::makeRun(games, {1}, 4, "solo");
    for (const auto& stage : solo) check(stage.gameIndex == 1);
    bool threw = false;
    try { (void)rr::makeRun(games, {}, 10, "empty"); }
    catch (const std::invalid_argument&) { threw = true; }
    check(threw);
}
