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
        {"Excitebike", "Europe", 24592, "406542b9f2bd1b88ed6f3cfc58b6d55bbbbae2da", 2,
         "Nintendo", "Excitebike", 1984, {"Racing", "Sports"}},
        {"Mario & Yoshi", "Europe", 163856, "9ca35258a3637b43c45ef7f17a75c7b32ea969a8", 2,
         "Nintendo", "Yoshi", 1992, {"Puzzle", "Strategy"}},
        {"Metroid", "Europe", 131088, "3fee66db182cfcf38249815abacf579b933896cb", 4,
         "Nintendo", "Metroid", 1986, {"Action", "Adventure", "Platformer"}},
        {"Mike Tyson’s Punch-Out!!", "Europe (PRG 1)", 262160, "fad710ce737b489b35834aaf43d6660fc3a6b79f", 4,
         "Nintendo", "Punch-Out!!", 1987, {"Action", "Boxing", "Sports"}},
        {"Teenage Mutant Hero Turtles", "Europe", 262160, "1975dcab8a9ef18439fe7633b718ae283afcdd10", 4,
         "Konami", "Teenage Mutant Ninja Turtles", 1989, {"Action", "Platformer", "Side-scroller"}},
        {"Zelda II: The Adventure of Link", "Europe (PRG 2)", 262160, "354577d85f6cdaf105b708013b20ac936dc32fa1", 5,
         "Nintendo", "The Legend of Zelda", 1987, {"Action", "Adventure", "RPG"}},
        {"The Adventures of Bayou Billy", "USA", 262160, "7ebcfdc5cebfcd64bb371ede1af42e1b36a7e3e1", 3,
         "Konami", "The Adventures of Bayou Billy", 1989, {"Action", "Adventure", "Beat ’em up"}},
        {"Castlevania", "USA (PRG 1)", 131088, "0d6e5910d09cba12fb8b61123e6f3087a90f503c", 4,
         "Konami", "Castlevania", 1987, {"Action", "Platformer", "Side-scroller"}},
        {"Contra", "USA", 131088, "c9ea66bb7cb30ad5343f1721b1d4d3219859319b", 4,
         "Konami", "Contra", 1988, {"Action", "Run and gun", "Side-scroller"}},
        {"Donkey Kong Classics", "USA (legacy iNES header)", 65552, "c44b17be729ab8dbfa534d92d931503bb42e56d4", 2,
         "Nintendo", "Donkey Kong", 1988, {"Arcade", "Platformer"}},
        {"Ghosts’n Goblins (USA)", "USA", 131088, "1e7e0147dd9275737ca2143de2047cbc9bb12698", 5,
         "Capcom", "Ghosts’n Goblins", 1986, {"Action", "Platformer", "Side-scroller"}},
        {"Kirby’s Adventure", "USA (PRG 1)", 786448, "f324e7c8c3ad102ecdcca011ecc494f6f345d768", 2,
         "Nintendo", "Kirby", 1993, {"Action", "Platformer"}},
        {"Lemmings", "USA", 262160, "62e587ce49ff641fac3be1e6268d21038212d0fa", 3,
         "Sunsoft", "Lemmings", 1992, {"Puzzle", "Strategy"}},
        {"Metroid (USA)", "USA", 131088, "166a5b1344b17f98b6b18794094f745f8a7435b8", 4,
         "Nintendo", "Metroid", 1986, {"Action", "Adventure", "Platformer"}},
        {"Ninja Gaiden", "USA (alternate 2)", 262288, "82e8d9e63a2f7cdaefc89ca3a8946b793b15db76", 4,
         "Tecmo", "Ninja Gaiden", 1988, {"Action", "Platformer", "Side-scroller"}},
        {"Teenage Mutant Ninja Turtles", "USA", 262160, "6e4cd6fa5c1b2df9ea78f85b95599bc4585ce9bb", 4,
         "Konami", "Teenage Mutant Ninja Turtles", 1989, {"Action", "Adventure", "Platformer"}},
        {"Tetris", "USA", 49168, "a99f922e9da20b2a27e4398348505d2e9d15271b", 2,
         "Nintendo", "Tetris", 1989, {"Puzzle", "Strategy"}},
        {"Donkey Kong Country", "USA (Rev 2)", 4194304, "cd606e77ab2034438e06891cd2d067dad69b4d1a", 4,
         "Nintendo", "Donkey Kong", 1994, {"Action", "Platformer"}, "SNES"},
        {"Super Mario World", "USA", 524288, "6b47bb75d16514b6a476aa0c73a683a2a4c18765", 2,
         "Nintendo", "Super Mario", 1990, {"Action", "Platformer"}, "SNES"},
        {"Super Metroid", "USA / Europe VC", 3145728, "754bfab196c40799a74a79d2bf51dbb850163334", 5,
         "Nintendo", "Metroid", 1994, {"Action", "Adventure", "Platformer"}, "SNES"},
        {"Super Mario World 2: Yoshi’s Island", "USA (Rev 1)", 2097152,
         "34612a93741f156d6e497462ab7f253cb8a959a0", 3,
         "Nintendo", "Yoshi", 1995, {"Action", "Platformer"}, "SNES"},
        {"Teenage Mutant Ninja Turtles IV: Turtles in Time", "USA", 1048576,
         "4f8fc0f45023e0339e501054b253c33f479a001a", 3,
         "Konami", "Teenage Mutant Ninja Turtles", 1992, {"Action", "Beat 'em up"}, "SNES"},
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
