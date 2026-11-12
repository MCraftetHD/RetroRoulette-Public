#include "rom_patch.hpp"

namespace rr {
bool applyPacmanStartupPatch(std::vector<std::uint8_t>& rom) {
    // Exact catalogued iNES image: JMP $C250 at file offset 0x501. Redirect
    // that loop to $C4FD, the ROM's own Start-transition entry point.
    constexpr std::size_t offset = 0x501;
    constexpr std::uint8_t expected[] = {0x4C, 0x50, 0xC2};
    constexpr std::uint8_t replacement[] = {0x4C, 0xFD, 0xC4};
    if (rom.size() < offset + sizeof(expected)) return false;
    for (std::size_t i = 0; i < sizeof(expected); ++i) {
        if (rom[offset + i] != expected[i]) return false;
    }
    for (std::size_t i = 0; i < sizeof(replacement); ++i)
        rom[offset + i] = replacement[i];
    return true;
}

bool applyDrMarioStartupPatch(std::vector<std::uint8_t>& rom) {
    // Exact Dr. Mario (Europe) ROM, assembled against its matching EU source:
    // replace the title-loop Start-button test/back-edge at $9913 with two
    // increments of the existing mode byte and an RTS. The mode advances from
    // title (0) through the normal level-start entry (2); no pad state changes.
    constexpr std::size_t offset = 0x1923; // iNES header + ($9913 - $8000)
    constexpr std::uint8_t expected[] = {0xF0, 0x03, 0x4C, 0x91, 0x98};
    constexpr std::uint8_t replacement[] = {0xE6, 0x46, 0xE6, 0x46, 0x60};
    if (rom.size() < offset + sizeof(expected)) return false;
    for (std::size_t i = 0; i < sizeof(expected); ++i) {
        if (rom[offset + i] != expected[i]) return false;
    }
    for (std::size_t i = 0; i < sizeof(replacement); ++i)
        rom[offset + i] = replacement[i];
    return true;
}
} // namespace rr
