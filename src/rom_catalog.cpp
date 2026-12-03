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
        {"Mario & Yoshi", "Europe", 163856, "9ca35258a3637b43c45ef7f17a75c7b32ea969a8", 2,
         "Nintendo", "Yoshi", 1992, {"Puzzle", "Strategy"}},
        {"Mike Tyson’s Punch-Out!!", "Europe (PRG 1)", 262160, "fad710ce737b489b35834aaf43d6660fc3a6b79f", 4,
         "Nintendo", "Punch-Out!!", 1987, {"Action", "Boxing", "Sports"}},
        {"Zelda II: The Adventure of Link", "Europe (PRG 2)", 262160, "354577d85f6cdaf105b708013b20ac936dc32fa1", 5,
         "Nintendo", "The Legend of Zelda", 1987, {"Action", "Adventure", "RPG"}},
        {"Kirby’s Adventure", "USA (PRG 1)", 786448, "f324e7c8c3ad102ecdcca011ecc494f6f345d768", 2,
         "Nintendo", "Kirby", 1993, {"Action", "Platformer"}},
        {"Mega Man", "USA", 131088, "f0cc04fbebb2552687309da9af94750f7161d722", 4,
         "Capcom", "Mega Man", 1987, {"Action", "Platformer"}},
        {"Mega Man 2", "USA", 262160, "6b5b9235c3f630486ed8f07a133b044eaa2e22b2", 4,
         "Capcom", "Mega Man", 1989, {"Action", "Platformer"}},
        {"Mega Man 3", "USA", 393232, "53197445e137e47a73fd4876b87e288ed0fed5c6", 4,
         "Capcom", "Mega Man", 1990, {"Action", "Platformer"}},
        {"Mega Man 4", "USA", 524304, "2ae9a049dafc8c7577584b4b9256f7ef8932b29c", 4,
         "Capcom", "Mega Man", 1992, {"Action", "Platformer"}},
        {"Mega Man 5", "USA", 524304, "1748e9b6ecff0c01dd14ecc7a48575e74f88b778", 4,
         "Capcom", "Mega Man", 1992, {"Action", "Platformer"}},
        {"Mega Man 6", "USA", 524304, "32774f6a0982534272679ac424c4191f1be5f689", 4,
         "Capcom", "Mega Man", 1994, {"Action", "Platformer"}},
        {"Ninja Gaiden", "USA (alternate 2)", 262288, "82e8d9e63a2f7cdaefc89ca3a8946b793b15db76", 4,
         "Tecmo", "Ninja Gaiden", 1988, {"Action", "Platformer", "Side-scroller"}},
        {"Tetris", "USA", 49168, "a99f922e9da20b2a27e4398348505d2e9d15271b", 2,
         "Nintendo", "Tetris", 1989, {"Puzzle", "Strategy"}},
        {"Donkey Kong Country", "USA (Rev 2)", 4194304, "cd606e77ab2034438e06891cd2d067dad69b4d1a", 4,
         "Nintendo", "Donkey Kong", 1994, {"Action", "Platformer"}, "SNES"},
        {"Super Mario World", "USA", 524288, "6b47bb75d16514b6a476aa0c73a683a2a4c18765", 2,
         "Nintendo", "Super Mario", 1990, {"Action", "Platformer"}, "SNES"},
        {"Super Mario World 2: Yoshi’s Island", "USA (Rev 1)", 2097152,
         "34612a93741f156d6e497462ab7f253cb8a959a0", 3,
         "Nintendo", "Yoshi", 1995, {"Action", "Platformer"}, "SNES"},
        {"Teenage Mutant Ninja Turtles IV: Turtles in Time", "USA", 1048576,
         "4f8fc0f45023e0339e501054b253c33f479a001a", 3,
         "Konami", "Teenage Mutant Ninja Turtles", 1992, {"Action", "Beat 'em up"}, "SNES"},
        {"Super Bomberman", "USA", 524288,
         "5b99127cb3c60c5ebce11d9b91bd09914ebc53f2", 3,
         "Hudson Soft", "Bomberman", 1993, {"Action", "Arcade", "Maze"}, "SNES", 0x63A8E2C6u},
        {"Super Bomberman 2", "USA", 1048576,
         "14e4d0b3d00fd04f996eea86daa485a35e501853", 3,
         "Hudson Soft", "Bomberman", 1994, {"Action", "Arcade", "Maze"}, "SNES", 0x9C1F11E4u},
        {"Super Bomberman 3", "Japan", 1572864,
         "cf2d907848a4619b4aea0ef61526a4c44a82f905", 3,
         "Hudson Soft", "Bomberman", 1995, {"Action", "Arcade", "Maze"}, "SNES", 0x9ECB0FE6u},
        {"Super Bomberman 4", "Japan", 2097152,
         "ff580e5a990b1eb4026fdc3669ec6f4a750b6309", 4,
         "Hudson Soft", "Bomberman", 1996, {"Action", "Arcade", "Maze"}, "SNES", 0x3BBAEB19u},
        {"Super Bomberman 5", "Japan", 2097152,
         "e2dd2f062d3b41f7550fdbc5f7e2b7d0c8ac684c", 4,
         "Hudson Soft", "Bomberman", 1997, {"Action", "Arcade", "Maze"}, "SNES", 0x06B1F0F5u},
        {"Arkanoid: Doh It Again", "USA", 524288,
         "6b08e8fa5c17aa3b435bf611aae7db0abb0a878e", 3,
         "Taito", "Arkanoid", 1997, {"Action", "Arcade"}, "SNES", 0xB50503A0u},
        {"Bust-A-Move", "USA", 524288,
         "43b8da73ee83c82b3a70092503f26c73e2333eee", 2,
         "Taito", "Bust-A-Move", 1995, {"Puzzle", "Arcade"}, "SNES", 0x3266FD23u},
        {"Contra III: The Alien Wars", "USA", 1048576,
         "265886e3f665adf2507e7b2f08b6b2ed9d0018b2", 5,
         "Konami", "Contra", 1992, {"Action", "Shooter", "Run & Gun"}, "SNES", 0x84DA7CFEu},
        {"Donkey Kong Country 2: Diddy’s Kong Quest", "USA (En,Fr) (Rev 1)", 4194304,
         "69d0f91bfd05837b44023e33a6699aa28fca19cb", 4,
         "Nintendo", "Donkey Kong", 1995, {"Action", "Platformer"}, "SNES", 0x4E2D90F4u},
        {"Donkey Kong Country 3: Dixie Kong’s Double Trouble!", "USA (En,Fr)", 4194304,
         "d737e90d91dba8620fd5c2985eb6ff2cda7f23f9", 4,
         "Nintendo", "Donkey Kong", 1996, {"Action", "Platformer"}, "SNES", 0x448EEC19u},
        {"Mega Man 7", "USA", 2097152,
         "6e7c9c9dd397f771303ee4aec29d106b9f86c832", 4,
         "Capcom", "Mega Man", 1995, {"Action", "Platformer"}, "SNES", 0x2D947536u},
        {"Mega Man X", "USA (Rev 1)", 1572864,
         "c65216760ba99178100a10d98457cf11496c2097", 3,
         "Capcom", "Mega Man X", 1993, {"Action", "Platformer"}, "SNES", 0xDED53C64u},
        {"Mega Man X2", "USA", 1572864,
         "637079014421563283cded6aeaa0604597b2e33c", 4,
         "Capcom", "Mega Man X", 1994, {"Action", "Platformer"}, "SNES", 0x947B0355u},
        {"Mega Man X3", "USA", 2097152,
         "b226f7ec59283b05c1e276e2f433893f45027cac", 4,
         "Capcom", "Mega Man X", 1995, {"Action", "Platformer"}, "SNES", 0xFA0FE671u},
        {"The Jungle Book", "USA", 2097152,
         "f9dbb76fb1a62d47f8de4e7db46bfbcb1a038ca5", 4,
         "Virgin Interactive", "The Jungle Book", 1994, {"Action", "Platformer"}, "SNES", 0x3511EFB3u},
        {"The Lion King", "USA", 3145728,
         "e5319132495fd34d03f141962d9d6e3d76fe7b02", 4,
         "Westwood Studios", "The Lion King", 1994, {"Action", "Platformer"}, "SNES", 0xC8FBFAA8u},
        {"Kirby Super Star", "USA", 4194304,
         "cca1e67fa230bf4f60154f5ea55d06568229dc5d", 3,
         "Nintendo", "Kirby", 1996, {"Action", "Platformer"}, "SNES", 0x89D0F7DCu},
        {"Kirby’s Dream Course", "USA", 1048576,
         "e1f29ad02981ec84156b2dc8fb95b2182dc8cd82", 3,
         "Nintendo", "Kirby", 1994, {"Sports", "Action", "Puzzle"}, "SNES", 0xDF8153D9u},
        {"Super Castlevania IV", "USA", 1048576,
         "684c1dfaff8e5999422c24d48054d96bb12da2f4", 4,
         "Konami", "Castlevania", 1991, {"Action", "Platformer"}, "SNES", 0xB64FFB12u},
        {"Super Ghouls ’N Ghosts", "USA", 1048576,
         "f12280b13eea88ca03d700b75cf3c13a0e13f3bc", 5,
         "Capcom", "Ghosts 'n Goblins", 1991, {"Action", "Platformer"}, "SNES", 0x6AABA901u},
        {"Super Mario All-Stars", "USA", 2097152,
         "c05817c5b7df2fbfe631563e0b37237156a8f6b6", 3,
         "Nintendo", "Super Mario", 1993, {"Action", "Platformer"}, "SNES", 0x925637C7u},
        {"Sonic the Hedgehog", "World (S&K Lock-On)", 2621440, "", 2,
         "Sega", "Sonic the Hedgehog", 1991, {"Action", "Platformer"}, "Genesis", 0xE01F6ED5u},
        {"Knuckles in Sonic 2", "World", 3407872, "", 3,
         "Sega", "Sonic the Hedgehog", 1994, {"Action", "Platformer"}, "Genesis", 0x2AC1E7C6u},
        {"Sonic 3 & Knuckles", "World", 4194304, "", 4,
         "Sega", "Sonic the Hedgehog", 1994, {"Action", "Platformer"}, "Genesis", 0x63522553u},
        {"Sonic the Hedgehog 3", "USA", 2097152, "", 3,
         "Sega", "Sonic the Hedgehog", 1994, {"Action", "Platformer"}, "Genesis", 0x9BC192CEu},
        /* Game Boy. Handheld DMG cartridges only: gbcllr recompiles these to
         * native code, and the SGB-enhanced images below are still plain DMG
         * cartridges -- they merely advertise Super Game Boy borders. */
        {"Bubble Bobble", "USA, Europe", 131072, "569881bea21cf5fd542ff3dfc40e1626c6748ceb", 2,
         "Taito", "Bubble Bobble", 1991, {"Action", "Arcade", "Platformer"}, "GB", 0xD516841Du},
        {"Bubble Bobble Part 2", "USA, Europe", 131072, "e258d852713f392454d4291032ce50ad325aba86", 3,
         "Taito", "Bubble Bobble", 1993, {"Action", "Arcade", "Platformer"}, "GB", 0x4106D781u},
        {"Donkey Kong Land 2", "USA, Europe", 524288, "89cc4f01653a6105ee5c00e10fc65aa1437fd320", 3,
         "Rare", "Donkey Kong", 1996, {"Action", "Platformer"}, "GB", 0x2827E5D4u},
        {"Donkey Kong Land III", "USA, Europe", 524288, "a33f10194b5b228863c04abd0e65c7cc5d73fc3e", 4,
         "Rare", "Donkey Kong", 1997, {"Action", "Platformer"}, "GB", 0xB40C159Cu},
        {"Super Mario Land 2: 6 Golden Coins", "USA, Europe", 524288,
         "bba408539ecbf8d322324956d859bc86e2a9977b", 2,
         "Nintendo", "Super Mario", 1992, {"Action", "Platformer"}, "GB", 0xD5EC24E4u},
        {"Wario Land II", "USA, Europe", 1048576, "c65820b2e52d00e6ce60e0a432fab002fec4386f", 2,
         "Nintendo", "Wario", 1998, {"Action", "Platformer"}, "GB", 0x9C54358Du},
    };
    return catalog;
}

std::uint32_t crc32Update(std::uint32_t crc, const std::uint8_t* data, std::size_t size) {
    crc = ~crc;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

std::uint32_t computeCrc32(const std::uint8_t* data, std::size_t size) {
    return crc32Update(0u, data, size);
}

const SupportedRom* findSupportedRom(std::uint64_t fileSize,
                                     const std::string& sha1,
                                     std::uint32_t crc32) {
    std::string normalized = sha1;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto& catalog = supportedRoms();
    const auto found = std::find_if(catalog.begin(), catalog.end(), [&](const SupportedRom& rom) {
        if (rom.fileSize != fileSize) return false;
        if (!rom.sha1.empty()) return rom.sha1 == normalized;
        return rom.crc32 != 0 && crc32 != 0 && rom.crc32 == crc32;
    });
    return found == catalog.end() ? nullptr : &*found;
}
} // namespace rr
