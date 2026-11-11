#include "rom_catalog.hpp"

#include <algorithm>
#include <cctype>

namespace rr {
const std::vector<SupportedRom>& supportedRoms() {
    // Exact iNES 1.0 dump hashes. Metadata is from the public No-Intro-style
    // libretro database, not ROM data. Keep revisions deliberately explicit:
    // a matching filename or mapper is never enough to admit a ROM.
    static const std::vector<SupportedRom> catalog{
        {"Pac-Man", "USA (Namco)", 24592, "ef76cebddc57b7c96cfc95b55dcc712fd5934b2c", 1},
        {"Pac-Man", "Europe", 24592, "ec0402f21653ef0cbe91e5e67d76e84125712124", 1},
        {"Pac-Man", "Japan (English, Rev 1)", 24592, "64959ec22c24f28c6bd77352e848d091fd983440", 1},

        {"Wario’s Woods", "USA", 524304, "0d6bc457ca0da0210ff45f966dc8116e407e1336", 3},
        {"Wario’s Woods", "Europe", 524304, "a8bb6e01c1e996245652d183192a6131e4e1b840", 3},

        {"Yoshi’s Cookie", "USA", 196624, "b19b67e59dd6bab7977e24e0052de7b48ae214a4", 2},
        {"Yoshi’s Cookie", "Europe", 196624, "7b17dd55f534f87b977ebdc109c62bcfb1e70af3", 2},

        {"Super Mario Bros.", "World", 40976, "33d23c2f2cfa4c9efec87f7bc1321ce3ce6c89bd", 2},
        {"Duck Hunt", "World", 24592, "f5b310e71129315192c28ef457da16d5fb1bc91e", 1},

        {"Dr. Mario", "Europe", 65552, "e87d760b1c3402011ec0263a890e55d1e063b592", 2},
        {"Dr. Mario", "Japan/USA English", 65552, "d51bf5cabd06ffac94d3b72e6d9bbc0f014ecc9c", 2},
        {"Dr. Mario", "Japan/USA English Rev 1", 65552, "0f18c2a5760be0647339b0e3cab9183af86fdd8c", 2},

        {"The Legend of Zelda", "USA", 131088, "799459548f9636dd263200da494f04058f5540e2", 3},
        {"The Legend of Zelda", "USA Rev 1", 131088, "4671517d72d09799403f6c672cd2b395933e926e", 3},
        {"The Legend of Zelda", "Europe", 131088, "a91125826c13e9371d212fe1826a3bef40406d9b", 3},

        {"Metroid", "USA", 131088, "2080059bea4563ffff7535e6c0a0f3bc2f34b194", 4},
        {"Metroid", "Europe", 131088, "7081920bb09a0a8f38067c367340a3f5e8932c64", 4},

        {"Faxanadu", "USA", 262160, "2e2b95db2be615cf588f0d758e0f7b1ccd81590a", 4},
        {"Faxanadu", "USA Rev 1", 262160, "bfb085472127eecbe5d89cd8f35bfdda2b4153be", 4},
        {"Faxanadu", "Europe", 262160, "9c178d2247045f0569bb7a86ddd2600a55d25f12", 4},

        {"Yoshi", "USA", 163856, "71cc02d4a005c6ad71f1fbf2b3ccd890d65056a3", 2},
        {"Yoshi", "Japan (Yoshi no Tamago)", 163856, "b359987ad511b7fd37c75afd9d7446b359234a39", 2},

        {"Mega Man 3", "USA", 393232, "89bef00ad1c7beb94c072be644d715a233cb3a30", 4},
        {"Mega Man 3", "Europe", 393232, "526ad2304f3d6cf43f1447ebdfdae99c102d0f27", 4},
        {"Mega Man 3", "Europe Rev 1", 393232, "bbf743dad0c81139d82a45d1a13fac1386542324", 4},

        {"Gumshoe", "USA/Europe", 163856, "1bb98c1e8bc965394304e9556473b40d2459fccf", 3},
        {"Mother", "Japan", 393232, "abd9710251cc5c99152f87b0b4078a3a40fe2950", 4},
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
