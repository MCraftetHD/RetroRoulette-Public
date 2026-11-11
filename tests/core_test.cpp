#include "roulette_core.hpp"

#include <cstdlib>
#include <stdexcept>
#include <vector>

namespace {
void check(bool condition) { if (!condition) std::abort(); }
}

int main() {
    const std::vector<rr::Game> games{
        {"pac", "Pac-Man", "NES", 1, "", ""},
        {"cookie", "Yoshi's Cookie", "NES", 2, "", ""},
        {"woods", "Wario's Woods", "NES", 4, "", ""},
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
