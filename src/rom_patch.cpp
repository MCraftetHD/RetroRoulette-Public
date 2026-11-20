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

bool applyMetroidAreaStartupPatch(std::vector<std::uint8_t>& rom) {
    // Exact catalogued Metroid (Europe) image. Replace AND #$3F; STA $74
    // at PRG file offset $D3D with LDA $FC; STA $74. The launcher holds the
    // selected area code in zero-page $FC during normal game initialization,
    // so all five selections share one native build.
    constexpr std::size_t offset = 0xD3D;
    constexpr std::uint8_t expected[] = {0x29, 0x3F, 0x85, 0x74};
    if (rom.size() < offset + sizeof(expected)) return false;
    for (std::size_t i = 0; i < sizeof(expected); ++i) {
        if (rom[offset + i] != expected[i]) return false;
    }
    rom[offset] = 0xA5;
    rom[offset + 1] = 0xFC;
    return true;
}

bool applyPunchOutOpponentStartupPatch(std::vector<std::uint8_t>& rom) {
    // Exact European PRG-1 image. At ROM offset $1AAFD, read the opponent
    // table index from selector byte $FC rather than the default $01. All
    // opponents then reuse one native executable and the game's own lookup.
    constexpr std::size_t offset = 0x1AAFD;
    constexpr std::uint8_t expected[] = {0xA5, 0x01};
    if (rom.size() < offset + sizeof(expected)) return false;
    if (rom[offset] != expected[0] || rom[offset + 1] != expected[1]) return false;
    rom[offset] = 0xA5;
    rom[offset + 1] = 0xFC;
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

bool applyGhostsNGoblinsStageStartupPatch(std::vector<std::uint8_t>& rom) {
    // Exact catalogued US image, Game Genie stage codes all target $C5F3,
    // the operand of LDA #$00 in the stage-start routine. Change the immediate
    // read to LDA $FC; runtime --window-input holds the selected 1..14 stage
    // code there. Keep the patch private to the derived ROM copy.
    constexpr std::size_t offset = 16 + 7 * 0x4000 + 0x5F2;
    constexpr std::uint8_t expected[] = {0xA9, 0x00};
    constexpr std::uint8_t replacement[] = {0xA5, 0xFC};
    if (rom.size() != 16 + 8 * 0x4000 || rom[offset] != expected[0] || rom[offset + 1] != expected[1])
        return false;
    rom[offset] = replacement[0];
    rom[offset + 1] = replacement[1];
    return true;
}

bool applyDonkeyKongClassicsHeaderFix(std::vector<std::uint8_t>& rom) {
    // This exact catalogued dump has a DiskDude! header tail, which old iNES
    // readers mistake for mapper bits (NESRecomp sees mapper 64). The game has
    // four 8 KiB CHR banks and switches them through CNROM, so its correct
    // mapper is 3, not the mapper-0 value in the damaged header. Repair both
    // fields in a private derived copy; the imported original stays untouched.
    constexpr std::uint8_t headerPrefix[] = {0x4E, 0x45, 0x53, 0x1A, 0x02, 0x04, 0x00};
    constexpr std::uint8_t legacyTail[] = {'D', 'i', 's', 'k', 'D', 'u', 'd', 'e', '!'};
    if (rom.size() < 16) return false;
    for (std::size_t i = 0; i < sizeof(headerPrefix); ++i)
        if (rom[i] != headerPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(legacyTail); ++i)
        if (rom[7 + i] != legacyTail[i]) return false;
    for (std::size_t i = 7; i < 16; ++i) rom[i] = 0;
    rom[6] = 0x30; // mapper 3 (CNROM): required for the game's four CHR banks
    return true;
}

bool applyTmnt4AreaPatch(std::vector<std::uint8_t>& rom) {
    // Patch the TMNT IV startup path at $00:A603 so the initial area is derived
    // from $7E:1786 (the drawn scene) instead of always incrementing area from
    // 0. The hosted read filter answers $1786 reads with the drawn scene index,
    // so area = scene + 1 and the game loads the drawn scene through its own
    // startup code:
    //
    //   $00:A603  A5 70 1A 85 70   LDA $70 / INC A / STA $70   (area++)
    //   $00:A603  AD 86 17 1A 85 70   LDA $1786 / INC A / STA $70  (area = scene+1)
    //
    // SEI at the end is dropped (RTL follows immediately) to keep the patch
    // the same length; interrupts are re-enabled by the caller's RTL path.
    constexpr std::size_t offset = 0x2603;
    constexpr std::uint8_t expected[] = {0xA5, 0x70, 0x1A, 0x85, 0x70, 0xA9, 0x01, 0x00, 0x85, 0x68, 0x64, 0x72, 0x64, 0x74, 0x64, 0x76, 0x64, 0x78};
    constexpr std::uint8_t replacement[] = {0xAD, 0x86, 0x17, 0x1A, 0x85, 0x70, 0xA9, 0x01, 0x00, 0x85, 0x68, 0x64, 0x72, 0x64, 0x74, 0x64, 0x76, 0x6B};
    if (rom.size() < offset + sizeof(expected)) return false;
    for (std::size_t i = 0; i < sizeof(expected); ++i)
        if (rom[offset + i] != expected[i]) return false;
    for (std::size_t i = 0; i < sizeof(replacement); ++i)
        rom[offset + i] = replacement[i];
    return true;
}

} // namespace rr
