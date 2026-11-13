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

bool applySuperMarioBrosStartupPatch(std::vector<std::uint8_t>& rom) {
    // Exact catalogued SMB (Europe, alternate 1) ROM. At CPU $824F the title
    // menu conditionally jumps to loc_start_or_continue_game ($82D8) for Start
    // or A+Start. Force A=0 and take that same new-game path, avoiding the
    // continue-world branch and leaving the player's controller untouched.
    constexpr std::size_t offset = 0x25F; // iNES header + ($824F - $8000)
    constexpr std::uint8_t expected[] = {0xF0, 0x04, 0xC9, 0x90, 0xD0};
    constexpr std::uint8_t replacement[] = {0xA9, 0x00, 0x4C, 0xD8, 0x82};
    if (rom.size() < offset + sizeof(expected)) return false;
    for (std::size_t i = 0; i < sizeof(expected); ++i) {
        if (rom[offset + i] != expected[i]) return false;
    }
    for (std::size_t i = 0; i < sizeof(replacement); ++i)
        rom[offset + i] = replacement[i];
    return true;
}
} // namespace rr
