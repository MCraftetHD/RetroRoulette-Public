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
    // Hosted selection uses normal controller startup and scalar scene reads.
    // Keep runtime bytes identical to the cartridge used for code generation.
    (void)rom;
    return true;
}

bool applyZelda2StageStartupPatch(std::vector<std::uint8_t>& rom) {
    // Exact catalogued Zelda II: The Adventure of Link (Europe, PRG 2) image:
    // 262,160 bytes (iNES1 header: 8x16K PRG, 16x8K CHR, flags6=0x12).
    // 1. Repair header byte 8 (0 -> 1 = 8 KiB SKROM WRAM) so CHR banks >= $10
    //    in Palaces 3-6 do not bank-switch $6000-$7FFF WRAM into empty RAM.
    // 2. Pre-fill save slot 0 name "LINK    " at b5:$BB0D..$BB14.
    // 3. Hook b0:$AA3F (RTS after new-game init) to JMP $AA42, where 236 bytes
    //    of stage-injection code apply $06E0..$06FD when armed ($06FC=$5A/$A5).
    // 4. Hook b7:$E155 (side-view screen-edge exit check) to block walking off
    //    the left edge in overworld random encounters ($06FD=$A5 && $0748=$3E).
    constexpr std::size_t expectedSize = 16 + 8 * 0x4000 + 16 * 0x2000;
    constexpr std::size_t nameOffset = 16 + 5 * 0x4000 + 0x3B0D;
    constexpr std::size_t jumpOffset = 16 + 0x2A3F;
    constexpr std::size_t hookOffset = 16 + 0x2A42;
    constexpr std::size_t leftHookOffset = 16 + 7 * 0x4000 + 0x2155;
    constexpr std::size_t leftGuardOffset = 16 + 7 * 0x4000 + 0x3EAE;
    constexpr std::size_t leftTailOffset = 16 + 7 * 0x4000 + 0x3F4C;
    constexpr std::uint8_t headerPrefix[] = {0x4E, 0x45, 0x53, 0x1A, 0x08, 0x10, 0x12, 0x00, 0x00};
    constexpr std::uint8_t linkName[] = {0xE5, 0xE2, 0xE7, 0xE4, 0xF4, 0xF4, 0xF4, 0xF4};
    constexpr std::uint8_t hookCode[] = {
        0xAD, 0xFC, 0x06, 0xC9, 0x5A, 0xF0, 0x03, 0x4C, 0x2D, 0xAB, 0xAD, 0xFD, 0x06, 0xC9, 0xA5, 0xF0,
        0x03, 0x4C, 0x2D, 0xAB, 0xA9, 0x00, 0x8D, 0xFC, 0x06, 0xAD, 0xE0, 0x06, 0x8D, 0x06, 0x07, 0xAD,
        0xE1, 0x06, 0x8D, 0x07, 0x07, 0xAD, 0xE2, 0x06, 0x8D, 0x6C, 0x05, 0xAD, 0xE3, 0x06, 0x8D, 0x61,
        0x05, 0xAD, 0xE4, 0x06, 0x8D, 0x5C, 0x07, 0xAD, 0xE5, 0x06, 0x8D, 0x01, 0x07, 0xAD, 0xE6, 0x06,
        0x8D, 0x48, 0x07, 0xAE, 0xE4, 0x06, 0x8A, 0x9D, 0xA5, 0x69, 0xF0, 0x03, 0x38, 0xE9, 0x01, 0x9D,
        0x89, 0x69, 0x9D, 0x7B, 0x69, 0x8A, 0x18, 0x69, 0x01, 0x9D, 0x90, 0x69, 0xA9, 0x0B, 0x9D, 0x97,
        0x69, 0xA9, 0x06, 0x9D, 0x9E, 0x69, 0x9D, 0x82, 0x69, 0xA9, 0x02, 0x9D, 0xBA, 0x69, 0xA9, 0x00,
        0x9D, 0xAC, 0x69, 0x9D, 0xB3, 0x69, 0xAD, 0xE7, 0x06, 0x8D, 0x77, 0x07, 0xAD, 0xE8, 0x06, 0x8D,
        0x78, 0x07, 0xAD, 0xE9, 0x06, 0x8D, 0x79, 0x07, 0xA2, 0x07, 0xBD, 0xEA, 0x06, 0x9D, 0x7B, 0x07,
        0xCA, 0x10, 0xF7, 0xAD, 0xF2, 0x06, 0x8D, 0x83, 0x07, 0xAD, 0xF3, 0x06, 0x8D, 0x84, 0x07, 0xA2,
        0x00, 0xA9, 0x00, 0x0E, 0xF4, 0x06, 0x2A, 0x9D, 0x85, 0x07, 0xE8, 0xE0, 0x08, 0xD0, 0xF2, 0xAD,
        0xF5, 0x06, 0x8D, 0x93, 0x07, 0xAD, 0xF6, 0x06, 0x8D, 0x96, 0x07, 0xAD, 0xF7, 0x06, 0x8D, 0x73,
        0x07, 0xAD, 0xF8, 0x06, 0x8D, 0x74, 0x07, 0xAD, 0xFA, 0x06, 0x8D, 0x5B, 0x07, 0xAD, 0xF9, 0x06,
        0xF0, 0x02, 0x85, 0x4D, 0xAD, 0xFB, 0x06, 0xF0, 0x02, 0x85, 0x29, 0xA9, 0x00, 0x8D, 0x28, 0x07,
        0x8D, 0x2A, 0x07, 0x8D, 0x04, 0x07, 0xA9, 0x07, 0x8D, 0x36, 0x07, 0x60,
    };
    constexpr std::uint8_t leftOrig[] = {0xA5, 0xC8, 0xAC, 0x28, 0x07};
    constexpr std::uint8_t leftHook[] = {0x4C, 0xAE, 0xFE, 0xEA, 0xEA};
    constexpr std::uint8_t leftGuardCode[] = {
        0xAD, 0xFD, 0x06, 0xC9, 0xA5, 0xD0, 0x13,
        0xAD, 0x48, 0x07, 0xC9, 0x3E, 0xD0, 0x0C,
        0xA5, 0x3B, 0x30, 0x0B, 0xD0, 0x06,
        0xA5, 0x4D, 0xC9, 0x10, 0x90, 0x03,
        0x4C, 0x4C, 0xFF,
        0x4C, 0x54, 0xFF,
    };
    constexpr std::uint8_t leftTailCode[] = {
        0xA5, 0xC8, 0xAC, 0x28, 0x07, 0x4C, 0x5A, 0xE1,
        0xA9, 0x10, 0x85, 0x4D, 0xA9, 0x00, 0x85, 0x3B,
        0x85, 0x70, 0xA5, 0xC8, 0x29, 0xF3, 0x85, 0xC8,
        0xAC, 0x28, 0x07, 0x4C, 0x5A, 0xE1,
    };
    if (rom.size() != expectedSize) return false;
    for (std::size_t i = 0; i < sizeof(headerPrefix); ++i)
        if (rom[i] != headerPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(linkName); ++i)
        if (rom[nameOffset + i] != 0xF4) return false;
    if (rom[jumpOffset] != 0x60 || rom[jumpOffset + 1] != 0xFF || rom[jumpOffset + 2] != 0xFF)
        return false;
    for (std::size_t i = 0; i < sizeof(hookCode); ++i)
        if (rom[hookOffset + i] != 0xFF) return false;
    for (std::size_t i = 0; i < sizeof(leftOrig); ++i)
        if (rom[leftHookOffset + i] != leftOrig[i]) return false;
    for (std::size_t i = 0; i < sizeof(leftGuardCode); ++i)
        if (rom[leftGuardOffset + i] != 0xFF) return false;
    for (std::size_t i = 0; i < sizeof(leftTailCode); ++i)
        if (rom[leftTailOffset + i] != 0xFF) return false;

    rom[8] = 0x01;
    for (std::size_t i = 0; i < sizeof(linkName); ++i)
        rom[nameOffset + i] = linkName[i];
    rom[jumpOffset] = 0x4C;
    rom[jumpOffset + 1] = 0x42;
    rom[jumpOffset + 2] = 0xAA;
    for (std::size_t i = 0; i < sizeof(hookCode); ++i)
        rom[hookOffset + i] = hookCode[i];
    for (std::size_t i = 0; i < sizeof(leftHook); ++i)
        rom[leftHookOffset + i] = leftHook[i];
    for (std::size_t i = 0; i < sizeof(leftGuardCode); ++i)
        rom[leftGuardOffset + i] = leftGuardCode[i];
    for (std::size_t i = 0; i < sizeof(leftTailCode); ++i)
        rom[leftTailOffset + i] = leftTailCode[i];
    return true;
}

bool applyKirbyAdventureStageStartupPatch(std::vector<std::uint8_t>& rom) {
    constexpr std::size_t expectedSize = 16 + 32 * 0x4000 + 32 * 0x2000;
    constexpr std::uint8_t headerPrefix[] = {0x4E, 0x45, 0x53, 0x1A, 0x20, 0x20, 0x42, 0x00};
    constexpr std::size_t initOffset = 16 + 0x18 * 0x2000 + 0x0761;
    constexpr std::size_t initWindowBytes = 153; // Bank 24 ($18) $A761..$A7F9
    constexpr std::uint8_t origInitPrefix[] = {0xA9, 0xFC, 0x8D, 0xA2, 0x01, 0xA2, 0x00, 0x8E};
    constexpr std::uint8_t origInitSuffix[] = {0x2F, 0x8D, 0x97, 0x05, 0x8D, 0x96, 0x05, 0x60};
    constexpr std::size_t hookOffset = 16 + 63 * 0x2000 + 0x03EE;
    constexpr std::size_t hookWindowBytes = 76; // $E3EE..$E439
    constexpr std::uint8_t origPrefix[] = {0x20, 0x05, 0xD8, 0x1C, 0xA8, 0x18, 0x90, 0x05};
    constexpr std::uint8_t origSuffix[] = {0xAD, 0xCA, 0x61, 0xF0, 0xBC};
    // Bank 24 ($18) $A761 (called only by Bank 63 $E3E7): Kirby's stock boot
    // only clears a sparse list of addresses, leaving the rest of CPU RAM at
    // NESRecomp's power-on CYC_RAM_PATTERN ($F0/$0F) — causing $058A=$0F
    // ("PARASOL" dialog instead of HUD), $0552!=0 (no enemies), uninit
    // $0182..$01A1/$0577/$058C..$059F/$004x, and setting $00F6=$15 (triggers
    // "WARP STAR STATION" tutorial on Boss stages). Preserve $07C6..$07C9,
    // zero $0100..$01A1, $0400..$07FF, $40..$4F, $F4, $F6, $79E9/$6601/$66EC,
    // fill $0200/$0300 OAM with $F0 ($DE2F), restore $07C6..$07C9, set the
    // required non-zero boot constants, initialize "KIRBY" ($A81C), and
    // tail-call $F804 to re-initialize the sound driver ($0600..$06FF,
    // $0781=$FF, $0783=$FF, $4015=$0F) which $0600..$07FF zeroing wiped after
    // Bank 24 $A000's earlier $F804 call.
    constexpr std::uint8_t initCode[] = {
        0xA2, 0x03, 0xBD, 0xC6, 0x07, 0x48, 0xCA, 0x10, 0xF9,
        0xA2, 0x00, 0xA9, 0x00,
        0x9D, 0x00, 0x04, 0x9D, 0x00, 0x05, 0x9D, 0x00, 0x06, 0x9D, 0x00, 0x07,
        0xE0, 0xA2, 0xB0, 0x03, 0x9D, 0x00, 0x01,
        0xE8, 0xD0, 0xEA,
        0xA2, 0x00, 0x68, 0x9D, 0xC6, 0x07, 0xE8, 0xE0, 0x04, 0xD0, 0xF7,
        0xA9, 0x00, 0xA2, 0x0F, 0x95, 0x40, 0xCA, 0x10, 0xFB,
        0x85, 0xF4, 0x85, 0xF6,
        0x8D, 0xE9, 0x79, 0x8D, 0x01, 0x66, 0x8D, 0xEC, 0x66,
        0x20, 0x2F, 0xDE,
        0xA9, 0xFC, 0x8D, 0xA2, 0x01,
        0xA9, 0xFF, 0x8D, 0x63, 0x05,
        0xA9, 0xEE, 0x8D, 0xEA, 0x05,
        0xA9, 0x04, 0x8D, 0x99, 0x05,
        0xA9, 0x2F, 0x8D, 0x97, 0x05, 0x8D, 0x96, 0x05,
        0x20, 0x1C, 0xA8,
        0x4C, 0x04, 0xF8,
    };
    static_assert(sizeof(initCode) <= initWindowBytes);
    // Bank 63 $E3EE: wait 1 NMI ($C067) so cyc_cheat_tick populates $07C6..$07C9,
    // initialize the task/sprite/OAM/sound tables via $CB71 (Bank 24 $A051,
    // normally called by $E59A before $E452 — without it $6128..$633F remain
    // zeroed and $E638->$D655->$D6B9 hangs at $D6CB), read (world, doorIndex)
    // when $07C8/$07C9 == $5A/$A5 (else 1-1), seed world/door/hub-entry state,
    // clear $0516 so $E466 plays stage music, initialize level vars ($EA87),
    // and jump to $E452 directly into stage loading without touching SRAM ($BD3E).
    constexpr std::uint8_t hookCode[] = {
        0x20, 0x67, 0xC0,
        0x20, 0x71, 0xCB,
        0xAD, 0xC8, 0x07, 0xC9, 0x5A, 0xD0, 0x15,
        0xAD, 0xC9, 0x07, 0xC9, 0xA5, 0xD0, 0x0E,
        0xA9, 0x00, 0x8D, 0xC8, 0x07,
        0xAD, 0xC6, 0x07, 0xAE, 0xC7, 0x07,
        0x18, 0x90, 0x03,
        0xA9, 0x00, 0xAA,
        0x8D, 0x58, 0x05, 0x8D, 0x5E, 0x05, 0x8D, 0xE9, 0x79,
        0x8E, 0x6B, 0x05,
        0xA9, 0x00, 0x8D, 0x5F, 0x05, 0x8D, 0x00, 0x66, 0x8D, 0x16, 0x05,
        0x20, 0x87, 0xEA,
        0x4C, 0x52, 0xE4,
    };
    static_assert(sizeof(hookCode) <= hookWindowBytes);
    if (rom.size() != expectedSize) return false;
    for (std::size_t i = 0; i < sizeof(headerPrefix); ++i)
        if (rom[i] != headerPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origInitPrefix); ++i)
        if (rom[initOffset + i] != origInitPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origInitSuffix); ++i)
        if (rom[initOffset + initWindowBytes - sizeof(origInitSuffix) + i] != origInitSuffix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origPrefix); ++i)
        if (rom[hookOffset + i] != origPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origSuffix); ++i)
        if (rom[hookOffset + hookWindowBytes - sizeof(origSuffix) + i] != origSuffix[i]) return false;

    for (std::size_t i = 0; i < sizeof(initCode); ++i)
        rom[initOffset + i] = initCode[i];
    for (std::size_t i = sizeof(initCode); i < initWindowBytes; ++i)
        rom[initOffset + i] = 0xEA;
    for (std::size_t i = 0; i < sizeof(hookCode); ++i)
        rom[hookOffset + i] = hookCode[i];
    for (std::size_t i = sizeof(hookCode); i < hookWindowBytes; ++i)
        rom[hookOffset + i] = 0xEA;
    return true;
}

bool applyMegaMan1StageStartupPatch(std::vector<std::uint8_t>& rom) {
    constexpr std::size_t expectedSize = 16 + 8 * 0x4000;
    constexpr std::uint8_t headerPrefix[] = {0x4E, 0x45, 0x53, 0x1A, 0x08, 0x00, 0x21};
    constexpr std::size_t hookOffset = 16 + 5 * 0x4000 + (0x9046 - 0x8000);
    constexpr std::uint8_t origHook[] = {0x20, 0x56, 0xF9};
    constexpr std::size_t stubOffset = 16 + 5 * 0x4000 + (0xBF76 - 0x8000);
    constexpr std::size_t nopOffset = 16 + 7 * 0x4000 + (0xD890 - 0xC000);
    constexpr std::uint8_t origNop[] = {0x20, 0xF6, 0xBF};
    constexpr std::uint8_t stub[] = {
        0xA5, 0xFF, 0x09, 0x80, 0x85, 0xFF, 0x8D, 0x00, 0x20,
        0x20, 0x1B, 0xC0,
        0xAD, 0x80, 0x01, 0xC9, 0x5A, 0xD0, 0xF6,
        0x20, 0x95, 0xD4,
        0xAD, 0x81, 0x01, 0x85, 0x31, 0x85, 0xAC,
        0xC9, 0x06, 0x90, 0x04, 0xA9, 0x7F, 0x85, 0x5D,
        0x4C, 0x52, 0x90,
    };
    if (rom.size() != expectedSize) return false;
    for (std::size_t i = 0; i < sizeof(headerPrefix); ++i)
        if (rom[i] != headerPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origHook); ++i)
        if (rom[hookOffset + i] != origHook[i]) return false;
    for (std::size_t i = 0; i < sizeof(stub); ++i)
        if (rom[stubOffset + i] != 0x00) return false;
    for (std::size_t i = 0; i < sizeof(origNop); ++i)
        if (rom[nopOffset + i] != origNop[i]) return false;

    // Strip the legacy "DiskDude!" tag in iNES bytes 7..15 so NESRecomp
    // recognizes UxROM (mapper 2) cleanly.
    for (std::size_t i = 7; i < 16; ++i) rom[i] = 0x00;
    rom[hookOffset] = 0x4C;
    rom[hookOffset + 1] = 0x76;
    rom[hookOffset + 2] = 0xBF;
    for (std::size_t i = 0; i < sizeof(stub); ++i) rom[stubOffset + i] = stub[i];
    for (std::size_t i = 0; i < sizeof(origNop); ++i) rom[nopOffset + i] = 0xEA;
    return true;
}

bool applyMegaMan2StageStartupPatch(std::vector<std::uint8_t>& rom) {
    constexpr std::size_t expectedSize = 16 + 16 * 0x4000;
    constexpr std::uint8_t headerPrefix[] = {0x4E, 0x45, 0x53, 0x1A, 0x10, 0x00, 0x11, 0x00};
    constexpr std::size_t hookOffset = 16 + 14 * 0x4000 + (0x805F - 0x8000);
    constexpr std::uint8_t origHook[] = {0x20, 0x57, 0xC5};
    constexpr std::size_t stubOffset = 16 + 15 * 0x4000 + (0xF300 - 0xC000);
    // Skip title screen, read stage 0..13 from $0181 -> $2A, unlock Items 1-3
    // ($9B = $07) on all stages (so Heat Man's yoku-block lava pit and Robot
    // Master traversal don't require near-frame-perfect jumps without Item-2),
    // unlock all 8 Robot Master weapons ($9A = $FF) on Wily 1..6 (>= 8), and
    // initialize all 11 weapon/item energies ($9C..$A6) to $1C (vanilla $8084
    // skips $9C..$A6 init when $2A >= 9, which would leave Wily 2..6 at 0).
    constexpr std::uint8_t stub[] = {
        0xA9, 0x90, 0x85, 0xF7, 0x8D, 0x00, 0x20,
        0x20, 0xAB, 0xC0,
        0xAD, 0x80, 0x01, 0xC9, 0x5A, 0xD0, 0xF6,
        0xAD, 0x81, 0x01, 0x85, 0x2A,
        0xC9, 0x08, 0x90, 0x04, 0xA9, 0xFF, 0x85, 0x9A,
        0xA9, 0x07, 0x85, 0x9B,
        0xA2, 0x0A, 0xA9, 0x1C, 0x95, 0x9C, 0xCA, 0x10, 0xFB,
        0xA9, 0x0E, 0x20, 0x00, 0xC0,
        0x4C, 0x79, 0x80,
    };
    if (rom.size() != expectedSize) return false;
    for (std::size_t i = 0; i < sizeof(headerPrefix); ++i)
        if (rom[i] != headerPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origHook); ++i)
        if (rom[hookOffset + i] != origHook[i]) return false;
    for (std::size_t i = 0; i < sizeof(stub); ++i)
        if (rom[stubOffset + i] != 0xFF) return false;

    rom[hookOffset] = 0x4C;
    rom[hookOffset + 1] = 0x00;
    rom[hookOffset + 2] = 0xF3;
    for (std::size_t i = 0; i < sizeof(stub); ++i) rom[stubOffset + i] = stub[i];
    return true;
}

bool applyMegaMan3StageStartupPatch(std::vector<std::uint8_t>& rom) {
    constexpr std::size_t expectedSize = 16 + 16 * 0x4000 + 16 * 0x2000;
    constexpr std::uint8_t headerPrefix[] = {0x4E, 0x45, 0x53, 0x1A, 0x10, 0x10, 0x40, 0x00};
    constexpr std::size_t hookOffset = 16 + 0x18 * 0x2000 + (0x9009 - 0x8000);
    constexpr std::uint8_t origPrefix[] = {0x20, 0x52, 0xC7, 0x20, 0x21, 0xFF, 0x20, 0x31};
    constexpr std::uint8_t origSuffix[] = {0xA0, 0x00, 0x20, 0x9D, 0xC5, 0x20, 0x3B};
    // Skip stage select, read stage 0..17 from $0181 -> $22, unlock all 8
    // Robot Master weapons + Rush items ($60 = $FF, $A2..$AD = $9C) on Doc
    // Robot / Wily stages (>= 8), and always unlock Rush Marine ($AB) & Rush
    // Jet ($AD) on Robot Master stages (< 8) alongside Rush Coil ($A9, set by
    // caller $C8F7) so traversal/water sections never lack Rush utilities.
    constexpr std::uint8_t stub[] = {
        0x20, 0x21, 0xFF,
        0xAD, 0x80, 0x01, 0xC9, 0x5A, 0xD0, 0xF6,
        0xAD, 0x81, 0x01, 0x85, 0x22,
        0xC9, 0x08, 0x90, 0x0F,
        0xA9, 0xFF, 0x85, 0x60,
        0xA0, 0x0B, 0xA9, 0x9C, 0x99, 0xA2, 0x00, 0x88, 0x10, 0xFA,
        0x60,
        0xA9, 0x9C, 0x85, 0xAB, 0x85, 0xAD,
        0x60,
    };
    if (rom.size() != expectedSize) return false;
    for (std::size_t i = 0; i < sizeof(headerPrefix); ++i)
        if (rom[i] != headerPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origPrefix); ++i)
        if (rom[hookOffset + i] != origPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origSuffix); ++i)
        if (rom[hookOffset + 27 + i] != origSuffix[i]) return false;

    for (std::size_t i = 0; i < sizeof(stub); ++i) rom[hookOffset + i] = stub[i];
    return true;
}

bool applyMegaMan4StageStartupPatch(std::vector<std::uint8_t>& rom) {
    constexpr std::size_t expectedSize = 16 + 32 * 0x4000;
    constexpr std::uint8_t headerPrefix[] = {0x4E, 0x45, 0x53, 0x1A, 0x20, 0x00, 0x40, 0x00};
    constexpr std::size_t hookOffset = 16 + 0x39 * 0x2000;
    constexpr std::uint8_t origPrefix[] = {0x4C, 0x0C, 0x80, 0x4C, 0x7C, 0x8C, 0x4C, 0xAD};
    constexpr std::uint8_t origSuffix[] = {0x04, 0x85, 0x2A, 0x20, 0x95, 0x84, 0xA2, 0x78};
    constexpr std::size_t nopOffset = 16 + 0x3E * 0x2000 + (0xC555 - 0xC000);
    constexpr std::uint8_t origNop[] = {0x20, 0x06, 0x80};
    constexpr std::uint8_t stub[] = {
        0x20, 0x1C, 0xFF,
        0xAD, 0x80, 0x01, 0xC9, 0x5A, 0xD0, 0xF6,
        0xAD, 0x81, 0x01, 0x85, 0x22,
        0xA9, 0x00, 0x85, 0x1F,
        0xA5, 0x22, 0xC9, 0x08, 0x90, 0x09,
        0xA0, 0x0E, 0xA9, 0x9C, 0x99, 0xB0, 0x00, 0x88, 0x10, 0xFA,
        0x60,
    };
    if (rom.size() != expectedSize) return false;
    for (std::size_t i = 0; i < sizeof(headerPrefix); ++i)
        if (rom[i] != headerPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origPrefix); ++i)
        if (rom[hookOffset + i] != origPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origSuffix); ++i)
        if (rom[hookOffset + 28 + i] != origSuffix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origNop); ++i)
        if (rom[nopOffset + i] != origNop[i]) return false;

    for (std::size_t i = 0; i < sizeof(stub); ++i) rom[hookOffset + i] = stub[i];
    for (std::size_t i = 0; i < sizeof(origNop); ++i) rom[nopOffset + i] = 0xEA;
    return true;
}

bool applyMegaMan5StageStartupPatch(std::vector<std::uint8_t>& rom) {
    constexpr std::size_t expectedSize = 16 + 16 * 0x4000 + 32 * 0x2000;
    constexpr std::uint8_t headerPrefix[] = {0x4E, 0x45, 0x53, 0x1A, 0x10, 0x20, 0x40, 0x00};
    constexpr std::size_t hookOffset = 16 + 0x1E * 0x2000 + (0xDE20 - 0xC000);
    constexpr std::uint8_t origHook[] = {0x20, 0x00, 0x80};
    constexpr std::size_t stubOffset = 16 + 0x1E * 0x2000 + (0xDC5F - 0xC000);
    constexpr std::uint8_t stub[] = {
        0x20, 0x22, 0xFF,
        0xAD, 0x80, 0x01, 0xC9, 0x5A, 0xD0, 0xF6,
        0xAD, 0x81, 0x01, 0x85, 0x26, 0x85, 0x6C,
        0xC9, 0x08, 0x90, 0x09,
        0xA0, 0x0C, 0xA9, 0x9C, 0x99, 0xB0, 0x00, 0x88, 0x10, 0xFA,
        0x60,
    };
    if (rom.size() != expectedSize) return false;
    for (std::size_t i = 0; i < sizeof(headerPrefix); ++i)
        if (rom[i] != headerPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origHook); ++i)
        if (rom[hookOffset + i] != origHook[i]) return false;
    for (std::size_t i = 0; i < sizeof(stub); ++i)
        if (rom[stubOffset + i] != 0x00) return false;

    rom[hookOffset] = 0x20;
    rom[hookOffset + 1] = 0x5F;
    rom[hookOffset + 2] = 0xDC;
    for (std::size_t i = 0; i < sizeof(stub); ++i) rom[stubOffset + i] = stub[i];
    return true;
}

bool applyMegaMan6StageStartupPatch(std::vector<std::uint8_t>& rom) {
    constexpr std::size_t expectedSize = 16 + 32 * 0x4000;
    constexpr std::uint8_t headerPrefix[] = {0x4E, 0x45, 0x53, 0x1A, 0x20, 0x00, 0x40, 0x00};
    constexpr std::size_t introOffset = 16 + 0x3E * 0x2000 + (0xCCE7 - 0xC000);
    constexpr std::uint8_t origIntro[] = {0x20, 0x28, 0xCB};
    constexpr std::size_t hookOffset = 16 + 0x3E * 0x2000 + (0xCD46 - 0xC000);
    constexpr std::uint8_t origHook[] = {0x20, 0x5E, 0xF0};
    constexpr std::size_t jetMaskOffset = 16 + 0x38 * 0x2000 + (0x932A - 0x8000);
    constexpr std::uint8_t origJetMask[] = {0xAD, 0x95, 0x06, 0x29, 0x01};
    constexpr std::size_t powMaskOffset = 16 + 0x38 * 0x2000 + (0x933A - 0x8000);
    constexpr std::uint8_t origPowMask[] = {0xAD, 0x94, 0x06, 0x29, 0x01};
    constexpr std::size_t stubOffset = 16 + 0x3F * 0x2000 + (0xEFE0 - 0xE000);
    constexpr std::uint8_t stub[] = {
        0x20, 0x2B, 0xC6,
        0xAD, 0x80, 0x01, 0xC9, 0x5A, 0xD0, 0xF6,
        0xA9, 0x08, 0x8D, 0x94, 0x06, 0x8D, 0x95, 0x06,
        0xAD, 0x81, 0x01, 0x85, 0x51,
        0xC9, 0x08, 0x90, 0x03,
        0x4C, 0xA9, 0xFA,
        0x60,
    };
    constexpr std::size_t fortressStubOffset = 16 + 0x3F * 0x2000 + (0xFAA9 - 0xE000);
    constexpr std::uint8_t fortressStub[] = {
        0xA2, 0x09, 0xA9, 0x1B, 0x9D, 0x88, 0x06, 0xCA, 0x10, 0xFA,
        0xA2, 0x03, 0xA9, 0x0F, 0x9D, 0x92, 0x06, 0xCA, 0x10, 0xFA,
        0x60,
    };
    if (rom.size() != expectedSize) return false;
    for (std::size_t i = 0; i < sizeof(headerPrefix); ++i)
        if (rom[i] != headerPrefix[i]) return false;
    for (std::size_t i = 0; i < sizeof(origIntro); ++i)
        if (rom[introOffset + i] != origIntro[i]) return false;
    for (std::size_t i = 0; i < sizeof(origHook); ++i)
        if (rom[hookOffset + i] != origHook[i]) return false;
    for (std::size_t i = 0; i < sizeof(origJetMask); ++i)
        if (rom[jetMaskOffset + i] != origJetMask[i]) return false;
    for (std::size_t i = 0; i < sizeof(origPowMask); ++i)
        if (rom[powMaskOffset + i] != origPowMask[i]) return false;
    for (std::size_t i = 0; i < sizeof(stub); ++i)
        if (rom[stubOffset + i] != 0x00) return false;
    for (std::size_t i = 0; i < sizeof(fortressStub); ++i)
        if (rom[fortressStubOffset + i] != 0x00) return false;

    rom[introOffset] = 0x4C;
    rom[introOffset + 1] = 0x24;
    rom[introOffset + 2] = 0xCD;
    rom[hookOffset] = 0x20;
    rom[hookOffset + 1] = 0xE0;
    rom[hookOffset + 2] = 0xEF;
    rom[jetMaskOffset + 4] = 0x09;
    rom[powMaskOffset + 4] = 0x09;
    for (std::size_t i = 0; i < sizeof(stub); ++i) rom[stubOffset + i] = stub[i];
    for (std::size_t i = 0; i < sizeof(fortressStub); ++i) rom[fortressStubOffset + i] = fortressStub[i];
    return true;
}

} // namespace rr
