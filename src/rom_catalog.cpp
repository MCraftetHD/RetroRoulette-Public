#include "rom_catalog.hpp"

#include <algorithm>
#include <array>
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
        {"The Adventures of Bayou Billy", "USA", 262160, "7ebcfdc5cebfcd64bb371ede1af42e1b36a7e3e1", 3,
         "Konami", "The Adventures of Bayou Billy", 1989, {"Action", "Adventure", "Beat ’em up"}},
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
        {"Sonic the Hedgehog", "World (Rev A)", 524288, "", 2,
         "Sega", "Sonic the Hedgehog", 1991, {"Action", "Platformer"}, "Genesis", 0xF9394E97u},
        {"Sonic the Hedgehog 2", "World (Rev A)", 1048576, "", 3,
         "Sega", "Sonic the Hedgehog", 1992, {"Action", "Platformer"}, "Genesis", 0x7B905383u},
        {"Knuckles in Sonic 2", "World", 3407872, "", 3,
         "Sega", "Sonic the Hedgehog", 1994, {"Action", "Platformer"}, "Genesis", 0x2AC1E7C6u},
        {"Sonic 3 & Knuckles", "World", 4194304, "", 4,
         "Sega", "Sonic the Hedgehog", 1994, {"Action", "Platformer"}, "Genesis", 0x63522553u},
        {"Sonic 3 & Knuckles", "Sega Classics Steam", 4194304, "", 4,
         "Sega", "Sonic the Hedgehog", 1994, {"Action", "Platformer"}, "Genesis", 0x0C06AA82u},
        {"Sonic the Hedgehog 3", "USA", 2097152, "", 3,
         "Sega", "Sonic the Hedgehog", 1994, {"Action", "Platformer"}, "Genesis", 0x9BC192CEu},
        {"Sonic & Knuckles", "World", 2097152, "", 4,
         "Sega", "Sonic the Hedgehog", 1994, {"Action", "Platformer"}, "Genesis", 0x0658F691u},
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

std::vector<DerivedRomImage> extractLockOnDerivedRoms(const std::uint8_t* data,
                                                      std::size_t size,
                                                      std::uint32_t crc32) {
    if (!data || size == 0) return {};
    if (crc32 == 0) crc32 = computeCrc32(data, size);

    struct SliceSpec {
        std::size_t offset;
        std::size_t length;
    };
    std::array<SliceSpec, 2> slices{};
    // Verified Sonic & Knuckles lock-on cartridge layouts. Each extracted
    // component is re-verified by byte size and CRC-32 against supportedRoms().
    if (size == 0x280000u && crc32 == 0xE01F6ED5u) {
        // S&K (2 MiB) + Sonic 1 REV00 (512 KiB)
        slices = {{{0u, 0x200000u}, {0x200000u, 0x80000u}}};
    } else if (size == 0x340000u && crc32 == 0x2AC1E7C6u) {
        // S&K (2 MiB) + Sonic 2 Rev A (1 MiB) (+ 256 KiB UPMEM at end)
        slices = {{{0u, 0x200000u}, {0x200000u, 0x100000u}}};
    } else if (size == 0x400000u && crc32 == 0x63522553u) {
        // S&K (2 MiB) + Sonic 3 (2 MiB)
        slices = {{{0u, 0x200000u}, {0x200000u, 0x200000u}}};
    } else {
        return {};
    }

    std::vector<DerivedRomImage> derived;
    derived.reserve(slices.size());
    for (const auto& slice : slices) {
        if (slice.offset + slice.length > size) continue;
        std::vector<std::uint8_t> bytes(data + slice.offset, data + slice.offset + slice.length);
        const std::uint32_t sliceCrc = computeCrc32(bytes.data(), bytes.size());
        const SupportedRom* catalog = findSupportedRom(bytes.size(), "", sliceCrc);
        if (!catalog) continue;
        derived.push_back(DerivedRomImage{catalog, std::move(bytes), sliceCrc});
    }
    return derived;
}
} // namespace rr
