#include "roulette_core.hpp"
#include "game_completion.hpp"
#include "invincibility.hpp"
#include "rewind_config.hpp"
#include "rom_catalog.hpp"
#include "rom_patch.hpp"
#include "run_history.hpp"
#include "runner_audio_patch.hpp"
#include "runner_patch_scope.hpp"
#include "runner_effects_patch.hpp"
#include "runner_rewind_patch.hpp"
#include "shared_seed.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {
#define check(condition)                                                                             \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "roulette-core-test failed at line %d: %s\n", __LINE__, #condition); \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)
#ifdef RR_SUPPORT_DIR
std::string readSource(const std::string& relativePath) {
    std::ifstream input(std::string(RR_SUPPORT_DIR) + "/" + relativePath, std::ios::binary);
    check(input.good());
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}
#endif
}

int main() {
    rr::PacManClearDetector pacmanClear;
    pacmanClear.reset(4);
    check(!pacmanClear.observe(4, 0)); // Ignore a zero before gameplay has loaded.
    check(!pacmanClear.observe(4, 0xFF)); // Ignore uninitialized/title RAM.
    check(!pacmanClear.observe(3, 80)); // Ignore a different level.
    check(!pacmanClear.observe(4, 80));
    check(!pacmanClear.observe(4, 0));
    check(!pacmanClear.observe(4, 0));
    check(pacmanClear.observe(4, 0));
    check(!pacmanClear.observe(4, 0)); // A clear only fires once.

    rr::WarioRoundClearDetector warioClear;
    warioClear.reset(12);
    check(!warioClear.observe(14)); // Ignore round skips.
    check(!warioClear.observe(13));
    check(!warioClear.observe(12)); // Require the immediate next round.
    check(!warioClear.observe(13, 0)); // Ignore next-round value while in title/menu ($0054 == 0).
    check(!warioClear.observe(13));
    check(warioClear.observe(13)); // Two fast consecutive samples are enough.
    check(!warioClear.observe(13)); // A clear only fires once.
    warioClear.reset(74); // Round 75 ($4A) -> Round 76 ($4B)
    check(!warioClear.observe(75, 2)); // Loading next round ($0054 == 2).
    check(warioClear.observe(75, 3)); // Active gameplay ($0054 == 3).

    int warioPhase = 0;
    // Boot-time scene $00 ($0054 == 0) must not prematurely release the round hold.
    check(rr::advanceWarioStartup(warioPhase, 74, 74, 0x00, 0) == rr::WarioStartAction::None);
    check(warioPhase == 0);
    // Mismatched $6291 before gameplay is ignored.
    check(rr::advanceWarioStartup(warioPhase, 74, 0, 0x01, 0) == rr::WarioStartAction::None);
    check(rr::advanceWarioStartup(warioPhase, 74, 74, 0x01, 0) == rr::WarioStartAction::PokeFileSelect);
    check(warioPhase == 1);
    check(rr::advanceWarioStartup(warioPhase, 74, 74, 0x05, 0) == rr::WarioStartAction::PokeRoundSelect);
    check(warioPhase == 2);
    // Player presses Start/A during the 1.8s Round Select screen ($0054 -> 2/3, scene -> $00):
    // must release HOLD 6291 and arm immediately instead of stranding phase < 4.
    check(rr::advanceWarioStartup(warioPhase, 74, 74, 0x00, 3) == rr::WarioStartAction::ReleaseHoldAndArm);
    check(warioPhase == 4);
    // Manual skip straight from title/menus into active gameplay also releases and arms.
    warioPhase = 0;
    check(rr::advanceWarioStartup(warioPhase, 74, 74, 0x00, 2) == rr::WarioStartAction::ReleaseHoldAndArm);
    check(warioPhase == 4);

    rr::SuperMarioBrosClearDetector smbClear;
    smbClear.reset(7, 3);
    check(!smbClear.observe(7, 3, 0x02)); // Ignore victory mode before gameplay.
    check(!smbClear.observe(6, 3, 0x01)); // Require the selected world/level.
    check(!smbClear.observe(7, 3, 0x01)); // Arm on the selected active level.
    check(!smbClear.observe(7, 3, 0x01));
    check(smbClear.observe(7, 3, 0x02)); // Final victory mode confirms a clear.
    check(!smbClear.observe(7, 3, 0x02)); // A clear only fires once.
    smbClear.reset(0, 0);
    check(!smbClear.observe(0, 0, 0x01));
    check(smbClear.observe(0, 1, 0x01)); // A next-stage RAM transition confirms a clear.

    rr::CastlevaniaClearDetector castlevaniaClear;
    castlevaniaClear.reset();
    check(!castlevaniaClear.observe(0x0C, 1)); // Ignore title/boot maps before gameplay.
    check(!castlevaniaClear.observe(0x05, 1)); // Arm and remember the active stage.
    check(!castlevaniaClear.observe(0x08, 1)); // Door transitions are not clears.
    check(!castlevaniaClear.observe(0x0C, 1)); // Same-stage score/map is not enough.
    check(!castlevaniaClear.observe(0x0C, 2));
    check(castlevaniaClear.observe(0x0C, 2)); // Stage advance plus stable map state.
    check(!castlevaniaClear.observe(0x0C, 2)); // Fire once.
    castlevaniaClear.reset();
    check(!castlevaniaClear.observe(0x05, 1));
    check(!castlevaniaClear.observe(0x0F, 1));
    check(castlevaniaClear.observe(0x0F, 1)); // Ending is also a completion state.

    rr::ContraClearDetector contraClear;
    contraClear.reset(2);
    check(!contraClear.observe(2, 0, false)); // Ignore title/setup state.
    check(!contraClear.observe(1, 0, true)); // Reject a different selected stage.
    check(!contraClear.observe(2, 0, true)); // Arm only on selected active gameplay.
    check(!contraClear.observe(2, 0x81, false)); // Ignore non-gameplay transitions.
    check(!contraClear.observe(2, 0x81, true));
    check(contraClear.observe(2, 0x81, true));
    check(!contraClear.observe(2, 0x81, true)); // Fire once.
    contraClear.reset(2);
    check(!contraClear.observe(2, 0, true));
    check(!contraClear.observe(9, 0, true)); // Reject the documented game-over sequence value.
    check(contraClear.observe(3, 0, true)); // Stage transition after arming also confirms the clear.

    rr::YoshiCookieClearDetector yoshiClear;
    yoshiClear.reset(3, 7);
    check(!yoshiClear.observe(3, 7, 0x0F)); // Ignore clear-mode RAM before gameplay.
    check(!yoshiClear.observe(3, 6, 0x02)); // Require the selected stage.
    check(!yoshiClear.observe(3, 7, 0x02)); // Arm on selected gameplay.
    check(!yoshiClear.observe(3, 7, 0x07)); // Clearing animation is not completion yet.
    check(!yoshiClear.observe(3, 7, 0x0F));
    check(yoshiClear.observe(3, 7, 0x0F)); // Explicit, stable stage-clear mode.
    check(!yoshiClear.observe(3, 7, 0x0F)); // A clear only fires once.

    rr::DrMarioClearDetector drMarioClear;
    drMarioClear.reset();
    drMarioClear.observe(0, 0x08); // A level being built reads zero while it places them.
    drMarioClear.observe(1, 0x08);
    check(!drMarioClear.bottleEmpty() && !drMarioClear.cleared());
    drMarioClear.observe(0, 0x08);
    check(!drMarioClear.bottleEmpty());
    drMarioClear.observe(4, 0x04); // Play begins with 4 viruses on level 0.
    check(!drMarioClear.bottleEmpty() && !drMarioClear.cleared());
    drMarioClear.observe(3, 0x04); // A virus kill, not a clear.
    check(!drMarioClear.bottleEmpty());
    drMarioClear.observe(0, 0x04); // $0324 reaches zero in play mode.
    check(drMarioClear.bottleEmpty() && !drMarioClear.cleared());
    drMarioClear.observe(0, 0x04); // The second read confirms it.
    check(drMarioClear.bottleEmpty() && drMarioClear.cleared());
    drMarioClear.reset();
    drMarioClear.observe(4, 0x04);
    drMarioClear.observe(-1, 0x04); // A failed read is ignored, not a zero.
    check(!drMarioClear.bottleEmpty());
    drMarioClear.observe(0, 0x04); // One zero is not enough on its own.
    drMarioClear.observe(1, 0x04); // The bottle refilling cancels it.
    drMarioClear.observe(0, 0x04);
    check(drMarioClear.bottleEmpty() && !drMarioClear.cleared());
    drMarioClear.observe(0, 0x08); // A restart's setup zero is not a clear either.
    check(!drMarioClear.cleared());
    drMarioClear.reset();
    drMarioClear.observe(84, 0x04); // Level 20's 84 viruses never read zero on a game over.
    for (int read = 0; read < 20; ++read) drMarioClear.observe(84, 0x04);
    check(!drMarioClear.bottleEmpty() && !drMarioClear.cleared());

    rr::Zelda2ClearDetector zeldaClear;
    zeldaClear.reset(rr::Zelda2ClearDetector::Objective::EncounterExit);
    check(!zeldaClear.observe(0x05, 3, 0, 0, 0, 0, 0)); // Ignore OW before play arms.
    check(!zeldaClear.observe(0x0B, 3, 0, 0, 0, 0, 0)); // Arm in encounter play.
    check(!zeldaClear.observe(0x05, 2, 0, 0, 0, 0, 0)); // Life loss re-arms, not a clear.
    check(!zeldaClear.observe(0x0B, 2, 0, 0, 0, 0, 0));
    check(!zeldaClear.observe(0x05, 2, 0, 0, 0, 0, 0));
    check(zeldaClear.observe(0x05, 2, 0, 0, 0, 0, 0)); // Stable OW return confirms exit.
    check(!zeldaClear.observe(0x05, 2, 0, 0, 0, 0, 0));

    zeldaClear.reset(rr::Zelda2ClearDetector::Objective::ItemPickup, 0);
    check(!zeldaClear.observe(0x0B, 3, 0, 0, 0, 0, 1)); // Already owned does not arm.
    check(!zeldaClear.observe(0x0B, 3, 0, 0, 0, 0, 0)); // Arm with item unowned.
    check(!zeldaClear.observe(0x0B, 3, 0, 0, 0, 0, 1));
    check(zeldaClear.observe(0x0B, 3, 0, 0, 0, 0, 1));

    zeldaClear.reset(rr::Zelda2ClearDetector::Objective::BossDefeat);
    check(!zeldaClear.observe(0x0B, 3, 0, 0, 0, 1, 0)); // Barba entrance (scr=0) does not arm.
    check(!zeldaClear.observe(0x0B, 3, 1, 0, 0, 1, 0)); // Arm on active boss lock.
    check(!zeldaClear.observe(0x0B, 3, 2, 0, 0, 2, 0));
    check(zeldaClear.observe(0x0B, 3, 2, 0, 0, 2, 0));

    zeldaClear.reset(rr::Zelda2ClearDetector::Objective::DarkLinkDefeat);
    check(!zeldaClear.observe(0x0B, 3, 2, 0, 0, 0, 0)); // Wait for Dark Link to spawn.
    check(!zeldaClear.observe(0x0B, 3, 2, 1, 8, 0, 0)); // Arm once Dark Link is active.
    check(!zeldaClear.observe(0x0B, 3, 2, 2, 0, 0, 0));
    check(zeldaClear.observe(0x0B, 3, 2, 2, 0, 0, 0));

    rr::KirbyAdventureClearDetector kirbyClear;
    kirbyClear.reset(2, 3); // World 3-4
    check(!kirbyClear.observe(2, 3, 0xFF, 0x08, 0, 0)); // Ignore hub ($055F == $FF).
    check(!kirbyClear.observe(2, 3, 0x00, 0x08, 0, 0)); // Ignore already-set clear bit before arming.
    check(!kirbyClear.observe(1, 3, 0x00, 0x00, 0, 0)); // Ignore different world.
    check(!kirbyClear.observe(2, 2, 0x00, 0x00, 0, 0)); // Ignore different stage in world.
    check(!kirbyClear.observe(2, 3, 0x00, 0x00, 0, 0)); // Arm inside selected stage with bit 0.
    check(!kirbyClear.observe(2, 3, 0xFF, 0x08, 0, 0)); // First clear sample.
    check(kirbyClear.observe(2, 3, 0xFF, 0x08, 0, 0));  // Two samples confirm clear.
    check(!kirbyClear.observe(2, 3, 0xFF, 0x08, 0, 0)); // Fires once only.

    kirbyClear.reset(4, 2); // Big Switch stage (World 5-3)
    check(!kirbyClear.observe(4, 2, 0x01, 0x00, 0x00, 0x00));
    check(!kirbyClear.observe(4, 2, 0xFF, 0x00, 0x04, 0x00));
    check(kirbyClear.observe(4, 2, 0xFF, 0x00, 0x04, 0x00));

    kirbyClear.reset(6, 7); // World 7 Boss (Dedede & Nightmare)
    check(!kirbyClear.observe(6, 7, 0x00, 0x00, 0x00, 0x80)); // Does not arm if already cleared.
    check(!kirbyClear.observe(6, 7, 0x00, 0x00, 0x00, 0x00)); // Arms in Dedede/Nightmare room.
    check(!kirbyClear.observe(6, 7, 0xFF, 0x00, 0x00, 0x80));
    check(kirbyClear.observe(6, 7, 0xFF, 0x00, 0x00, 0x80));

    std::vector<std::uint8_t> kirbyFixture(16 + 32 * 0x4000 + 32 * 0x2000, 0xFF);
    const std::uint8_t kirbyHeader[] = {0x4E, 0x45, 0x53, 0x1A, 0x20, 0x20, 0x42, 0x00};
    std::copy(std::begin(kirbyHeader), std::end(kirbyHeader), kirbyFixture.begin());
    const std::size_t kirbyInitOffset = 16 + 0x18 * 0x2000 + 0x0761;
    const std::uint8_t kirbyOrigInitPrefix[] = {0xA9, 0xFC, 0x8D, 0xA2, 0x01, 0xA2, 0x00, 0x8E};
    const std::uint8_t kirbyOrigInitSuffix[] = {0x2F, 0x8D, 0x97, 0x05, 0x8D, 0x96, 0x05, 0x60};
    std::copy(std::begin(kirbyOrigInitPrefix), std::end(kirbyOrigInitPrefix), kirbyFixture.begin() + kirbyInitOffset);
    std::copy(std::begin(kirbyOrigInitSuffix), std::end(kirbyOrigInitSuffix),
              kirbyFixture.begin() + kirbyInitOffset + 153 - sizeof(kirbyOrigInitSuffix));
    const std::size_t kirbyHookOffset = 16 + 63 * 0x2000 + 0x03EE;
    const std::uint8_t kirbyOrigPrefix[] = {0x20, 0x05, 0xD8, 0x1C, 0xA8, 0x18, 0x90, 0x05};
    const std::uint8_t kirbyOrigSuffix[] = {0xAD, 0xCA, 0x61, 0xF0, 0xBC};
    std::copy(std::begin(kirbyOrigPrefix), std::end(kirbyOrigPrefix), kirbyFixture.begin() + kirbyHookOffset);
    std::copy(std::begin(kirbyOrigSuffix), std::end(kirbyOrigSuffix), kirbyFixture.begin() + kirbyHookOffset + 76 - 5);
    check(rr::applyKirbyAdventureStageStartupPatch(kirbyFixture));
    check(kirbyFixture[kirbyInitOffset] == 0xA2 && kirbyFixture[kirbyInitOffset + 1] == 0x03); // Save $07C6..$07C9
    check(kirbyFixture[kirbyInitOffset + 102] == 0x4C && kirbyFixture[kirbyInitOffset + 103] == 0x04 &&
          kirbyFixture[kirbyInitOffset + 104] == 0xF8); // JMP $F804 re-init sound driver
    check(kirbyFixture[kirbyInitOffset + 152] == 0xEA); // NOP-padded tail
    check(kirbyFixture[kirbyHookOffset] == 0x20 && kirbyFixture[kirbyHookOffset + 1] == 0x67 &&
          kirbyFixture[kirbyHookOffset + 2] == 0xC0); // JSR $C067 vblank wait
    check(kirbyFixture[kirbyHookOffset + 3] == 0x20 && kirbyFixture[kirbyHookOffset + 4] == 0x71 &&
          kirbyFixture[kirbyHookOffset + 5] == 0xCB); // JSR $CB71 task/sprite table init
    check(kirbyFixture[kirbyHookOffset + 63] == 0x4C && kirbyFixture[kirbyHookOffset + 64] == 0x52 &&
          kirbyFixture[kirbyHookOffset + 65] == 0xE4); // JMP $E452 stage loader
    check(kirbyFixture[kirbyHookOffset + 75] == 0xEA); // NOP-padded tail
    check(!rr::applyKirbyAdventureStageStartupPatch(kirbyFixture)); // Second application fails mismatch check.

    std::vector<std::uint8_t> patchFixture(0x504, 0xA5);
    patchFixture[0x501] = 0x4C;
    patchFixture[0x502] = 0x50;
    patchFixture[0x503] = 0xC2;
    const auto originalFixture = patchFixture;
    check(rr::applyPacmanStartupPatch(patchFixture));
    for (std::size_t i = 0; i < patchFixture.size(); ++i)
        if (i != 0x502 && i != 0x503) check(patchFixture[i] == originalFixture[i]);
    check(patchFixture[0x500] == 0xA5);
    check(patchFixture[0x501] == 0x4C && patchFixture[0x502] == 0xFD && patchFixture[0x503] == 0xC4);
    auto wrongRom = patchFixture;
    const auto wrongRomBefore = wrongRom;
    check(!rr::applyPacmanStartupPatch(wrongRom));
    check(wrongRom == wrongRomBefore);
    std::vector<std::uint8_t> shortRom(0x503, 0);
    check(!rr::applyPacmanStartupPatch(shortRom));

    std::vector<std::uint8_t> drMarioFixture(0x1928, 0xA5);
    const std::size_t drMarioPatchOffset = 0x1923;
    const std::uint8_t drMarioExpected[] = {0xF0, 0x03, 0x4C, 0x91, 0x98};
    std::copy(std::begin(drMarioExpected), std::end(drMarioExpected), drMarioFixture.begin() + drMarioPatchOffset);
    const auto drMarioOriginal = drMarioFixture;
    check(rr::applyDrMarioStartupPatch(drMarioFixture));
    const std::uint8_t drMarioReplacement[] = {0xE6, 0x46, 0xE6, 0x46, 0x60};
    for (std::size_t i = 0; i < drMarioFixture.size(); ++i) {
        if (i >= drMarioPatchOffset && i < drMarioPatchOffset + sizeof(drMarioReplacement))
            check(drMarioFixture[i] == drMarioReplacement[i - drMarioPatchOffset]);
        else check(drMarioFixture[i] == drMarioOriginal[i]);
    }
    auto wrongDrMario = drMarioOriginal;
    wrongDrMario[drMarioPatchOffset] ^= 0x01;
    const auto wrongDrMarioBefore = wrongDrMario;
    check(!rr::applyDrMarioStartupPatch(wrongDrMario));
    check(wrongDrMario == wrongDrMarioBefore);
    std::vector<std::uint8_t> shortDrMario(drMarioPatchOffset + 4, 0);
    check(!rr::applyDrMarioStartupPatch(shortDrMario));

    constexpr std::size_t smbPatchOffset = 0x25F;
    std::vector<std::uint8_t> smbFixture(smbPatchOffset + 5, 0xA5);
    const std::uint8_t smbExpected[] = {0xF0, 0x04, 0xC9, 0x90, 0xD0};
    std::copy(std::begin(smbExpected), std::end(smbExpected), smbFixture.begin() + smbPatchOffset);
    const auto smbOriginal = smbFixture;
    check(rr::applySuperMarioBrosStartupPatch(smbFixture));
    const std::uint8_t smbReplacement[] = {0xA9, 0x00, 0x4C, 0xD8, 0x82};
    for (std::size_t i = 0; i < smbFixture.size(); ++i) {
        if (i >= smbPatchOffset && i < smbPatchOffset + sizeof(smbReplacement))
            check(smbFixture[i] == smbReplacement[i - smbPatchOffset]);
        else check(smbFixture[i] == smbOriginal[i]);
    }
    auto wrongSmb = smbOriginal;
    wrongSmb[smbPatchOffset] ^= 0x01;
    const auto wrongSmbBefore = wrongSmb;
    check(!rr::applySuperMarioBrosStartupPatch(wrongSmb));
    check(wrongSmb == wrongSmbBefore);
    std::vector<std::uint8_t> shortSmb(smbPatchOffset + 4, 0);
    check(!rr::applySuperMarioBrosStartupPatch(shortSmb));

    std::vector<std::uint8_t> dkHeader(16, 0);
    const std::uint8_t dkOriginalHeader[] = {0x4E, 0x45, 0x53, 0x1A, 0x02, 0x04, 0x00,
        'D', 'i', 's', 'k', 'D', 'u', 'd', 'e', '!'};
    std::copy(std::begin(dkOriginalHeader), std::end(dkOriginalHeader), dkHeader.begin());
    const auto dkOriginal = dkHeader;
    check(rr::applyDonkeyKongClassicsHeaderFix(dkHeader));
    check(std::equal(dkHeader.begin(), dkHeader.begin() + 6, dkOriginal.begin()));
    check(dkHeader[6] == 0x30); // Repair the four-bank CHR cart as CNROM mapper 3.
    check(std::all_of(dkHeader.begin() + 7, dkHeader.end(), [](std::uint8_t byte) { return byte == 0; }));
    auto wrongDkHeader = dkOriginal;
    wrongDkHeader[15] ^= 1;
    const auto wrongDkBefore = wrongDkHeader;
    check(!rr::applyDonkeyKongClassicsHeaderFix(wrongDkHeader));
    check(wrongDkHeader == wrongDkBefore);
    std::vector<std::uint8_t> shortDkHeader(15, 0);
    check(!rr::applyDonkeyKongClassicsHeaderFix(shortDkHeader));

    constexpr std::size_t ghostsPatchOffset = 16 + 7 * 0x4000 + 0x5F2;
    std::vector<std::uint8_t> ghostsFixture(16 + 8 * 0x4000, 0);
    ghostsFixture[ghostsPatchOffset] = 0xA9;
    ghostsFixture[ghostsPatchOffset + 1] = 0x00;
    check(rr::applyGhostsNGoblinsStageStartupPatch(ghostsFixture));
    check(ghostsFixture[ghostsPatchOffset] == 0xA5 && ghostsFixture[ghostsPatchOffset + 1] == 0xFC);
    auto wrongGhosts = ghostsFixture;
    const auto wrongGhostsBefore = wrongGhosts;
    check(!rr::applyGhostsNGoblinsStageStartupPatch(wrongGhosts));
    check(wrongGhosts == wrongGhostsBefore);

    constexpr std::size_t metroidPatchOffset = 0xD3D;
    std::vector<std::uint8_t> metroidFixture(metroidPatchOffset + 4, 0xA5);
    const std::uint8_t metroidExpected[] = {0x29, 0x3F, 0x85, 0x74};
    std::copy(std::begin(metroidExpected), std::end(metroidExpected), metroidFixture.begin() + metroidPatchOffset);
    const auto metroidOriginal = metroidFixture;
    check(rr::applyMetroidAreaStartupPatch(metroidFixture));
    check(metroidFixture[metroidPatchOffset] == 0xA5 && metroidFixture[metroidPatchOffset + 1] == 0xFC);
    check(metroidFixture[metroidPatchOffset + 2] == 0x85 && metroidFixture[metroidPatchOffset + 3] == 0x74);
    for (std::size_t i = 0; i < metroidFixture.size(); ++i)
        if (i < metroidPatchOffset || i >= metroidPatchOffset + 2) check(metroidFixture[i] == metroidOriginal[i]);
    auto wrongMetroid = metroidOriginal;
    wrongMetroid[metroidPatchOffset] ^= 0x01;
    const auto wrongMetroidBefore = wrongMetroid;
    check(!rr::applyMetroidAreaStartupPatch(wrongMetroid));
    check(wrongMetroid == wrongMetroidBefore);
    std::vector<std::uint8_t> shortMetroid(metroidPatchOffset + 3, 0);
    check(!rr::applyMetroidAreaStartupPatch(shortMetroid));

    constexpr std::size_t punchPatchOffset = 0x1AAFD;
    std::vector<std::uint8_t> punchFixture(punchPatchOffset + 2, 0xA5);
    punchFixture[punchPatchOffset] = 0xA5;
    punchFixture[punchPatchOffset + 1] = 0x01;
    const auto punchOriginal = punchFixture;
    check(rr::applyPunchOutOpponentStartupPatch(punchFixture));
    check(punchFixture[punchPatchOffset] == 0xA5 && punchFixture[punchPatchOffset + 1] == 0xFC);
    for (std::size_t i = 0; i < punchFixture.size(); ++i)
        if (i < punchPatchOffset || i >= punchPatchOffset + 2) check(punchFixture[i] == punchOriginal[i]);
    auto wrongPunch = punchOriginal;
    wrongPunch[punchPatchOffset + 1] ^= 0x01;
    const auto wrongPunchBefore = wrongPunch;
    check(!rr::applyPunchOutOpponentStartupPatch(wrongPunch));
    check(wrongPunch == wrongPunchBefore);

    constexpr std::size_t zelda2Size = 16 + 8 * 0x4000 + 16 * 0x2000;
    constexpr std::size_t zelda2NameOffset = 16 + 5 * 0x4000 + 0x3B0D;
    constexpr std::size_t zelda2JumpOffset = 16 + 0x2A3F;
    constexpr std::size_t zelda2HookOffset = 16 + 0x2A42;
    constexpr std::size_t zelda2LeftHookOffset = 16 + 7 * 0x4000 + 0x2155;
    constexpr std::size_t zelda2LeftGuardOffset = 16 + 7 * 0x4000 + 0x3EAE;
    constexpr std::size_t zelda2LeftTailOffset = 16 + 7 * 0x4000 + 0x3F4C;
    std::vector<std::uint8_t> zelda2Fixture(zelda2Size, 0xFF);
    const std::uint8_t zelda2Header[] = {0x4E, 0x45, 0x53, 0x1A, 0x08, 0x10, 0x12, 0x00, 0x00};
    std::copy(std::begin(zelda2Header), std::end(zelda2Header), zelda2Fixture.begin());
    std::fill_n(zelda2Fixture.begin() + zelda2NameOffset, 8, 0xF4);
    zelda2Fixture[zelda2JumpOffset] = 0x60;
    const std::uint8_t zelda2LeftOrig[] = {0xA5, 0xC8, 0xAC, 0x28, 0x07};
    std::copy(std::begin(zelda2LeftOrig), std::end(zelda2LeftOrig), zelda2Fixture.begin() + zelda2LeftHookOffset);
    check(rr::applyZelda2StageStartupPatch(zelda2Fixture));
    check(zelda2Fixture[8] == 0x01);
    check(zelda2Fixture[zelda2NameOffset] == 0xE5 && zelda2Fixture[zelda2NameOffset + 7] == 0xF4);
    check(zelda2Fixture[zelda2JumpOffset] == 0x4C && zelda2Fixture[zelda2JumpOffset + 1] == 0x42 &&
          zelda2Fixture[zelda2JumpOffset + 2] == 0xAA);
    // Verify spell table targets $077B..$0782 (STA $077B,X at hook offset 141..143).
    check(zelda2Fixture[zelda2HookOffset + 141] == 0x9D && zelda2Fixture[zelda2HookOffset + 142] == 0x7B &&
          zelda2Fixture[zelda2HookOffset + 143] == 0x07);
    // Verify b7:$E155 left-edge encounter guard hook & free-space placement.
    check(zelda2Fixture[zelda2LeftHookOffset] == 0x4C && zelda2Fixture[zelda2LeftHookOffset + 1] == 0xAE &&
          zelda2Fixture[zelda2LeftHookOffset + 2] == 0xFE);
    check(zelda2Fixture[zelda2LeftGuardOffset] == 0xAD && zelda2Fixture[zelda2LeftTailOffset] == 0xA5);
    auto wrongZelda2 = zelda2Fixture;
    const auto wrongZelda2Before = wrongZelda2;
    check(!rr::applyZelda2StageStartupPatch(wrongZelda2));
    check(wrongZelda2 == wrongZelda2Before);
    std::vector<std::uint8_t> shortZelda2(16, 0);
    check(!rr::applyZelda2StageStartupPatch(shortZelda2));

    const std::string runnerAudioFixture =
        "if (replay || !dev || fast || open || inactive || !s_set.audio_enabled || "
        "SDL_GetQueuedAudioSize(dev) >= (Uint32)(have.freq / 10) * 2) { queue_audio(); }\n"
        "if (fast || s_uncapped) { next = tnow; }\n";
    const auto patchedAudio = rr::patchFastForwardAudio(runnerAudioFixture);
    check(patchedAudio.has_value());
    check(patchedAudio->find("if (replay || !dev || open || inactive") != std::string::npos);
    check(patchedAudio->find("if (fast || s_uncapped)") != std::string::npos);
    check(!rr::patchFastForwardAudio("different upstream source"));
    const std::string runnerVisualFixture =
        "static void tcp_window_size(int id, const char *line)\n{\n    SDL_SetWindowSize(s_win, 320, 240);\n}\n"
        "    cyc_tcp_register(\"window_size\", \"resize the window (Fit follows its drawable): w, h\", tcp_window_size);\n"
        "    if(!gpu_texture)pic=picture(&w,&h);\n#ifdef CYC_WITH_RECOMP_UI\n"
        "            cyc_run_frame();\n            cyc_session_frame_end();";
    const auto patchedVisual = rr::patchRunnerVisualHold(runnerVisualFixture);
    check(patchedVisual.has_value());
    check(patchedVisual->find("s_visual_hold_pixels = copy") != std::string::npos);
    check(patchedVisual->find("frames > 120") != std::string::npos);
    check(patchedVisual->find("--s_visual_hold_frames == 0") != std::string::npos);
    check(patchedVisual->find("cyc_tcp_register(\"visual_hold\"") != std::string::npos);
    check(patchedVisual->find("SDL_HideWindow") == std::string::npos);
    check(!rr::patchRunnerVisualHold("different upstream source"));
    const std::string runnerPauseFixture =
        "static void tcp_window_size(int id, const char *line)\n{\n}\n"
        "    cyc_tcp_register(\"window_size\", \"resize the window (Fit follows its drawable): w, h\", tcp_window_size);\n"
        "if (online || (!open && !inactive)) {\n"
        "if (replay || !dev || open || inactive || !s_set.audio_enabled || SDL_GetQueuedAudioSize(dev) >= (Uint32)(have.freq / 10) * 2) { queue_audio(); }\n";
    const auto patchedPause = rr::patchRunnerFullPause(runnerPauseFixture);
    check(patchedPause.has_value());
    check(patchedPause->find("cyc_tcp_register(\"full_pause\"") != std::string::npos);
    check(patchedPause->find("SDL_PauseAudioDevice(s_audio_dev, paused ? 1 : 0)") != std::string::npos);
    check(patchedPause->find("if (!s_rr_full_paused && (online || (!open && !inactive)))") != std::string::npos);
    check(patchedPause->find("!dev || s_rr_full_paused || open") != std::string::npos);
    check(!rr::patchRunnerFullPause("different upstream source"));
    const std::string runnerControllerFixture =
        "    /* A hidden window never has the keyboard focus, and SDL drops controller\n"
        "     * input for an unfocused application unless told otherwise. */\n"
        "    if (s_hidden) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, \"1\");";
    const auto patchedController = rr::patchRunnerBackgroundControllerInput(runnerControllerFixture);
    check(patchedController.has_value());
    check(patchedController->find("RR_ALLOW_BACKGROUND_INPUT") != std::string::npos);
    check(patchedController->find("SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, bg_val, SDL_HINT_OVERRIDE);") != std::string::npos);
    check(patchedController->find("if (s_hidden)") == std::string::npos);
    check(!rr::patchRunnerBackgroundControllerInput("different upstream source"));
    const std::string runnerAudioCtrlFixture =
        "#include <SDL.h>\n"
        "static void tcp_setup(void)\n{\n}\n"
        "    cyc_tcp_register(\"quit\", \"close the window (the disk save is written first)\", tcp_quit);\n"
        "        cyc_tcp_poll();\n        tcp_tick();\n"
        "            if (s_set.volume < 100)\n"
        "                for (size_t i = 0; i < n; ++i) pcm[i] = (int16_t)(pcm[i] * s_set.volume / 100);\n"
        "            SDL_QueueAudio(dev, pcm, (Uint32)(n * sizeof(int16_t)));\n";
    const auto patchedAudioCtrl = rr::patchRunnerAudioController(runnerAudioCtrlFixture);
    check(patchedAudioCtrl.has_value());
    check(patchedAudioCtrl->find("RrNesAudioCtrl") != std::string::npos);
    check(patchedAudioCtrl->find("rr_audio_poll_file();") != std::string::npos);
    check(patchedAudioCtrl->find("rr_audio_process_s16(pcm, n, 1, s_audio_rate > 0 ? s_audio_rate : have.freq, s_set.volume);") != std::string::npos);
    check(patchedAudioCtrl->find("cyc_tcp_register(\"audio\"") != std::string::npos);
    check(!rr::patchRunnerAudioController("different upstream source"));
    const std::string windowInputFixture =
        "    memcpy(buttons, input_held, count < 4 ? count : 4);\n"
        "    if (disk_event_count) disk_tick(frame);\n"
        "    return true;";
    const auto patchedWindowInput = rr::patchWindowInputControllerPassthrough(windowInputFixture);
    check(patchedWindowInput.has_value());
    check(patchedWindowInput->find("buttons[i] |= input_held[i];") != std::string::npos);
    check(patchedWindowInput->find("if (input_count > 0 && input_next < input_count) {") != std::string::npos);
    check(patchedWindowInput->find("memcpy(buttons, input_held") == std::string::npos);
    check(patchedWindowInput->find("return input_count > 0 && input_next < input_count;") != std::string::npos);
    check(patchedWindowInput->find("if (disk_event_count) disk_tick(frame);") != std::string::npos);
    check(!rr::patchWindowInputControllerPassthrough("different upstream source"));
    const auto rewindUiHeader = rr::patchRunnerRewindStateUiHeader(
        "bool cyc_state_ui_open(int rewind);\nvoid cyc_state_ui_close(void);\n");
    check(rewindUiHeader && rewindUiHeader->find("cyc_state_ui_rewind_seconds(int seconds)") != std::string::npos);
    check(rewindUiHeader && rewindUiHeader->find("cyc_state_ui_set_rewind_enabled(int on)") != std::string::npos);
    const auto rewindUi = rr::patchRunnerRewindStateUi(
        "extern \"C\" bool cyc_state_ui_open(int rewind) {\n    return true;\n}\n");
    check(rewindUi && rewindUi->find("history[chosen].frame") != std::string::npos);
    check(rewindUi && rewindUi->find("rbe_snap_ring_drop_after(ring, tick)") != std::string::npos);
    check(rewindUi && rewindUi->find("RR_SAVESTATES_UNLOCKED") != std::string::npos);
    check(rewindUi && rewindUi->find("if (rewind && !enabled)") != std::string::npos);
    check(rewindUi && rewindUi->find("cyc_state_ui_set_rewind_enabled") != std::string::npos);

    const auto savestateGate = rr::patchRunnerSavestateGate(
        "static bool save_state_slot(void)\n{\n    return true;\n}\n"
        "static bool load_state_slot(void)\n{\n    return true;\n}\n");
    check(savestateGate && savestateGate->find("rr_savestates_unlocked()") != std::string::npos);
    check(savestateGate && savestateGate->find("RR_SAVESTATES_UNLOCKED") != std::string::npos);
    const auto rewindTcp = rr::patchRunnerRewindTcp(
        "static void tcp_setup(void)\n{\n}\n"
        "    cyc_tcp_register(\"state\", \"frame, menu, drive, toast, HLE, disk save, bindings, build\", tcp_state);\n");
    check(rewindTcp && rewindTcp->find("cyc_tcp_register(\"rewind\"") != std::string::npos);
    check(rewindTcp && rewindTcp->find("cyc_tcp_register(\"rewind_config\"") != std::string::npos);
    check(rewindTcp && rewindTcp->find("RR_REWIND_CONTROL_FILE") != std::string::npos);
    check(rewindTcp && rewindTcp->find("seconds < 1 || seconds > 60") != std::string::npos);
    check(rewindTcp && rewindTcp->find("RrRewindSlot s_rr_rw_slots") != std::string::npos);
    check(rewindTcp && rewindTcp->find("rr_rw_rewind_seconds") != std::string::npos);

    // ---- viewer effects (rr-fx-1) ----
    // Each hook is an exact single-occurrence anchor. A fixture carrying the
    // anchor must patch; the same fixture lacking it must fail closed, and a
    // duplicated anchor must be refused rather than guessed at.
    {
        const std::string fxFixture =
            "static void present_shot(long frame)\n"
            "{\n"
            "    const uint32_t *pic = NULL;\n"
            "    if(!gpu_texture)SDL_UpdateTexture(s_tex, NULL, pic, w * 4);\n"
            "        next += frame_ticks;\n"
            "            if (s_sc_hold[i]) st.shortcut[i] = true;\n"
            "}\n";

        const auto runtime = rr::patchRunnerEffectsRuntime(fxFixture);
        check(runtime.has_value());
        // The runtime is inserted *before* the presentation function so the
        // hooks below it can call into it.
        check(runtime && runtime->find("rr-fx-1") != std::string::npos);
        check(runtime && runtime->find("RR_EFFECTS_CONTROL_FILE") != std::string::npos);
        check(runtime && runtime->find("static void rr_fx_pixels(") != std::string::npos);
        check(runtime && runtime->find("static uint8_t rr_fx_chaos(") != std::string::npos);
        check(runtime && runtime->find("static double rr_fx_pace_factor(") != std::string::npos);
        check(runtime && runtime->find("static void present_shot(long frame)") != std::string::npos);

        const auto pixels = rr::patchRunnerPixelEffects(fxFixture);
        check(pixels.has_value());
        check(pixels && pixels->find("rr_fx_poll(frames_done())") != std::string::npos);
        check(pixels && pixels->find("rr_fx_pixels(pic, rr_fx_buf") != std::string::npos);
        check(pixels && pixels->find("pic = rr_fx_buf;") != std::string::npos);
        // The filtered buffer must be what SDL_UpdateTexture is handed: the
        // swap has to happen before the upload, not after it.
        check(pixels && pixels->find("pic = rr_fx_buf;") < pixels->rfind("SDL_UpdateTexture(s_tex"));

        const auto slowmo = rr::patchRunnerSlowMotion(fxFixture);
        check(slowmo.has_value());
        check(slowmo && slowmo->find("rr_fx_pace_factor()") != std::string::npos);
        check(slowmo && slowmo->find("next += frame_ticks;") == std::string::npos);

        const auto chaos = rr::patchRunnerControllerChaos(fxFixture);
        check(chaos.has_value());
        // Lag feeds the relabelling, so an inverted press is still inverted
        // after it has been delayed.
        check(chaos && chaos->find("rr_fx_lag(rr_pad, p)") != std::string::npos);
        check(chaos && chaos->find("st.buttons[p] = rr_fx_chaos(rr_pad);") != std::string::npos);
        check(chaos && chaos->find("rr_fx_lag_reset()") != std::string::npos);
        check(chaos && chaos->find("rr_fx_poll(frames_done())") != std::string::npos);

        // Fail closed: no anchor means no patch, never a silent no-op.
        check(!rr::patchRunnerEffectsRuntime("static void show(void) {}\n"));
        check(!rr::patchRunnerPixelEffects("SDL_UpdateTexture(s_tex, NULL, pic, w * 4);\n"));
        check(!rr::patchRunnerSlowMotion("next += other_ticks;\n"));
        check(!rr::patchRunnerControllerChaos("st.shortcut[i] = true;\n"));

        // A duplicated anchor is ambiguous: refuse rather than patch one of them.
        check(!rr::patchRunnerSlowMotion(
            "        next += frame_ticks;\n        next += frame_ticks;\n"));
        check(!rr::patchRunnerPixelEffects(
            "    if(!gpu_texture)SDL_UpdateTexture(s_tex, NULL, pic, w * 4);\n"
            "    if(!gpu_texture)SDL_UpdateTexture(s_tex, NULL, pic, w * 4);\n"));

        // CRLF sources patch the same way as LF ones.
        std::string crlf;
        for (const char c : fxFixture) {
            if (c == '\n') crlf += "\r\n";
            else crlf.push_back(c);
        }
        check(rr::patchRunnerSlowMotion(crlf).has_value());
        check(rr::patchRunnerControllerChaos(crlf).has_value());
        check(rr::patchRunnerPixelEffects(crlf).has_value());
    }

    const auto nativeRewindPrePause = rr::patchRunnerNativeRewindLoop(
        "        if (online || (!open && !inactive)) {\n"
        "            cyc_run_frame();\n"
        "            cyc_host_frame_done(++s_frames_done);\n"
        "        }\n");
    check(nativeRewindPrePause && nativeRewindPrePause->find("rr_rw_poll_control_file();") != std::string::npos);
    check(nativeRewindPrePause && nativeRewindPrePause->find("rr_rw_step_back();") != std::string::npos);
    check(nativeRewindPrePause && nativeRewindPrePause->find("rr_rw_maybe_capture(s_frames_done);") != std::string::npos);
    check(nativeRewindPrePause && nativeRewindPrePause->find("if (!s_rr_rw_active && (online || (!open && !inactive)))") != std::string::npos);

    const auto nativeRewindPostPause = rr::patchRunnerNativeRewindLoop(
        "        if (!s_rr_full_paused && (online || (!open && !inactive))) {\n"
        "            cyc_run_frame();\n"
        "            cyc_host_frame_done(++s_frames_done);\n"
        "        }\n");
    check(nativeRewindPostPause && nativeRewindPostPause->find("rr_rw_step_back();") != std::string::npos);
    check(nativeRewindPostPause && nativeRewindPostPause->find("if (!s_rr_full_paused && !s_rr_rw_active && (online || (!open && !inactive)))") != std::string::npos);
    check(nativeRewindPostPause && nativeRewindPostPause->find("rr_rw_maybe_capture(s_frames_done);") != std::string::npos);
    check(!rr::patchRunnerNativeRewindLoop("different upstream source").has_value());
    const auto overlayHeader = rr::patchRunnerTetrisOverlayUiHeader("bool cyc_state_ui_is_open(void);\n");
    check(overlayHeader && overlayHeader->find("cyc_state_ui_tetris_overlay_active") != std::string::npos);
    // CRLF checkouts (default Git on Windows) must patch cleanly too.
    const auto crlfVisual = rr::patchRunnerVisualHold(
        "static void tcp_window_size(int id, const char *line)\r\n{\r\n}\r\n"
        "    cyc_tcp_register(\"window_size\", \"resize the window (Fit follows its drawable): w, h\", tcp_window_size);\r\n"
        "            cyc_run_frame();\r\n            cyc_session_frame_end();\r\n"
        "    if(!gpu_texture)pic=picture(&w,&h);\r\n#ifdef CYC_WITH_RECOMP_UI\r\n");
    check(crlfVisual && crlfVisual->find("tcp_visual_hold") != std::string::npos);
    const auto crlfRewindTcp = rr::patchRunnerRewindTcp(
        "static void tcp_setup(void)\r\n{\r\n"
        "    cyc_tcp_register(\"state\", \"frame, menu, drive, toast, HLE, disk save, bindings, build\", tcp_state);\r\n"
        "}\r\n");
    check(crlfRewindTcp && crlfRewindTcp->find("cyc_tcp_register(\"rewind\"") != std::string::npos);
#ifdef RR_SUPPORT_DIR
    // Exercise the actual pinned NESRecomp sources too, not only hand-written
    // snippets: each native game build must preserve standard SDL controller
    // mappings while keeping input live behind the launcher panel.
    const auto upstreamRunner = readSource("third_party/nesrecomp/runner/cyc/cyc_sdl.c");
    const auto upstreamHost = readSource("third_party/nesrecomp/runner/cyc/cyc_host.c");
    const auto upstreamInput = readSource("third_party/nesrecomp/runner/cyc/cyc_input.c");
    const auto upstreamStateUi = readSource("third_party/nesrecomp/runner/cyc/cyc_state_ui.cpp");
    const auto upstreamStateUiHeader = readSource("third_party/nesrecomp/runner/cyc/cyc_state_ui.h");
    const auto upstreamUiImgui = readSource("third_party/nesrecomp/runner/cyc/cyc_ui_imgui.cpp");
    const auto actualRunnerPatch = rr::patchRunnerBackgroundControllerInput(upstreamRunner);
    const auto actualHostPatch = rr::patchWindowInputControllerPassthrough(upstreamHost);
    const auto actualRewindUi = rr::patchRunnerRewindStateUi(upstreamStateUi);
    const auto actualRewindHeader = rr::patchRunnerRewindStateUiHeader(upstreamStateUiHeader);
    const auto actualRewindTcp = rr::patchRunnerRewindTcp(upstreamRunner);
    const auto actualNativeRewindLoop = actualRewindTcp
        ? rr::patchRunnerNativeRewindLoop(*actualRewindTcp) : std::nullopt;
    const auto actualTetrisUi = actualRewindUi ? rr::patchRunnerTetrisOverlayUi(*actualRewindUi) : std::nullopt;
    const auto actualTetrisHeader = actualRewindHeader
        ? rr::patchRunnerTetrisOverlayUiHeader(*actualRewindHeader) : std::nullopt;
    const auto actualTetrisImgui = rr::patchRunnerTetrisOverlayImgui(upstreamUiImgui);
    const auto actualTetrisTcp = actualNativeRewindLoop
        ? rr::patchRunnerTetrisOverlayTcp(*actualNativeRewindLoop) : std::nullopt;
    const auto actualStageUi = actualTetrisUi ? rr::patchRunnerStageOverlayUi(*actualTetrisUi) : std::nullopt;
    const auto actualStageHeader = actualTetrisHeader
        ? rr::patchRunnerStageOverlayUiHeader(*actualTetrisHeader) : std::nullopt;
    const auto actualStageImgui = actualTetrisImgui
        ? rr::patchRunnerStageOverlayImgui(*actualTetrisImgui) : std::nullopt;
    const auto actualStageTcp = actualTetrisTcp
        ? rr::patchRunnerStageOverlayTcp(*actualTetrisTcp) : std::nullopt;
    const auto actualSigpipePatch = actualStageTcp
        ? rr::patchRunnerIgnoreSigpipe(*actualStageTcp) : std::nullopt;
    const auto actualExitDumpPatch = actualSigpipePatch
        ? rr::patchRunnerExitRamDump(*actualSigpipePatch) : std::nullopt;
    const auto actualFillWindowPatch = actualExitDumpPatch
        ? rr::patchRunnerFillWindow(*actualExitDumpPatch) : std::nullopt;
    const auto actualSavestateGatePatch = actualFillWindowPatch
        ? rr::patchRunnerSavestateGate(*actualFillWindowPatch) : std::nullopt;
    const auto actualAudioCtrlPatch = actualSavestateGatePatch
        ? rr::patchRunnerAudioController(*actualSavestateGatePatch) : std::nullopt;
    check(actualRunnerPatch.has_value() && actualHostPatch.has_value());
    check(actualRewindUi.has_value() && actualRewindHeader.has_value() && actualRewindTcp.has_value());
    check(actualRewindUi->find("RR_SAVESTATES_UNLOCKED") != std::string::npos);
    check(actualTetrisUi.has_value() && actualTetrisHeader.has_value() &&
          actualTetrisImgui.has_value() && actualTetrisTcp.has_value());
    check(actualStageUi.has_value() && actualStageHeader.has_value() &&
          actualStageImgui.has_value() && actualStageTcp.has_value());
    check(actualSigpipePatch.has_value());
    check(actualSigpipePatch->find("signal(SIGPIPE, SIG_IGN);") != std::string::npos);
    check(!rr::patchRunnerIgnoreSigpipe("different upstream source").has_value());
    check(actualExitDumpPatch.has_value());
    check(actualExitDumpPatch->find("last-game-ram.txt") != std::string::npos);
    check(!rr::patchRunnerExitRamDump("different upstream source").has_value());
    check(actualFillWindowPatch.has_value());
    check(actualFillWindowPatch->find("SDL_RenderSetLogicalSize(s_ren, 0, 0)") != std::string::npos);
    check(actualFillWindowPatch->find("SDL_GetRendererOutputSize(s_ren, &rr_ow, &rr_oh)") != std::string::npos);
    check(!rr::patchRunnerFillWindow("different upstream source").has_value());
    check(actualSavestateGatePatch.has_value());
    check(actualSavestateGatePatch->find("rr_savestates_unlocked()") != std::string::npos);
    check(!rr::patchRunnerSavestateGate("different upstream source").has_value());
    check(actualAudioCtrlPatch.has_value());
    check(actualAudioCtrlPatch->find("cyc_tcp_register(\"audio\"") != std::string::npos);
    check(actualAudioCtrlPatch->find("rr_audio_process_s16") != std::string::npos);
    check(actualTetrisUi->find("RETRO ROULETTE · TETRIS CHALLENGE") != std::string::npos);
    check(actualTetrisUi->find("tetris_overlay_goal") != std::string::npos);
    check(actualTetrisImgui->find("cyc_state_ui_tetris_overlay_active()") != std::string::npos);
    check(actualTetrisTcp->find("cyc_tcp_register(\"tetris_overlay\"") != std::string::npos);
    check(actualStageUi->find("RETRO ROULETTE · STAGE") != std::string::npos);
    check(actualStageImgui->find("cyc_state_ui_stage_overlay_active()") != std::string::npos);
    check(actualStageTcp->find("cyc_tcp_register(\"stage_overlay\"") != std::string::npos);
    check(actualRunnerPatch->find("RR_ALLOW_BACKGROUND_INPUT") != std::string::npos);
    check(actualRunnerPatch->find("SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, bg_val, SDL_HINT_OVERRIDE);") != std::string::npos);
    check(actualRunnerPatch->find("if (s_hidden) SDL_SetHint") == std::string::npos);
    check(actualHostPatch->find("input_next < input_count") != std::string::npos);
    check(upstreamRunner.find("SDL_CONTROLLERDEVICEADDED || ev.type == SDL_CONTROLLERDEVICEREMOVED") != std::string::npos);
    check(upstreamInput.find("CYC_PAD_BUTTON(SDL_CONTROLLER_BUTTON_A)") != std::string::npos);
    check(upstreamInput.find("CYC_PAD_BUTTON(SDL_CONTROLLER_BUTTON_X)") != std::string::npos);
    check(upstreamInput.find("SDL_CONTROLLER_AXIS_LEFTX") != std::string::npos);
    check(upstreamInput.find("SDL_CONTROLLER_AXIS_LEFTY") != std::string::npos);
#endif

    rr::SharedSeedPackage sharedSeed;
    sharedSeed.seed = "blind-seed-42";
    sharedSeed.goal = 24;
    sharedSeed.startingLives = 4;
    sharedSeed.rampStyle = rr::RampStyle::Fast;
    sharedSeed.blind = true;
    sharedSeed.games = {
        {24592, "e7d818e128593109b5c480497a050facc0744f1b", 175},
        {65552, "5911a6fe7a20a514f130fbca3b9ef5e8481fd9f2", 0},
    };
    std::string seedError;
    const auto sharedSeedText = rr::serializeSharedSeed(sharedSeed, seedError);
    check(sharedSeedText.has_value() && seedError.empty());
    const auto parsedSharedSeed = rr::parseSharedSeed(*sharedSeedText, seedError);
    check(parsedSharedSeed.has_value() && seedError.empty());
    check(parsedSharedSeed->seed == sharedSeed.seed && parsedSharedSeed->goal == sharedSeed.goal);
    check(parsedSharedSeed->startingLives == sharedSeed.startingLives && parsedSharedSeed->rampStyle == sharedSeed.rampStyle);
    check(parsedSharedSeed->blind == true);
    check(parsedSharedSeed->games.size() == 2);
    check(parsedSharedSeed->games[0].sha1 == sharedSeed.games[0].sha1);
    check(parsedSharedSeed->games[0].selectionWeight == 175 && parsedSharedSeed->games[1].selectionWeight == 0);
    const auto shareCode = rr::encodeShareCode(sharedSeed, seedError);
    check(shareCode.has_value() && seedError.empty() && rr::looksLikeShareCode(*shareCode));
    const auto decodedShare = rr::decodeShareCode("  " + *shareCode + "\n", seedError);
    check(decodedShare.has_value() && seedError.empty());
    check(decodedShare->seed == sharedSeed.seed && decodedShare->goal == sharedSeed.goal);
    check(decodedShare->startingLives == sharedSeed.startingLives && decodedShare->rampStyle == sharedSeed.rampStyle);
    check(decodedShare->blind == sharedSeed.blind);
    check(decodedShare->games.size() == 2);
    check(decodedShare->games[0].fileSize == sharedSeed.games[0].fileSize &&
          decodedShare->games[0].sha1 == sharedSeed.games[0].sha1 &&
          decodedShare->games[0].selectionWeight == 175);
    check(decodedShare->games[1].selectionWeight == 0);
    std::string tamperedCode = *shareCode;
    tamperedCode.back() = (tamperedCode.back() == 'A') ? 'B' : 'A';
    check(!rr::decodeShareCode(tamperedCode, seedError).has_value());
    check(!rr::looksLikeShareCode("COSMIC-STAR-42"));
    check(rr::parseSharedSeed("RETRO-ROULETTE-SEED\t2\n", seedError) == std::nullopt);
    auto allDisabledSeed = sharedSeed;
    allDisabledSeed.games[0].selectionWeight = 0;
    check(!rr::serializeSharedSeed(allDisabledSeed, seedError));
    const auto badFingerprintText = std::string("RETRO-ROULETTE-SEED\t1\nseed\t41\ngoal\t1\nhearts\t3\nramp\t0\ngame\t24592\tbad\t100\nend\n");
    check(!rr::parseSharedSeed(badFingerprintText, seedError));

    const auto* pacman = rr::findSupportedRom(24592, "e7d818e128593109b5c480497a050facc0744f1b");
    check(pacman && pacman->gameTitle == "Pac-Man" && pacman->difficulty == 1);
    check(pacman->publisher == "Namco" && pacman->series == "Pac-Man" && pacman->releaseYear == 1984);
    check(std::find(pacman->genres.begin(), pacman->genres.end(), "Maze") != pacman->genres.end());
    const auto* cookie = rr::findSupportedRom(196624, "f766507accc0976202c0124d991ddac182cd1aa8");
    check(cookie && cookie->gameTitle == "Yoshi’s Cookie" && cookie->difficulty == 2);
    const auto* woods = rr::findSupportedRom(524304, "f0ba657b91d96062d9dbfbaea81bf6ad4b3e5023");
    check(woods && woods->gameTitle == "Wario’s Woods" && woods->difficulty == 3);
    const auto* drMario = rr::findSupportedRom(65552, "5911a6fe7a20a514f130fbca3b9ef5e8481fd9f2");
    check(drMario && drMario->gameTitle == "Dr. Mario" && drMario->revision == "Europe" && drMario->difficulty == 4);
    const auto* smb = rr::findSupportedRom(40976, "353bc2203f8626c5a52cf1e47264acad07503c01");
    check(smb && smb->gameTitle == "Super Mario Bros." && smb->revision == "Europe (alternate 1)" && smb->difficulty == 3);
    check(smb->publisher == "Nintendo" && smb->series == "Super Mario Bros." && smb->releaseYear == 1987);
    check(std::find(smb->genres.begin(), smb->genres.end(), "Platformer") != smb->genres.end());
    const auto* marioYoshi = rr::findSupportedRom(163856, "9ca35258a3637b43c45ef7f17a75c7b32ea969a8");
    check(marioYoshi && marioYoshi->gameTitle == "Mario & Yoshi" && marioYoshi->revision == "Europe");
    check(std::find(marioYoshi->genres.begin(), marioYoshi->genres.end(), "Puzzle") != marioYoshi->genres.end());
    const auto* punchOut = rr::findSupportedRom(262160, "fad710ce737b489b35834aaf43d6660fc3a6b79f");
    check(punchOut && punchOut->gameTitle == "Mike Tyson’s Punch-Out!!" && punchOut->revision == "Europe (PRG 1)");
    const auto* zelda2 = rr::findSupportedRom(262160, "354577d85f6cdaf105b708013b20ac936dc32fa1");
    check(zelda2 && zelda2->gameTitle == "Zelda II: The Adventure of Link" && zelda2->revision == "Europe (PRG 2)");
    const std::vector<std::pair<std::uint64_t, std::string>> remainingRepositoryRoms{
        {786448, "f324e7c8c3ad102ecdcca011ecc494f6f345d768"},  // Kirby's Adventure
        {262288, "82e8d9e63a2f7cdaefc89ca3a8946b793b15db76"},  // Ninja Gaiden
        {49168, "a99f922e9da20b2a27e4398348505d2e9d15271b"},   // Tetris
    };
    for (const auto& fingerprint : remainingRepositoryRoms)
        check(rr::findSupportedRom(fingerprint.first, fingerprint.second) != nullptr);
    const std::vector<std::pair<std::uint64_t, std::string>> removedRoms{
        {24592, "406542b9f2bd1b88ed6f3cfc58b6d55bbbbae2da"},   // Excitebike
        {131088, "3fee66db182cfcf38249815abacf579b933896cb"},  // Metroid (Europe)
        {262160, "1975dcab8a9ef18439fe7633b718ae283afcdd10"},  // Teenage Mutant Hero Turtles
        {131088, "0d6e5910d09cba12fb8b61123e6f3087a90f503c"},  // Castlevania
        {131088, "c9ea66bb7cb30ad5343f1721b1d4d3219859319b"},  // Contra
        {65552, "c44b17be729ab8dbfa534d92d931503bb42e56d4"},   // Donkey Kong Classics
        {131088, "1e7e0147dd9275737ca2143de2047cbc9bb12698"},  // Ghosts'n Goblins (USA)
        {131088, "166a5b1344b17f98b6b18794094f745f8a7435b8"},  // Metroid (USA)
        {262160, "62e587ce49ff641fac3be1e6268d21038212d0fa"},  // Lemmings
        {262160, "6e4cd6fa5c1b2df9ea78f85b95599bc4585ce9bb"},  // Teenage Mutant Ninja Turtles (USA)
        {262160, "7ebcfdc5cebfcd64bb371ede1af42e1b36a7e3e1"},  // The Adventures of Bayou Billy
        {3145728, "754bfab196c40799a74a79d2bf51dbb850163334"}, // Super Metroid
    };
    for (const auto& fingerprint : removedRoms)
        check(rr::findSupportedRom(fingerprint.first, fingerprint.second) == nullptr);
    const auto* dkcSnes = rr::findSupportedRom(4194304, "cd606e77ab2034438e06891cd2d067dad69b4d1a");
    check(dkcSnes && dkcSnes->gameTitle == "Donkey Kong Country" && dkcSnes->console == "SNES");
    const auto* smwSnes = rr::findSupportedRom(524288, "6b47bb75d16514b6a476aa0c73a683a2a4c18765");
    check(smwSnes && smwSnes->gameTitle == "Super Mario World" && smwSnes->console == "SNES");
    const auto* yoshisIslandSnes = rr::findSupportedRom(
        2097152, "34612a93741f156d6e497462ab7f253cb8a959a0");
    check(yoshisIslandSnes && yoshisIslandSnes->gameTitle == "Super Mario World 2: Yoshi’s Island" &&
          yoshisIslandSnes->console == "SNES" && yoshisIslandSnes->revision == "USA (Rev 1)");
    const auto* turtlesInTimeSnes = rr::findSupportedRom(
        1048576, "4f8fc0f45023e0339e501054b253c33f479a001a");
    check(turtlesInTimeSnes &&
          turtlesInTimeSnes->gameTitle == "Teenage Mutant Ninja Turtles IV: Turtles in Time" &&
          turtlesInTimeSnes->console == "SNES" && turtlesInTimeSnes->publisher == "Konami");
    check(rr::findSupportedRom(24592, "0000000000000000000000000000000000000000") == nullptr);
    check(rr::findSupportedRom(24593, "e7d818e128593109b5c480497a050facc0744f1b") == nullptr);
    std::set<std::string> catalogTitles;
    std::size_t snesCatalogEntries = 0;
    std::size_t genesisCatalogEntries = 0;
    std::size_t gbCatalogEntries = 0;
    for (const auto& rom : rr::supportedRoms()) {
        check(rom.console == "NES" || rom.console == "SNES" || rom.console == "Genesis" ||
              rom.console == "GB");
        if (rom.console == "SNES") ++snesCatalogEntries;
        if (rom.console == "Genesis") ++genesisCatalogEntries;
        /* Game Boy entries carry both fingerprints: SHA-1 is what the launcher
         * matches on, SHA-256 is what the gbcllr build verifies. */
        if (rom.console == "GB") {
            ++gbCatalogEntries;
            check(rom.sha1.size() == 40 && rom.crc32 != 0);
        }
        if (rom.console == "Genesis") {
            check(rom.crc32 != 0 && rom.sha1.empty());
        } else {
            check(rom.sha1.size() == 40);
        }
        check(rom.fileSize > 16 && rom.difficulty >= 1 && rom.difficulty <= 5);
        check(!rom.publisher.empty() && !rom.series.empty() && rom.releaseYear >= 1980 && !rom.genres.empty());
        check(rr::findSupportedRom(rom.fileSize, rom.sha1, rom.crc32) == &rom);
        catalogTitles.insert(rom.gameTitle);
    }
    check(gbCatalogEntries == 6);
    check(rr::supportedRoms().size() == 52);
    /* 46 pre-existing titles plus these six distinct Game Boy ones. */
    check(catalogTitles.size() == 52);
    check(snesCatalogEntries == 25);
    check(genesisCatalogEntries == 4);
    check(rr::findSupportedRom(262160, "7841c458014849207bb63b60e1da7d5c6884c5dd") == nullptr);
    // A library written before build stamps existed has no stamp to read, so the
    // field has to be last and default to empty: the entry is then retired and
    // rebuilt instead of being launched from a binary of unknown vintage.
    const rr::Game unstamped{"id", "Title", "SNES", 1, "", "", ""};
    check(unstamped.buildStamp.empty());
    const std::vector<rr::Game> games{
        {"pac", "Pac-Man", "NES", 1, "", "", ""},
        {"cookie", "Yoshi’s Cookie", "NES", 2, "", "", ""},
        {"woods", "Wario’s Woods", "NES", 3, "", "", ""},
        {"drmario", "Dr. Mario", "NES", 4, "", "", ""},
    };
    const std::vector<std::size_t> all{0, 1, 2, 3};
    const auto first = rr::makeRun(games, all, 30, "fixed-seed");
    const auto second = rr::makeRun(games, all, 30, "fixed-seed");
    check(first.size() == 30);
    check(first.front().number == 1 && first.back().number == 30);
    std::set<int> pacmanLevels;
    std::set<int> cookieLevels;
    std::set<int> drMarioLevels;
    for (std::size_t i = 0; i < first.size(); ++i) {
        check(first[i].gameIndex == second[i].gameIndex);
        check(first[i].gameLevel == second[i].gameLevel);
        check(first[i].pressure >= 1 && first[i].pressure <= 5);
        check(first[i].gameIndex < games.size());
        if (i > 0) check(first[i].gameIndex != first[i - 1].gameIndex);
        if (first[i].gameIndex == 0) {
            check(first[i].gameLevel == static_cast<int>(i));
            pacmanLevels.insert(first[i].gameLevel);
        } else if (first[i].gameIndex == 1) {
            check(first[i].gameLevel >= 0 && first[i].gameLevel <= 99);
            cookieLevels.insert(first[i].gameLevel);
        } else if (first[i].gameIndex == 2) {
            check(first[i].gameLevel >= 0 && first[i].gameLevel <= 103);
        } else {
            check(first[i].gameIndex == 3 && first[i].gameLevel >= 0 && first[i].gameLevel <= 20);
            drMarioLevels.insert(first[i].gameLevel);
        }
    }
    check(!pacmanLevels.empty());
    check(cookieLevels.size() > 1);
    check(!drMarioLevels.empty());
    check(pacmanLevels.size() == static_cast<std::size_t>(std::count_if(first.begin(), first.end(),
        [](const rr::Stage& stage) { return stage.gameIndex == 0; })));
    const auto solo = rr::makeRun(games, {1}, 30, "solo");
    std::set<int> soloCookieLevels;
    for (const auto& stage : solo) {
        check(stage.gameIndex == 1 && stage.gameLevel >= 0 && stage.gameLevel <= 99);
        soloCookieLevels.insert(stage.gameLevel);
    }
    check(soloCookieLevels.size() > 1);
    const auto cookieProgression = rr::makeRun(games, {1}, 100, "cookie-progress-bias");
    int earlyLevelTotal = 0;
    int lateLevelTotal = 0;
    for (int i = 0; i < 20; ++i) {
        earlyLevelTotal += cookieProgression[static_cast<std::size_t>(i)].gameLevel;
        lateLevelTotal += cookieProgression[static_cast<std::size_t>(80 + i)].gameLevel;
    }
    check(lateLevelTotal > earlyLevelTotal + 20 * 35);
    const auto drMarioProgression = rr::makeRun(games, {3}, 100, "dr-mario-progress-bias");
    earlyLevelTotal = 0;
    lateLevelTotal = 0;
    for (int i = 0; i < 20; ++i) {
        earlyLevelTotal += drMarioProgression[static_cast<std::size_t>(i)].gameLevel;
        lateLevelTotal += drMarioProgression[static_cast<std::size_t>(80 + i)].gameLevel;
    }
    check(lateLevelTotal > earlyLevelTotal + 20 * 5);
    // Dr. Mario's ramp opens at level 4 (20 viruses) rather than level 0 (4
    // viruses), so the easy end of the ROM's range stops turning up: the old
    // weights put about twelve of a hundred stages at level 2 or below.
    int drMarioEasyStages = 0;
    int drMarioHardStages = 0;
    for (const auto& stage : drMarioProgression) {
        check(stage.gameLevel >= 2 && stage.gameLevel <= 20); // 4 and 8 viruses stay out.
        if (stage.gameLevel <= 3) ++drMarioEasyStages;
        if (stage.gameLevel >= 11) ++drMarioHardStages;
    }
    check(drMarioEasyStages <= 20);
    check(drMarioHardStages >= 45);
    const std::vector<rr::Game> smbGame{{"smb", "Super Mario Bros.", "NES", 3, "", "", ""}};
    const auto smbLevels = rr::makeRun(smbGame, {0}, 100, "smb-world-progression");
    const auto smbLevelsAgain = rr::makeRun(smbGame, {0}, 100, "smb-world-progression");
    earlyLevelTotal = 0;
    lateLevelTotal = 0;
    std::set<int> selectedSmbLevels;
    for (int i = 0; i < 100; ++i) {
        const int level = smbLevels[static_cast<std::size_t>(i)].gameLevel;
        check(level >= 0 && level <= 31);
        check(level == smbLevelsAgain[static_cast<std::size_t>(i)].gameLevel);
        selectedSmbLevels.insert(level);
        if (i < 20) earlyLevelTotal += level;
        if (i >= 80) lateLevelTotal += level;
    }
    check(selectedSmbLevels.size() > 8);
    check(lateLevelTotal > earlyLevelTotal + 20 * 10);
    // Teenage Mutant Ninja Turtles IV: the level is the game's own stage index
    // ($7E:1782), zero-based over the ten entries of its dispatch table at
    // $81:F429. All ten are drawn from: index 0 is the start the game gives
    // anyway, and a seeded run reproduces every draw exactly.
    const std::vector<rr::Game> tmnt4Game{
        {"tmnt4", "Teenage Mutant Ninja Turtles IV: Turtles in Time", "SNES", 4, "", "", ""}};
    const auto tmnt4Levels = rr::makeRun(tmnt4Game, {0}, 100, "tmnt4-stage-progression");
    const auto tmnt4LevelsAgain = rr::makeRun(tmnt4Game, {0}, 100, "tmnt4-stage-progression");
    int earlyTmnt4Total = 0;
    int lateTmnt4Total = 0;
    std::set<int> selectedTmnt4Stages;
    for (int i = 0; i < 100; ++i) {
        const int level = tmnt4Levels[static_cast<std::size_t>(i)].gameLevel;
        check(level >= 0 && level <= 9);
        check(level == tmnt4LevelsAgain[static_cast<std::size_t>(i)].gameLevel);
        selectedTmnt4Stages.insert(level);
        if (i < 20) earlyTmnt4Total += level;
        if (i >= 80) lateTmnt4Total += level;
    }
    check(!selectedTmnt4Stages.empty());
    check(lateTmnt4Total > earlyTmnt4Total);
    const std::vector<rr::Game> sixNewGames{
        {"gng", "Ghosts’n Goblins (USA)", "NES", 5, "", "", ""},
        {"metroid", "Metroid", "NES", 4, "", "", ""},
        {"punch", "Mike Tyson’s Punch-Out!!", "NES", 4, "", "", ""},
        {"turtles", "Teenage Mutant Hero Turtles", "NES", 4, "", "", ""},
        {"zelda2", "Zelda II: The Adventure of Link", "NES", 5, "", "", ""},
        {"ninja-gaiden", "Ninja Gaiden", "NES", 4, "", "", ""},
    };
    const auto newGameStages = rr::makeRun(sixNewGames, {0, 1, 2, 3, 4, 5}, 500, "new-games");
    const auto newGameStagesAgain = rr::makeRun(sixNewGames, {0, 1, 2, 3, 4, 5}, 500, "new-games");
    std::vector<int> newGameCounts(6, 0);
    for (std::size_t i = 0; i < newGameStages.size(); ++i) {
        const auto& stage = newGameStages[i];
        check(stage.gameIndex == newGameStagesAgain[i].gameIndex && stage.gameLevel == newGameStagesAgain[i].gameLevel);
        const int maximum = stage.gameIndex == 0 ? 10 : stage.gameIndex == 1 ? 4 :
            stage.gameIndex == 2 ? 13 : stage.gameIndex == 3 ? 5 : stage.gameIndex == 4 ? 12 : 21;
        check(stage.gameLevel >= 0 && stage.gameLevel <= maximum);
        ++newGameCounts[stage.gameIndex];
    }
    for (const int count : newGameCounts) check(count > 0);
    const auto ghostsStages = rr::makeRun(sixNewGames, {0}, 100, "ghosts-stage-progression");
    const auto ghostsStagesAgain = rr::makeRun(sixNewGames, {0}, 100, "ghosts-stage-progression");
    earlyLevelTotal = 0;
    lateLevelTotal = 0;
    std::set<int> selectedGhostsStages;
    for (int i = 0; i < 100; ++i) {
        const int level = ghostsStages[static_cast<std::size_t>(i)].gameLevel;
        check(level >= 0 && level <= 10);
        check(level == ghostsStagesAgain[static_cast<std::size_t>(i)].gameLevel);
        selectedGhostsStages.insert(level);
        if (i < 20) earlyLevelTotal += level;
        if (i >= 80) lateLevelTotal += level;
    }
    check(selectedGhostsStages.size() > 8);
    check(lateLevelTotal > earlyLevelTotal + 20 * 4);

    const auto ninjaStages = rr::makeRun(sixNewGames, {5}, 100, "ninja-gaiden-progression");
    const auto ninjaStagesAgain = rr::makeRun(sixNewGames, {5}, 100, "ninja-gaiden-progression");
    earlyLevelTotal = 0;
    lateLevelTotal = 0;
    std::set<int> selectedNinjaStages;
    for (int i = 0; i < 100; ++i) {
        const int level = ninjaStages[static_cast<std::size_t>(i)].gameLevel;
        check(level >= 0 && level <= 21);
        check(level == ninjaStagesAgain[static_cast<std::size_t>(i)].gameLevel);
        selectedNinjaStages.insert(level);
        if (i < 20) earlyLevelTotal += level;
        if (i >= 80) lateLevelTotal += level;
    }
    check(selectedNinjaStages.size() > 8);
    check(lateLevelTotal > earlyLevelTotal + 20 * 7);

    const std::vector<rr::Game> newStageGames{
        {"contra", "Contra", "NES", 4, "", "", ""},
        {"tetris", "Tetris", "NES", 2, "", "", ""},
        {"lemmings", "Lemmings", "NES", 3, "", "", ""},
        {"zelda2", "Zelda II: The Adventure of Link", "NES", 5, "", "", ""},
        {"kirby", "Kirby’s Adventure", "NES", 2, "", "", ""},
    };
    const int maxLevels[] = {7, 19, 119, 12, 45};
    for (std::size_t gameIndex = 0; gameIndex < newStageGames.size(); ++gameIndex) {
        const auto run = rr::makeRun(newStageGames, {gameIndex}, 120, "new-stage-ramp");
        int earlyTotal = 0;
        int lateTotal = 0;
        std::set<int> observed;
        for (std::size_t i = 0; i < run.size(); ++i) {
            check(run[i].gameLevel >= 0 && run[i].gameLevel <= maxLevels[gameIndex]);
            observed.insert(run[i].gameLevel);
            if (i < 20) earlyTotal += run[i].gameLevel;
            if (i >= 100) lateTotal += run[i].gameLevel;
        }
        check(observed.size() > 2);
        check(lateTotal > earlyTotal + 20 * (maxLevels[gameIndex] / 3));
    }

    const std::vector<rr::Game> dkClassics{{"dk-classics", "Donkey Kong Classics", "NES", 3, "", "", ""}};
    const auto tetrisSeed = rr::makeRun(newStageGames, {1}, 30, "tetris-life-buffer", {}, 4);
    const auto tetrisSeedAgain = rr::makeRun(newStageGames, {1}, 30, "tetris-life-buffer", {}, 4);
    check(tetrisSeed.size() == 34); // 30 clear goals + (5 lives - 1) retry stages.
    for (std::size_t i = 0; i < tetrisSeed.size(); ++i) {
        check(tetrisSeed[i].gameIndex == 1);
        check(tetrisSeed[i].number == static_cast<int>(i + 1));
        check(tetrisSeed[i].gameLevel == tetrisSeedAgain[i].gameLevel);
    }
    check(rr::decodeTetrisLineCount(0x00, 0x00) == 0);
    check(rr::decodeTetrisLineCount(0x34, 0x00) == 34);
    check(rr::decodeTetrisLineCount(0x99, 0x01) == 199);
    check(!rr::decodeTetrisLineCount(0x1A, 0x00));

    const auto dkModes = rr::makeRun(dkClassics, {0}, 500, "dk-classics-modes");
    const auto dkModesAgain = rr::makeRun(dkClassics, {0}, 500, "dk-classics-modes");
    std::set<int> selectedDkModes;
    for (std::size_t i = 0; i < dkModes.size(); ++i) {
        check(dkModes[i].gameIndex == 0 && dkModes[i].gameLevel >= 0 && dkModes[i].gameLevel <= 3);
        check(dkModes[i].gameLevel == dkModesAgain[i].gameLevel);
        selectedDkModes.insert(dkModes[i].gameLevel);
    }
    check(selectedDkModes.size() == 4);

    rr::RunSettings noRamp;
    noRamp.rampStyle = rr::RampStyle::None;
    const auto flatRun = rr::makeRun(games, all, 30, "custom-flat", noRamp);
    const auto flatRunAgain = rr::makeRun(games, all, 30, "custom-flat", noRamp);
    for (std::size_t i = 0; i < flatRun.size(); ++i) {
        check(flatRun[i].pressure == 1);
        check(flatRun[i].gameIndex == flatRunAgain[i].gameIndex);
        check(flatRun[i].gameLevel == flatRunAgain[i].gameLevel);
    }
    auto weightedGames = games;
    weightedGames[0].selectionWeight = 400;
    weightedGames[1].selectionWeight = 100;
    weightedGames[2].selectionWeight = 100;
    const auto weightedRun = rr::makeRun(weightedGames, all, 3000, "game-weights");
    std::vector<int> gameCounts(games.size(), 0);
    bool weightedRepeatSeen = false;
    for (std::size_t i = 0; i < weightedRun.size(); ++i) {
        ++gameCounts[weightedRun[i].gameIndex];
        if (i > 0 && weightedRun[i].gameIndex == weightedRun[i - 1].gameIndex) weightedRepeatSeen = true;
    }
    check(gameCounts[0] > gameCounts[1] && gameCounts[0] > gameCounts[2]);
    check(gameCounts[0] > gameCounts[1] + gameCounts[2]);
    check(weightedRepeatSeen);
    auto differentStars = weightedGames;
    differentStars[0].difficulty = 5;
    differentStars[1].difficulty = 1;
    differentStars[2].difficulty = 4;
    const auto sameWeightsDifferentStars = rr::makeRun(differentStars, all, 3000, "game-weights");
    for (std::size_t i = 0; i < weightedRun.size(); ++i) {
        check(weightedRun[i].gameIndex == sameWeightsDifferentStars[i].gameIndex);
        check(weightedRun[i].gameLevel == sameWeightsDifferentStars[i].gameLevel);
    }
    auto zeroWeightGames = weightedGames;
    zeroWeightGames[2].selectionWeight = 0;
    const auto zeroExcludedRun = rr::makeRun(zeroWeightGames, all, 100, "zero-weight");
    for (const auto& stage : zeroExcludedRun) check(stage.gameIndex != 2);

    rr::RunSettings gentleRamp;
    gentleRamp.rampStyle = rr::RampStyle::Gentle;
    rr::RunSettings fastRamp;
    fastRamp.rampStyle = rr::RampStyle::Fast;
    const auto gentleRun = rr::makeRun(games, {1}, 20, "custom-pace", gentleRamp);
    const auto fastRun = rr::makeRun(games, {1}, 20, "custom-pace", fastRamp);
    for (std::size_t i = 0; i < gentleRun.size(); ++i) {
        check(gentleRun[i].pressure <= fastRun[i].pressure);
    }

    const auto woodsOnly = rr::makeRun(games, {2}, 4, "woods-only");
    std::set<int> woodsLevels;
    for (const auto& stage : woodsOnly) {
        check(stage.gameIndex == 2 && stage.gameLevel >= 0 && stage.gameLevel <= 103);
        woodsLevels.insert(stage.gameLevel);
    }
    check(woodsLevels.size() > 1);
    const auto woodsProgression = rr::makeRun(games, {2}, 100, "woods-progress-bias");
    int earlyWoodsLevelTotal = 0;
    int lateWoodsLevelTotal = 0;
    for (int i = 0; i < 20; ++i) {
        earlyWoodsLevelTotal += woodsProgression[static_cast<std::size_t>(i)].gameLevel;
        lateWoodsLevelTotal += woodsProgression[static_cast<std::size_t>(80 + i)].gameLevel;
    }
    check(lateWoodsLevelTotal > earlyWoodsLevelTotal + 20 * 35);
    const auto pacmanOnly = rr::makeRun(games, {0}, 4, "pacman-only");
    for (std::size_t i = 0; i < pacmanOnly.size(); ++i) {
        check(pacmanOnly[i].gameIndex == 0);
        check(pacmanOnly[i].gameLevel == static_cast<int>(i));
    }
    bool threw = false;
    try { (void)rr::makeRun(games, {}, 10, "empty"); }
    catch (const std::invalid_argument&) { threw = true; }
    check(threw);
    auto disabledGames = games;
    for (auto& game : disabledGames) game.selectionWeight = 0;
    threw = false;
    try { (void)rr::makeRun(disabledGames, all, 10, "zero-all"); }
    catch (const std::invalid_argument&) { threw = true; }
    check(threw);

    // Mega Man 1-6 catalog, stage pools, startup patchers, and clear detectors.
    check(rr::findSupportedRom(131088, "f0cc04fbebb2552687309da9af94750f7161d722") != nullptr);
    check(rr::findSupportedRom(262160, "6b5b9235c3f630486ed8f07a133b044eaa2e22b2") != nullptr);
    check(rr::findSupportedRom(393232, "53197445e137e47a73fd4876b87e288ed0fed5c6") != nullptr);
    check(rr::findSupportedRom(524304, "2ae9a049dafc8c7577584b4b9256f7ef8932b29c") != nullptr);
    check(rr::findSupportedRom(524304, "1748e9b6ecff0c01dd14ecc7a48575e74f88b778") != nullptr);
    check(rr::findSupportedRom(524304, "32774f6a0982534272679ac424c4191f1be5f689") != nullptr);

    const std::vector<rr::Game> megaManGames{
        {"mm1", "Mega Man", "NES", 4, "", "", ""},
        {"mm2", "Mega Man 2", "NES", 4, "", "", ""},
        {"mm3", "Mega Man 3", "NES", 4, "", "", ""},
        {"mm4", "Mega Man 4", "NES", 4, "", "", ""},
        {"mm5", "Mega Man 5", "NES", 4, "", "", ""},
        {"mm6", "Mega Man 6", "NES", 4, "", "", ""},
    };
    const int mmMaxStages[] = {9, 13, 17, 15, 15, 15};
    for (std::size_t gi = 0; gi < megaManGames.size(); ++gi) {
        const auto run = rr::makeRun(megaManGames, {gi}, 120, "megaman-ramp");
        int earlyTotal = 0;
        int lateTotal = 0;
        std::set<int> seen;
        for (std::size_t i = 0; i < run.size(); ++i) {
            check(run[i].gameLevel >= 0 && run[i].gameLevel <= mmMaxStages[gi]);
            seen.insert(run[i].gameLevel);
            if (i < 20) earlyTotal += run[i].gameLevel;
            if (i >= 100) lateTotal += run[i].gameLevel;
        }
        check(seen.size() > 5);
        check(lateTotal > earlyTotal + 20 * (mmMaxStages[gi] / 3));
    }

    // Synthetic ROM tests for Mega Man 1-6 startup patchers (positive + reject).
    {
        std::vector<std::uint8_t> mm1(16 + 8 * 0x4000, 0x00);
        const std::uint8_t h1[] = {0x4E, 0x45, 0x53, 0x1A, 0x08, 0x00, 0x21, 0x44, 0x69, 0x73, 0x6B};
        std::copy(std::begin(h1), std::end(h1), mm1.begin());
        const std::size_t hk1 = 16 + 5 * 0x4000 + (0x9046 - 0x8000);
        mm1[hk1] = 0x20; mm1[hk1 + 1] = 0x56; mm1[hk1 + 2] = 0xF9;
        const std::size_t np1 = 16 + 7 * 0x4000 + (0xD890 - 0xC000);
        mm1[np1] = 0x20; mm1[np1 + 1] = 0xF6; mm1[np1 + 2] = 0xBF;
        check(rr::applyMegaMan1StageStartupPatch(mm1));
        check(mm1[7] == 0x00 && mm1[15] == 0x00);
        check(mm1[hk1] == 0x4C && mm1[hk1 + 1] == 0x76 && mm1[hk1 + 2] == 0xBF);
        check(mm1[np1] == 0xEA && mm1[np1 + 2] == 0xEA);
        check(!rr::applyMegaMan1StageStartupPatch(mm1));
    }
    {
        std::vector<std::uint8_t> mm2(16 + 16 * 0x4000, 0xFF);
        const std::uint8_t h2[] = {0x4E, 0x45, 0x53, 0x1A, 0x10, 0x00, 0x11, 0x00};
        std::copy(std::begin(h2), std::end(h2), mm2.begin());
        const std::size_t hk2 = 16 + 14 * 0x4000 + (0x805F - 0x8000);
        mm2[hk2] = 0x20; mm2[hk2 + 1] = 0x57; mm2[hk2 + 2] = 0xC5;
        check(rr::applyMegaMan2StageStartupPatch(mm2));
        check(mm2[hk2] == 0x4C && mm2[hk2 + 1] == 0x00 && mm2[hk2 + 2] == 0xF3);
        const std::size_t st2 = 16 + 15 * 0x4000 + (0xF300 - 0xC000);
        // Verify BCC +4 skips only $9A=$FF (leaving $9B=$07 and $9C..$A6=$1C unconditional).
        check(mm2[st2 + 0x16] == 0xC9 && mm2[st2 + 0x17] == 0x08 &&
              mm2[st2 + 0x18] == 0x90 && mm2[st2 + 0x19] == 0x04);
        check(mm2[st2 + 0x1A] == 0xA9 && mm2[st2 + 0x1B] == 0xFF &&
              mm2[st2 + 0x1C] == 0x85 && mm2[st2 + 0x1D] == 0x9A);
        check(mm2[st2 + 0x1E] == 0xA9 && mm2[st2 + 0x1F] == 0x07 &&
              mm2[st2 + 0x20] == 0x85 && mm2[st2 + 0x21] == 0x9B);
        check(mm2[st2 + 0x22] == 0xA2 && mm2[st2 + 0x23] == 0x0A &&
              mm2[st2 + 0x24] == 0xA9 && mm2[st2 + 0x25] == 0x1C &&
              mm2[st2 + 0x26] == 0x95 && mm2[st2 + 0x27] == 0x9C);
        check(!rr::applyMegaMan2StageStartupPatch(mm2));
    }
    {
        std::vector<std::uint8_t> mm3(16 + 16 * 0x4000 + 16 * 0x2000, 0xFF);
        const std::uint8_t h3[] = {0x4E, 0x45, 0x53, 0x1A, 0x10, 0x10, 0x40, 0x00};
        std::copy(std::begin(h3), std::end(h3), mm3.begin());
        const std::size_t hk3 = 16 + 0x18 * 0x2000 + (0x9009 - 0x8000);
        const std::uint8_t p3[] = {0x20, 0x52, 0xC7, 0x20, 0x21, 0xFF, 0x20, 0x31};
        const std::uint8_t s3[] = {0xA0, 0x00, 0x20, 0x9D, 0xC5, 0x20, 0x3B};
        std::copy(std::begin(p3), std::end(p3), mm3.begin() + hk3);
        std::copy(std::begin(s3), std::end(s3), mm3.begin() + hk3 + 27);
        check(rr::applyMegaMan3StageStartupPatch(mm3));
        // Verify BCC +15 jumps cleanly to Rush Marine ($AB) & Rush Jet ($AD) unlock.
        check(mm3[hk3 + 15] == 0xC9 && mm3[hk3 + 16] == 0x08 &&
              mm3[hk3 + 17] == 0x90 && mm3[hk3 + 18] == 0x0F);
        check(mm3[hk3 + 33] == 0x60);
        check(mm3[hk3 + 34] == 0xA9 && mm3[hk3 + 35] == 0x9C &&
              mm3[hk3 + 36] == 0x85 && mm3[hk3 + 37] == 0xAB &&
              mm3[hk3 + 38] == 0x85 && mm3[hk3 + 39] == 0xAD &&
              mm3[hk3 + 40] == 0x60);
        check(!rr::applyMegaMan3StageStartupPatch(mm3));
    }
    {
        std::vector<std::uint8_t> mm4(16 + 32 * 0x4000, 0xFF);
        const std::uint8_t h4[] = {0x4E, 0x45, 0x53, 0x1A, 0x20, 0x00, 0x40, 0x00};
        std::copy(std::begin(h4), std::end(h4), mm4.begin());
        const std::size_t hk4 = 16 + 0x39 * 0x2000;
        const std::uint8_t p4[] = {0x4C, 0x0C, 0x80, 0x4C, 0x7C, 0x8C, 0x4C, 0xAD};
        const std::uint8_t s4[] = {0x04, 0x85, 0x2A, 0x20, 0x95, 0x84, 0xA2, 0x78};
        std::copy(std::begin(p4), std::end(p4), mm4.begin() + hk4);
        std::copy(std::begin(s4), std::end(s4), mm4.begin() + hk4 + 28);
        const std::size_t np4 = 16 + 0x3E * 0x2000 + (0xC555 - 0xC000);
        mm4[np4] = 0x20; mm4[np4 + 1] = 0x06; mm4[np4 + 2] = 0x80;
        check(rr::applyMegaMan4StageStartupPatch(mm4));
        check(mm4[hk4 + 35] == 0x60 && mm4[np4] == 0xEA);
        check(!rr::applyMegaMan4StageStartupPatch(mm4));
    }
    {
        std::vector<std::uint8_t> mm5(16 + 16 * 0x4000 + 32 * 0x2000, 0x00);
        const std::uint8_t h5[] = {0x4E, 0x45, 0x53, 0x1A, 0x10, 0x20, 0x40, 0x00};
        std::copy(std::begin(h5), std::end(h5), mm5.begin());
        const std::size_t hk5 = 16 + 0x1E * 0x2000 + (0xDE20 - 0xC000);
        mm5[hk5] = 0x20; mm5[hk5 + 1] = 0x00; mm5[hk5 + 2] = 0x80;
        check(rr::applyMegaMan5StageStartupPatch(mm5));
        check(mm5[hk5] == 0x20 && mm5[hk5 + 1] == 0x5F && mm5[hk5 + 2] == 0xDC);
        check(!rr::applyMegaMan5StageStartupPatch(mm5));
    }
    {
        std::vector<std::uint8_t> mm6(16 + 32 * 0x4000, 0x00);
        const std::uint8_t h6[] = {0x4E, 0x45, 0x53, 0x1A, 0x20, 0x00, 0x40, 0x00};
        std::copy(std::begin(h6), std::end(h6), mm6.begin());
        const std::size_t in6 = 16 + 0x3E * 0x2000 + (0xCCE7 - 0xC000);
        mm6[in6] = 0x20; mm6[in6 + 1] = 0x28; mm6[in6 + 2] = 0xCB;
        const std::size_t hk6 = 16 + 0x3E * 0x2000 + (0xCD46 - 0xC000);
        mm6[hk6] = 0x20; mm6[hk6 + 1] = 0x5E; mm6[hk6 + 2] = 0xF0;
        const std::size_t j6 = 16 + 0x38 * 0x2000 + (0x932A - 0x8000);
        const std::size_t p6 = 16 + 0x38 * 0x2000 + (0x933A - 0x8000);
        const std::uint8_t origJet[] = {0xAD, 0x95, 0x06, 0x29, 0x01};
        const std::uint8_t origPow[] = {0xAD, 0x94, 0x06, 0x29, 0x01};
        std::copy(std::begin(origJet), std::end(origJet), mm6.begin() + j6);
        std::copy(std::begin(origPow), std::end(origPow), mm6.begin() + p6);
        check(rr::applyMegaMan6StageStartupPatch(mm6));
        check(mm6[in6] == 0x4C && mm6[in6 + 1] == 0x24 && mm6[in6 + 2] == 0xCD);
        check(mm6[hk6] == 0x20 && mm6[hk6 + 1] == 0xE0 && mm6[hk6 + 2] == 0xEF);
        check(mm6[j6 + 4] == 0x09 && mm6[p6 + 4] == 0x09);
        check(!rr::applyMegaMan6StageStartupPatch(mm6));
    }

    // Clear detector tests for Mega Man 1-6.
    {
        rr::MegaMan1ClearDetector d1;
        d1.reset(0); // Cut Man (0x20)
        check(!d1.observe(0, 0x20)); // not armed while already set
        check(!d1.observe(0, 0x00)); // arms
        check(!d1.observe(0, 0x20)); // sample 1
        check(d1.observe(0, 0x20));  // sample 2 -> clear
        d1.reset(6); // Wily 1
        check(!d1.observe(0, 0x7F)); // wrong stage
        check(!d1.observe(6, 0x7F)); // arms
        check(!d1.observe(7, 0x7F)); // sample 1
        check(d1.observe(7, 0x7F));  // sample 2 -> clear
    }
    {
        rr::MegaMan2ClearDetector d2;
        d2.reset(2); // Wood Man (bit 2 = 0x04)
        check(!d2.observe(2, 0x00)); // arms
        check(!d2.observe(2, 0x04));
        check(d2.observe(2, 0x04));
        d2.reset(8); // Wily 1
        check(!d2.observe(0, 0xFF)); // pre-patch stage 0 must not trigger
        check(!d2.observe(8, 0xFF)); // arms
        check(!d2.observe(9, 0xFF));
        check(d2.observe(9, 0xFF));
    }
    {
        rr::MegaMan3ClearDetector d3;
        d3.reset(8);
        check(!d3.observe(0, 1, 0)); // not armed
        check(!d3.observe(8, 0, 0)); // arms
        check(!d3.observe(8, 1, 0));
        check(d3.observe(8, 1, 0));
        d3.reset(0);
        check(!d3.observe(0, 0, 0)); // arms
        check(!d3.observe(0, 0, 0x80));
        check(d3.observe(0, 0, 0x80));
    }
    {
        rr::MegaMan4ClearDetector d4;
        d4.reset(3);
        check(!d4.observe(3, 0x08)); // not armed
        check(!d4.observe(3, 0x00)); // arms
        check(!d4.observe(3, 0x08));
        check(d4.observe(3, 0x08));
    }
    {
        rr::MegaMan5ClearDetector d5;
        d5.reset(12);
        check(!d5.observe(12, 0x10)); // not armed
        check(!d5.observe(12, 0x00)); // arms
        check(!d5.observe(12, 0x23));
        check(d5.observe(12, 0x23));
    }
    {
        rr::MegaMan6ClearDetector d6;
        d6.reset(5);
        check(!d6.observe(5, 1)); // not armed
        check(!d6.observe(5, 0)); // arms
        check(!d6.observe(5, 1));
        check(d6.observe(5, 1));
    }

    // Shared seed validation supports up to 20 starting hearts (matching HeartsWidget::kMaxHearts).
    {
        rr::SharedSeedPackage pkg;
        pkg.seed = "twenty-hearts";
        pkg.goal = 10;
        pkg.startingLives = 20;
        pkg.rampStyle = rr::RampStyle::Steady;
        pkg.games.push_back({24592, "e7d818e128593109b5c480497a050facc0744f1b", 100});
        std::string err;
        const auto code = rr::encodeShareCode(pkg, err);
        check(code.has_value());
        const auto decoded = rr::decodeShareCode(*code, err);
        check(decoded.has_value());
        check(decoded->startingLives == 20);
        pkg.startingLives = 21;
        check(!rr::encodeShareCode(pkg, err).has_value());
        pkg.startingLives = 0;
        check(!rr::encodeShareCode(pkg, err).has_value());
    }

    // Run history TSV serialization, cap, career stats, and clipboard formatting.
    {
        check(rr::formatDurationMs(0) == "00:00");
        check(rr::formatDurationMs(65432) == "01:05");
        check(rr::formatDurationMs(3661000) == "01:01:01");

        rr::RunHistoryEntry win1;
        win1.timestampUtc = "2026-11-22T10:00:00Z";
        win1.seed = "alpha\tseed";
        win1.softcore = false;
        win1.outcome = rr::RunOutcome::Won;
        win1.goal = 2;
        win1.levelsCleared = 2;
        win1.startingLives = 3;
        win1.heartsRemaining = 2;
        win1.totalDurationMs = 120000;
        win1.splits.push_back(rr::StageSplitRecord{1, "mm1", "Mega Man", "NES", "Cut Man", 40000, rr::StageOutcome::Cleared});
        win1.splits.push_back(rr::StageSplitRecord{2, "mm2", "Mega Man 2", "NES", "Air Man", 30000, rr::StageOutcome::LifeLost});
        win1.splits.push_back(rr::StageSplitRecord{3, "mm1", "Mega Man", "NES", "Elec Man", 50000, rr::StageOutcome::Cleared});

        rr::RunHistoryEntry loss;
        loss.timestampUtc = "2026-11-22T11:00:00Z";
        loss.seed = "beta";
        loss.softcore = false;
        loss.outcome = rr::RunOutcome::OutOfHearts;
        loss.goal = 5;
        loss.levelsCleared = 1;
        loss.startingLives = 1;
        loss.heartsRemaining = 0;
        loss.totalDurationMs = 45000;
        loss.splits.push_back(rr::StageSplitRecord{1, "mm1", "Mega Man", "NES", "Ice Man", 20000, rr::StageOutcome::Cleared});
        loss.splits.push_back(rr::StageSplitRecord{2, "mm2", "Mega Man 2", "NES", "Quick Man", 25000, rr::StageOutcome::LifeLost});

        rr::RunHistoryEntry win2 = win1;
        win2.timestampUtc = "2026-11-22T12:00:00Z";
        win2.seed = "gamma";
        win2.totalDurationMs = 95000;

        // Stored chronological or newest-first; computeCareerStats inspects entries in order.
        const std::vector<rr::RunHistoryEntry> entries{win1, loss, win2};
        const std::string tsv = rr::serializeRunHistory(entries);
        const auto parsed = rr::parseRunHistory(tsv);
        check(parsed.size() == 3);
        check(parsed[0].seed == "alpha\tseed" && parsed[0].outcome == rr::RunOutcome::Won);
        check(parsed[0].splits.size() == 3 && parsed[0].splits[0].durationMs == 40000);
        check(parsed[1].outcome == rr::RunOutcome::OutOfHearts && parsed[1].splits.size() == 2);
        check(parsed[2].seed == "gamma" && parsed[2].outcome == rr::RunOutcome::Won);

        const rr::CareerStatsSummary stats = rr::computeCareerStats(parsed);
        check(stats.totalRuns == 3);
        check(stats.classicWins == 2);
        check(stats.classicRuns == 3);
        check(stats.bestWinStreak == 1);
        check(stats.fastestWinMs == 95000);
        check(stats.totalStagesCleared == 5);
        check(stats.totalLifeLosses == 3);
        check(stats.perGame.size() == 2);
        check(stats.perGame[0].gameId == "mm1" && stats.perGame[0].clears == 5 && stats.perGame[0].fastestClearMs == 20000);
        check(stats.perGame[1].gameId == "mm2" && stats.perGame[1].lifeLosses == 3);

        const std::string summary = rr::formatRunSummaryText(win1);
        check(summary.find("Retro Roulette") != std::string::npos);
        check(summary.find("Cut Man") != std::string::npos);
        check(summary.find("CLEARED") != std::string::npos);

        // Verify 200-entry cap on serialization.
        std::vector<rr::RunHistoryEntry> many(250, win2);
        const auto capped = rr::parseRunHistory(rr::serializeRunHistory(many));
        check(capped.size() == 200);
    }

    // Invincibility password, default hard-game preset, and HOLD/UNHOLD command generation.
    {
        check(rr::isValidInvincibilityPassword("1337"));
        check(!rr::isValidInvincibilityPassword(""));
        check(!rr::isValidInvincibilityPassword("1338"));
        check(!rr::isValidInvincibilityPassword("1337 "));

        const auto hardDefaults = rr::defaultHardInvincibilityTitles();
        const std::set<std::string> hardSet(hardDefaults.begin(), hardDefaults.end());
        check(hardSet.count("Zelda II: The Adventure of Link") == 1);
        check(hardSet.count("Ninja Gaiden") == 1);
        check(hardSet.count("Mega Man") == 1);
        check(hardSet.count("Mega Man 2") == 1);
        check(hardSet.count("Mega Man 3") == 1);
        check(hardSet.count("Mega Man 4") == 1);
        check(hardSet.count("Mega Man 5") == 1);
        check(hardSet.count("Mega Man 6") == 1);
        check(hardSet.count("The Adventures of Bayou Billy") == 0);
        check(hardSet.count("Kirby’s Adventure") == 0);
        check(hardSet.count("Super Mario Bros.") == 0);

        const auto mm2Cmds = rr::invincibilityHoldCommandsForStage("Mega Man 2");
        check(mm2Cmds.size() == 2);
        check(mm2Cmds[0] == "HOLD 06C0 1C");
        check(mm2Cmds[1] == "HOLD 004B 10");

        const auto zeldaDefaultCmds = rr::invincibilityHoldCommandsForStage("Zelda II: The Adventure of Link");
        check(zeldaDefaultCmds.size() == 2);
        check(zeldaDefaultCmds[0] == "HOLD 0774 FF");
        check(zeldaDefaultCmds[1] == "HOLD 0773 FF");

        const auto zeldaStageCmds = rr::invincibilityHoldCommandsForStage("Zelda II: The Adventure of Link", 0x9F);
        check(zeldaStageCmds.size() == 2);
        check(zeldaStageCmds[0] == "HOLD 0774 9F");
        check(zeldaStageCmds[1] == "HOLD 0773 9F");

        const auto ngCheats = rr::invincibilityCheatsForStage("Ninja Gaiden");
        check(ngCheats.size() == 1);
        check(ngCheats[0].formatHoldCommand() == "HOLD 0065 10");
        check(ngCheats[0].formatUnholdCommand() == "UNHOLD 0065");

        check(rr::invincibilityHoldCommandsForStage("Tetris").empty());
        // SNES & Genesis invincibility specs, and the Game Boy ones after them.
        // Both halves are counted: a bare total only says the right number of
        // entries exist, not that a Game Boy title did not replace an NES one.
        // The address-based consoles keep their own count, which is what the
        // launcher's HOLD path is written against.
        {
            int addressBased = 0;
            int gameboy = 0;
            for (const auto& spec : rr::supportedInvincibilitySpecs()) {
                if (spec.isGameBoy()) ++gameboy;
                else ++addressBased;
            }
            check(gameboy == 5);
            check(addressBased == 16);
            check(rr::supportedInvincibilitySpecs().size() == static_cast<std::size_t>(addressBased + gameboy));
        }
        // The codes travel to the engine as text, one per line, and the titles
        // without codes must produce nothing at all.
        {
            const auto codes = rr::gameGenieCodeList("Wario Land II");
            check(codes.find("00D-FDB-E69") != std::string::npos);
            check(codes.find("C3E-09B-E61") != std::string::npos);
            check(codes.find("C08-B48-C49") != std::string::npos);
            check(rr::gameGenieCodeList("Super Mario Land 2: 6 Golden Coins").find("18C-4CE-6EA")
                  != std::string::npos);
            check(rr::gameGenieCodeList("Bubble Bobble Part 2").find("00B-4CE-19E")
                  != std::string::npos);
            // No code was supplied for the original Bubble Bobble, so it must
            // stay out of the table rather than borrow Part 2's code.
            check(rr::gameGenieCodeList("Bubble Bobble").empty());
            check(rr::findInvincibilitySpec("Bubble Bobble") == nullptr);
            // A Game Boy spec carries no address pairs: the launcher's NES/SNES
            // hold path must not be asked to format one.
            const auto* wl2 = rr::findInvincibilitySpec("Wario Land II");
            check(wl2 != nullptr && wl2->gameGenieCodes.size() == 3);
            check(wl2->cheats.empty());
            check(rr::invincibilityHoldCommandsForStage("Wario Land II").empty());
        }
        const auto* smwSpec = rr::findInvincibilitySpec("Super Mario World");
        check(smwSpec != nullptr && smwSpec->console == "SNES");
        check(rr::invincibilityHoldCommandsForStage("Super Mario World").size() == 1);
        check(rr::invincibilityHoldCommandsForStage("Super Mario World")[0] == "HOLD 1497 02");
        const auto* mm7Spec = rr::findInvincibilitySpec("Mega Man 7");
        check(mm7Spec != nullptr && mm7Spec->console == "SNES");
        check(rr::invincibilityHoldCommandsForStage("Mega Man 7")[0] == "HOLD 0C2E 1C");
        const auto* scivSpec = rr::findInvincibilitySpec("Super Castlevania IV");
        check(scivSpec != nullptr && scivSpec->console == "SNES");
        check(rr::invincibilityHoldCommandsForStage("Super Castlevania IV")[0] == "HOLD 13F4 10");
        const auto* s3Spec = rr::findInvincibilitySpec("Sonic the Hedgehog 3");
        check(s3Spec != nullptr && s3Spec->console == "Genesis");
        check(rr::invincibilityHoldCommandsForStage("Sonic the Hedgehog 3")[0] == "HOLD B034 02");
        const auto* s3kSpec = rr::findInvincibilitySpec("Sonic 3 & Knuckles");
        check(s3kSpec != nullptr && s3kSpec->console == "Genesis");
        check(rr::invincibilityHoldCommandsForStage("Sonic 3 & Knuckles")[0] == "HOLD B034 02");

        for (const auto& rom : rr::supportedRoms()) {
            if (!rr::findInvincibilitySpec(rom.gameTitle)) {
                check(!rr::invincibilityUnsupportedReason(rom).empty());
            }
        }
    }

    // Rewind 20-second default, depth math, and L2 controller bindings.
    {
        check(rr::kDefaultRewindSeconds == 20);
        check(rr::kRewindCaptureIntervalFrames == 15);
        check(rr::rewindDepthForSeconds(rr::kDefaultRewindSeconds) == 80);
        check(rr::rewindDepthForSeconds(0) == 4);
        check(rr::rewindDepthForSeconds(60) == 240);
        check(rr::rewindDepthForSeconds(999) == 240);
        check(std::string(rr::kDefaultNesRewindPadBinding) == "lefttrigger+");
        check(std::string(rr::kDefaultSnesRewindPadBinding) == "L2");
        check(rr::isValidNesRewindPadBinding(rr::kDefaultNesRewindPadBinding));
        check(rr::isValidSnesRewindPadBinding(rr::kDefaultSnesRewindPadBinding));
        check(!rr::isValidNesRewindPadBinding("invalid_btn"));
        check(!rr::isValidSnesRewindPadBinding("invalid_btn"));
    }

    // QoL helpers: next-stage banner formatting and accidental quit confirmation predicate.
    {
        check(rr::formatNextStageBanner("Mega Man 2", "Bubble Man · Defeat Bubble Man", false, false) ==
              "NEXT UP: Mega Man 2 · Bubble Man · Defeat Bubble Man");
        check(rr::formatNextStageBanner("Contra", "", false, false) == "NEXT UP: Contra");
        check(rr::formatNextStageBanner("Mega Man 2", "Bubble Man", true, false) ==
              "NEXT UP: ??? · Blind Seed");
        check(rr::formatNextStageBanner("Mega Man 2", "Bubble Man", false, true) ==
              "FINAL CLEAR · Clear this stage to win the run!");
        check(rr::formatNextStageBanner("Mega Man 2", "Bubble Man", true, true) ==
              "FINAL CLEAR · Clear this stage to win the run!");
        check(rr::formatNextStageBanner("", "", false, false).empty());

        check(!rr::shouldConfirmQuitRun(true, 5, 120000, 5));
        check(!rr::shouldConfirmQuitRun(false, 0, 0, 0));
        check(!rr::shouldConfirmQuitRun(false, 0, 7999, 0));
        check(rr::shouldConfirmQuitRun(false, 0, 8000, 0));
        check(rr::shouldConfirmQuitRun(false, 1, 1000, 1));
        check(rr::shouldConfirmQuitRun(false, 0, 1000, 1));
    }

    // Sega Genesis Sonic catalog (CRC32 matching), stage pools, and clear detectors.
    {
        // Standard IEEE CRC-32 check vector: "123456789" -> 0xCBF43926.
        const std::uint8_t checkVec[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
        check(rr::computeCrc32(checkVec, sizeof(checkVec)) == 0xCBF43926u);

        const auto* s1 = rr::findSupportedRom(2621440, "", 0xE01F6ED5u);
        const auto* kis2 = rr::findSupportedRom(3407872, "", 0x2AC1E7C6u);
        const auto* s3kWorld = rr::findSupportedRom(4194304, "", 0x63522553u);
        const auto* s3 = rr::findSupportedRom(2097152, "", 0x9BC192CEu);
        check(s1 && s1->gameTitle == "Sonic the Hedgehog" && s1->console == "Genesis");
        check(kis2 && kis2->gameTitle == "Knuckles in Sonic 2" && kis2->console == "Genesis");
        check(s3kWorld && s3kWorld->gameTitle == "Sonic 3 & Knuckles" && s3kWorld->console == "Genesis");
        check(s3 && s3->gameTitle == "Sonic the Hedgehog 3" && s3->console == "Genesis");
        // Redundant/derived Sonic entries must not appear in the catalog.
        check(rr::findSupportedRom(524288, "", 0xF9394E97u) == nullptr);
        check(rr::findSupportedRom(1048576, "", 0x7B905383u) == nullptr);
        check(rr::findSupportedRom(4194304, "", 0x0C06AA82u) == nullptr);
        check(rr::findSupportedRom(2097152, "", 0x0658F691u) == nullptr);
        check(rr::findSupportedRom(524288, "", 0x12345678u) == nullptr);
        check(rr::findSupportedRom(2621441, "", 0xE01F6ED5u) == nullptr);
        check(rr::findSupportedRom(2621440, "", 0) == nullptr);

        check(rr::isSonicTitle("Sonic the Hedgehog") && rr::sonicStageCount("Sonic the Hedgehog") == 19);
        check(rr::isSonicTitle("Sonic the Hedgehog 2") && rr::sonicStageCount("Sonic the Hedgehog 2") == 20);
        check(rr::isSonicTitle("Knuckles in Sonic 2") && rr::sonicStageCount("Knuckles in Sonic 2") == 20);
        check(rr::isSonicTitle("Sonic the Hedgehog 3") && rr::sonicStageCount("Sonic the Hedgehog 3") == 12);
        check(rr::isSonicTitle("Sonic & Knuckles") && rr::sonicStageCount("Sonic & Knuckles") == 13);
        check(rr::isSonicTitle("Sonic 3 & Knuckles") && rr::sonicStageCount("Sonic 3 & Knuckles") == 25);
        check(!rr::isSonicTitle("Pac-Man") && rr::sonicStageCount("Pac-Man") == 0);
        check(rr::sonicStageFor("Sonic the Hedgehog", 17)->zoneAct == 0x0103u); // Scrap Brain Act 3
        check(rr::sonicStageFor("Sonic the Hedgehog 2", 2)->zoneAct == 0x0D00u); // Chemical Plant Act 1
        check(rr::sonicStageFor("Knuckles in Sonic 2", 2)->zoneAct == 0x0D00u); // Chemical Plant Act 1
        check(rr::sonicStageFor("Sonic 3 & Knuckles", 24)->zoneAct == 0x0C00u); // Doomsday Zone

        const std::vector<rr::Game> sonicGames{
            {"s1", "Sonic the Hedgehog", "Genesis", 2, "", "", ""},
            {"s2", "Sonic the Hedgehog 2", "Genesis", 3, "", "", ""},
            {"kis2", "Knuckles in Sonic 2", "Genesis", 3, "", "", ""},
            {"s3", "Sonic the Hedgehog 3", "Genesis", 3, "", "", ""},
            {"sk", "Sonic & Knuckles", "Genesis", 4, "", "", ""},
            {"s3k", "Sonic 3 & Knuckles", "Genesis", 4, "", "", ""},
        };
        const auto sonicRun = rr::makeRun(sonicGames, {0, 1, 2, 3, 4, 5}, 40, "sonic-genesis-seed");
        check(sonicRun.size() == 40);
        for (const auto& st : sonicRun) {
            const int count = rr::sonicStageCount(sonicGames[st.gameIndex].title);
            check(st.gameLevel >= 0 && st.gameLevel < count);
            check(rr::sonicStageFor(sonicGames[st.gameIndex].title, st.gameLevel) != nullptr);
        }

        // Sonic 1: normal act advance + Giant Ring Special Stage + Final Zone Ending + death immunity.
        {
            rr::SonicClearDetector det;
            det.reset(0x0000u, false, false, true); // GHZ Act 1
            check(!det.observe(0x04u, 0x00u, 0x01u)); // Title screen ignored
            check(!det.observe(0x0Cu, 0x00u, 0x00u)); // Arms in GHZ1
            check(!det.observe(0x04u, 0x00u, 0x01u)); // Returning to title does not trigger
            check(!det.observe(0x0Cu, 0x00u, 0x00u)); // Re-armed in GHZ1
            check(!det.observe(0x0Cu, 0x00u, 0x01u)); // 1st clear sample
            check(det.observe(0x0Cu, 0x00u, 0x01u));  // 2nd clear sample -> GHZ2
            check(!det.observe(0x0Cu, 0x00u, 0x01u)); // One-shot

            det.reset(0x0001u, false, false, true); // GHZ Act 2 -> Giant Ring Special Stage
            check(!det.observe(0x8Cu, 0x00u, 0x01u)); // Bit-7 masked Level arms detector
            check(!det.observe(0x10u, 0x00u, 0x02u)); // 1st sample in Special Stage with Act 3 queued
            check(det.observe(0x10u, 0x00u, 0x02u));

            det.reset(0x0502u, true, false, true); // Final Zone -> Ending
            check(!det.observe(0x0Cu, 0x05u, 0x02u));
            check(!det.observe(0x14u, 0x05u, 0x02u)); // Continue screen does not clear
            check(!det.observe(0x0Cu, 0x05u, 0x02u));
            check(!det.observe(0x18u, 0x05u, 0x02u)); // Ending 1st sample
            check(det.observe(0x18u, 0x05u, 0x02u));  // Ending 2nd sample

            // Sonic 1 GotThroughAct (Obj3A at $FFFFD5C0) clears non-final acts
            // as soon as the title card enters before the ~10 s bonus tally.
            det.reset(0x0000u, false, false, true); // GHZ Act 1
            check(det.isSonic1());
            check(!det.observe(0x0Cu, 0x00u, 0x00u, false)); // Arms in GHZ1
            check(!det.observe(0x0Cu, 0x00u, 0x00u, true));  // 1st GotThroughAct sample
            check(det.observe(0x0Cu, 0x00u, 0x00u, true));   // 2nd GotThroughAct sample -> GHZ1 cleared
            check(!det.observe(0x0Cu, 0x00u, 0x00u, true));  // One-shot

            // Final Zone must NOT trigger early on sonic1ActClearActive.
            det.reset(0x0502u, true, false, true);
            check(!det.observe(0x0Cu, 0x05u, 0x02u, true));
            check(!det.observe(0x0Cu, 0x05u, 0x02u, true));
            check(!det.observe(0x0Cu, 0x05u, 0x02u, true));
            check(!det.observe(0x18u, 0x05u, 0x02u, false));
            check(det.observe(0x18u, 0x05u, 0x02u, false));
        }

        // Sonic 2: Star Post Special Stage must NOT clear; Act advance & Death Egg Ending clear.
        {
            rr::SonicClearDetector det;
            det.reset(0x0D00u, false, false, false); // Chemical Plant Act 1
            check(!det.observe(0x0Cu, 0x0Du, 0x00u));
            check(!det.observe(0x10u, 0x0Du, 0x01u)); // Special Stage ignored even if zone/act differs
            check(!det.observe(0x10u, 0x0Du, 0x01u));
            check(!det.observe(0x0Cu, 0x0Du, 0x00u)); // Returned to CPZ1
            check(!det.observe(0x0Cu, 0x0Du, 0x01u)); // CPZ2 sample 1
            check(det.observe(0x0Cu, 0x0Du, 0x01u));  // CPZ2 sample 2

            det.reset(0x0E00u, true, false, false); // Death Egg Zone -> Ending (0x20)
            check(!det.observe(0x0Cu, 0x0Eu, 0x00u));
            check(!det.observe(0x20u, 0x0Eu, 0x00u));
            check(det.observe(0x20u, 0x0Eu, 0x00u));
        }

        // Sonic 3 & Knuckles: Bonus Stages (0x13..0x15), Special Stage (0x34), and Boss Slots (0x1600/0x1700).
        {
            rr::SonicClearDetector det;
            det.reset(0x0901u, false, true, false, 0x1600u); // Lava Reef Act 2 -> Boss 0x1600 -> HPZ 0x1601
            check(!det.observe(0x0Cu, 0x09u, 0x01u));
            check(!det.observe(0x0Cu, 0x13u, 0x00u)); // Gumball bonus stage ignored
            check(!det.observe(0x0Cu, 0x14u, 0x00u)); // Glowing Spheres bonus stage ignored
            check(!det.observe(0x0Cu, 0x15u, 0x00u)); // Slot Machine bonus stage ignored
            check(!det.observe(0x34u, 0x09u, 0x01u)); // Blue Spheres special stage ignored
            check(!det.observe(0x0Cu, 0x09u, 0x01u)); // Back in LRZ2
            check(!det.observe(0x0Cu, 0x16u, 0x00u)); // LRZ Boss 0x1600 continuation must NOT clear
            check(!det.observe(0x0Cu, 0x16u, 0x00u));
            check(!det.observe(0x0Cu, 0x16u, 0x01u)); // Hidden Palace 0x1601 sample 1
            check(det.observe(0x0Cu, 0x16u, 0x01u));  // Hidden Palace 0x1601 sample 2

            // DEZ2 (0x0B01) -> Boss 0x1700 -> Doomsday 0x0C00 (or Credits 0x1C).
            det.reset(0x0B01u, true, true, false, 0x1700u);
            check(!det.observe(0x0Cu, 0x0Bu, 0x01u));
            check(!det.observe(0x0Cu, 0x17u, 0x00u)); // DEZ Boss continuation must NOT clear
            check(!det.observe(0x0Cu, 0x17u, 0x00u));
            check(!det.observe(0x0Cu, 0x0Cu, 0x00u)); // Doomsday 0x0C00 sample 1
            check(det.observe(0x0Cu, 0x0Cu, 0x00u));  // Doomsday 0x0C00 sample 2

            det.reset(0x0B01u, true, true, false, 0x1700u);
            check(!det.observe(0x0Cu, 0x0Bu, 0x01u));
            check(!det.observe(0x0Cu, 0x17u, 0x00u));
            check(!det.observe(0x1Cu, 0x17u, 0x00u)); // Credits ending sample 1
            check(det.observe(0x1Cu, 0x17u, 0x00u));  // Credits ending sample 2
        }

        // Verify the local Genesis dumps, when present, match the catalog directly
        // without derived duplicates. `roms/` is local-only (see roms/README.md),
        // so a public checkout skips this block rather than failing.
        {
            auto readFile = [](const char* path) -> std::vector<std::uint8_t> {
                std::ifstream in(path, std::ios::binary);
                if (!in) return {};
                return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in),
                                                std::istreambuf_iterator<char>());
            };

            struct RepoRomExpectation {
                const char* path;
                const char* title;
                std::uint32_t crc32;
            };
            const RepoRomExpectation expected[] = {
                {"roms/genesis/catalog/Sonic and Knuckles + Sonic The Hedgehog (W).md", "Sonic the Hedgehog", 0xE01F6ED5u},
                {"roms/genesis/catalog/Sonic and Knuckles + Sonic The Hedgehog 2 (W).md", "Knuckles in Sonic 2", 0x2AC1E7C6u},
                {"roms/genesis/catalog/Sonic The Hedgehog 3 (U).md", "Sonic the Hedgehog 3", 0x9BC192CEu},
                {"roms/genesis/catalog/Sonic and Knuckles + Sonic The Hedgehog 3 (W).md", "Sonic 3 & Knuckles", 0x63522553u},
            };
            for (const auto& item : expected) {
                const auto bytes = readFile(item.path);
                if (!bytes.empty()) {
                    const std::uint32_t crc = rr::computeCrc32(bytes.data(), bytes.size());
                    check(crc == item.crc32);
                    const auto* match = rr::findSupportedRom(bytes.size(), "", crc);
                    check(match && match->gameTitle == item.title);
                }
            }
        }

        // Super Bomberman 1-5 (SNES): catalog lookup, stage tables, and deterministic sampling.
        {
            struct SbExpectation {
                const char* title;
                std::size_t fileSize;
                const char* sha1;
                std::uint32_t crc32;
                int expectedCount;
                std::uint8_t firstId;
                std::uint8_t lastId;
            };
            const SbExpectation expected[] = {
                {"Super Bomberman", 524288, "5b99127cb3c60c5ebce11d9b91bd09914ebc53f2", 0x63A8E2C6u, 48, 0x00, 0x2F},
                {"Super Bomberman 2", 1048576, "14e4d0b3d00fd04f996eea86daa485a35e501853", 0x9C1F11E4u, 40, 0x10, 0x57},
                {"Super Bomberman 3", 1572864, "cf2d907848a4619b4aea0ef61526a4c44a82f905", 0x9ECB0FE6u, 60, 0x0B, 0x46},
                {"Super Bomberman 4", 2097152, "ff580e5a990b1eb4026fdc3669ec6f4a750b6309", 0x3BBAEB19u, 38, 0x00, 0x25},
                {"Super Bomberman 5", 2097152, "e2dd2f062d3b41f7550fdbc5f7e2b7d0c8ac684c", 0x06B1F0F5u, 100, 0x0D, 0x70},
            };
            std::vector<rr::Game> sbGames;
            for (const auto& item : expected) {
                check(rr::isSuperBombermanTitle(item.title));
                check(rr::superBombermanStageCount(item.title) == item.expectedCount);
                const auto* first = rr::superBombermanStageFor(item.title, 0);
                const auto* last = rr::superBombermanStageFor(item.title, item.expectedCount - 1);
                check(first && first->stageId == item.firstId);
                check(last && last->stageId == item.lastId);
                check(rr::superBombermanStageFor(item.title, -1) == nullptr);
                check(rr::superBombermanStageFor(item.title, item.expectedCount) == nullptr);
                const auto* rom = rr::findSupportedRom(item.fileSize, item.sha1, item.crc32);
                check(rom && rom->gameTitle == item.title && rom->console == "SNES");
                sbGames.push_back({item.title, item.title, "SNES", 3, "", "", ""});
            }
            check(!rr::isSuperBombermanTitle("Super Mario World"));
            const auto sbRun = rr::makeRun(sbGames, {0, 1, 2, 3, 4}, 25, "sb-seed");
            check(sbRun.size() == 25);
            for (const auto& st : sbRun) {
                const auto& title = sbGames[st.gameIndex].title;
                check(st.gameLevel >= 0 && st.gameLevel < rr::superBombermanStageCount(title));
                check(rr::superBombermanStageFor(title, st.gameLevel) != nullptr);
            }
#ifdef RR_SUPPORT_DIR
            const std::string buildSnes = readSource("scripts/build_snes.py");
            check(buildSnes.find("def patch_framework_apu_f1_drain(") != std::string::npos);
            check(buildSnes.find("patch_framework_apu_f1_drain(temporary)") != std::string::npos);
            check(buildSnes.find("g_snes->ram[0x8003] & 0x40u") != std::string::npos);
            check(buildSnes.find("RR_SB3_ALL_SUBSTAGES") != std::string::npos);
            check(buildSnes.find("g_snes->ram[0x6253] == 0x01u") != std::string::npos);
            check(buildSnes.find("g_snes->ram[0x102F]") != std::string::npos);
            check(buildSnes.find("s_rr_sb5.saw_title") != std::string::npos);

            const std::string mainCpp = readSource("src/main.cpp");
            check(mainCpp.find("superBomberman3/allSubstages") != std::string::npos);
            check(mainCpp.find("RR_SB3_ALL_SUBSTAGES") != std::string::npos);
            check(mainCpp.find("openGameOptionsDialog") != std::string::npos);
            check(mainCpp.find("openGameOptionsDialog(gameId)") != std::string::npos);
            check(mainCpp.find("GAME OPTIONS") != std::string::npos);

            // Six-fix regression checks: Ninja Gaiden detector + UNHOLD, SNES rewind
            // lockup fix, 1337 gating for rewind & savestates across NES/SNES/Genesis,
            // global 70% default volume, and Bayou Billy removed from catalog.
            check(buildSnes.find("def patch_framework_rewind_and_savestates(") != std::string::npos);
            check(buildSnes.find("uint32 prev_pad = OverlayNavInputs();") != std::string::npos);
            check(buildSnes.find("RR_SAVESTATES_UNLOCKED") != std::string::npos);
            const std::string buildGenesis = readSource("scripts/build_genesis.py");
            check(buildGenesis.find("RR_SAVESTATES_UNLOCKED") != std::string::npos);
            check(buildGenesis.find("RR_REWIND_UNLOCKED") != std::string::npos);
            check(buildGenesis.find("pad_overlay_anchor_shortcuts") != std::string::npos);
            check(mainCpp.find("420 UNHOLD 006D") != std::string::npos);
            check(mainCpp.find("NinjaGaidenClearDetector") != std::string::npos);
            check(mainCpp.find("audio/globalVolume") != std::string::npos);
            check(mainCpp.find("RR_SAVESTATES_UNLOCKED") != std::string::npos);
            check(mainCpp.find("savestatesUnlocked_") != std::string::npos);
            check(mainCpp.find("REWIND HISTORY (NES & SNES)") == std::string::npos);

            // Dr. Mario pill fall speed option & 3 new SNES titles regression checks.
            check(mainCpp.find("drMario/pillSpeed") != std::string::npos);
            check(mainCpp.find("0 HOLD 030B") != std::string::npos);
            check(mainCpp.find("RR_ARKANOID_TARGET_STAGE") != std::string::npos);
            check(mainCpp.find("RR_BAM_TARGET_STAGE") != std::string::npos);
            check(mainCpp.find("RR_C3_TARGET_STAGE") != std::string::npos);
            check(buildSnes.find("def patch_framework_new_snes_host(") != std::string::npos);
            check(buildSnes.find("[rr_ark] level_complete") != std::string::npos);
            check(buildSnes.find("[rr_bam] level_complete") != std::string::npos);
            check(buildSnes.find("[rr_c3] level_complete") != std::string::npos);

            // Unified audio controller regression checks (NES, SNES, Genesis, UI & persistence).
            check(buildSnes.find("def patch_framework_audio_controller(") != std::string::npos);
            check(buildSnes.find("rr_audio_process_s16") != std::string::npos);
            check(buildSnes.find("rr_audio_poll_file();") != std::string::npos);
            check(buildGenesis.find("def patch_engine_audio_c(") != std::string::npos);
            check(buildGenesis.find("def patch_engine_cmd_server_c(") != std::string::npos);
            check(buildGenesis.find("audio_poll_rr_controls();") != std::string::npos);
            check(mainCpp.find("patchRunnerAudioController") != std::string::npos);
            check(mainCpp.find("audio/autoNormalize") != std::string::npos);
            check(mainCpp.find("audio/masterMuted") != std::string::npos);
            check(mainCpp.find("audio/gameVolume/") != std::string::npos);
            check(mainCpp.find("RR_AUDIO_CONTROL_FILE") != std::string::npos);
            check(mainCpp.find("RR_AUDIO_MASTER") != std::string::npos);
            check(mainCpp.find("RR_AUDIO_GAME") != std::string::npos);
            check(mainCpp.find("RR_AUDIO_NORMALIZE") != std::string::npos);
            check(mainCpp.find("RR_AUDIO_MUTE") != std::string::npos);
            check(mainCpp.find("audio-v2") != std::string::npos);

            /* Game Boy routing. These four assertions exist because a Game Boy
             * cartridge once reached the NES recompiler, and the launcher told
             * the player it was an unsupported mapper: `buildNative` consulted
             * `console` for SNES and Genesis and then fell through to NES for
             * everything else. Each string below is the dispatch that stops it. */
            check(mainCpp.find("if (game->console == \"GB\") {") != std::string::npos);
            check(mainCpp.find("void buildNativeGameBoy(") != std::string::npos);
            check(mainCpp.find("Game Boy native build directory: %1") != std::string::npos);
            check(mainCpp.find("scripts/build_gb.py") != std::string::npos);
            /* The picker must offer .gb, or a Game Boy ROM is invisible before
             * any of the above can run. */
            check(mainCpp.find("*.gb *.gbc") != std::string::npos);
            /* And a GB stage must not wait for a debug socket the engine does
             * not open. */
            check(mainCpp.find("game.console != \"SNES\" && game.console != \"GB\"") != std::string::npos);

            // Raster mid-frame CGRAM + V=0 HDMAEN baseline & JB warp regression checks.
            check(buildSnes.find("def patch_framework_raster_cgram_and_hdma(") != std::string::npos);
            check(buildSnes.find("patch_framework_raster_cgram_and_hdma(temporary)") != std::string::npos);
            check(buildSnes.find("0x00E2BDu") != std::string::npos);

            // Session-only rewind lock, SNES/Genesis live invincibility, AOT-safe stage hooks,
            // and MM7 cutscene skips.
            check(mainCpp.find("rewindUnlocked_") != std::string::npos);
            check(mainCpp.find("configuredRewindEnabled") == std::string::npos);
            check(mainCpp.find("RR_INVINCIBILITY_CONTROL_FILE") != std::string::npos);
            check(mainCpp.find("RR_INVINCIBILITY_HOLDS") != std::string::npos);
            check(buildSnes.find("SnesRewindUnlocked") != std::string::npos);
            check(buildSnes.find("RR_REWIND_UNLOCKED") != std::string::npos);
            check(buildSnes.find("def patch_framework_invincibility(") != std::string::npos);
            check(buildSnes.find("rr_invinc_tick();") != std::string::npos);
            // rr-spc-lost-72: the SPC crash detector must stay wired in. The
            // whole point is that a driver which loses the program counter is
            // named at the instruction that did it, so the ring must be
            // recorded every executed opcode and the report must fire on the PC
            // landing outside driver memory once the IPL is unmapped.
            check(buildSnes.find("rr_spc_lost_note(apu);") != std::string::npos);
            check(buildSnes.find("s_rr_spc_lost_driver_seen") != std::string::npos);
            // -73 triggers on a run of NOPs, not on an address range: the
            // address gate in -72 let $FFA0..$FFBF through as "driver memory"
            // and so reported only after all 32 ring entries were NOPs.
            check(buildSnes.find("if (s_rr_spc_lost_in_slide || s_rr_spc_lost_nops < 8u) return;") != std::string::npos);
            check(buildSnes.find("\"[spc_lost] #%u nop_run=%u pc=$%04X from=$%04X") != std::string::npos);
            check(buildSnes.find("_FRAMEWORK_PATCH_REVISION = \"rr-spc-lost-76\"") != std::string::npos);
            // -76 replaces -75's deferral, which the run proved inert. -75 held
            // a dispatch whose "slot held no code" and re-ran it, expecting the
            // table to fill in. It never did: report #1 landed on the same pc
            // 384 clocks later, exactly 64 holds x 6 clocks, with all 64
            // printing identical values. A table being written changes; this one
            // did not.
            //
            // "Half-written table" was a misreading. Slot $100D holds $C4EC --
            // bytes $C4,$EC -- a well-formed pointer into empty RAM. -75 tested
            // the byte AT the target, which is zero at $ECC4, and called that an
            // unwritten slot.
            //
            // The index is what is wrong: entries 0..9 of the table sit in
            // $0B18-$0DA2, and entry 52 is $C4EC, far outside that cluster.
            check(buildSnes.find("s_rr_spc_lost_dispatch_deferrals") == std::string::npos);
            check(buildSnes.find("table not loaded yet, holding the dispatch") == std::string::npos);
            // The replacement must not write to the SPC either -- a probe that
            // only observes cannot change the run it is diagnosing.
            check(buildSnes.find("const Spc *spc = apu->spc;") != std::string::npos);
            // -76 samples the dispatch AT THE JUMP. The [spc_lost] state line
            // prints after the NOP slide, and the slide overwrites $44/$54
            // ($44 is $8B at the jump, $4F eight NOPs later), so it must not be
            // read as the jump's inputs -- hence the relabel and the ring.
            check(buildSnes.find("RrSpcDispatch") != std::string::npos);
            check(buildSnes.find("s_rr_spc_lost_dispatch_n++") != std::string::npos);
            check(buildSnes.find("[spc_lost] dispatches: %u recorded") != std::string::npos);
            check(buildSnes.find("[spc_lost] dispatch delta:") != std::string::npos);
            check(buildSnes.find("state(after slide)") != std::string::npos);
            // The old label invited exactly the mistake -75 made: reading a
            // post-slide sample as if it described the dispatch.
            check(buildSnes.find("[spc_lost] state dp44=") == std::string::npos);
            // -74 must not key on the losing opcode. The report fires on a run
            // of NOPs, so spc->op is never the jump; the first -74 build printed
            // the state line and no jump line at all because of exactly that.
            check(buildSnes.find("no indirect jump in the last") != std::string::npos);
            // The intent is narrower than it used to be spelled. -74's bug was
            // that the REPORT keyed on the losing opcode, which is a NOP by
            // definition. -76's recorder legitimately gates on the dispatch
            // opcodes, so banning the literal everywhere banned the fix along
            // with the bug. Assert the property instead: the report's own
            // report call must not sit inside an opcode test.
            check(buildSnes.find("if (rr_spc_lost_is_dispatch(spc->op)) {") != std::string::npos);
            check(buildSnes.find("static int rr_spc_lost_is_dispatch") != std::string::npos);
            // -74: the losing indirect jump must report what it consumed, not
            // just the code that ran. DKC3's $ECC4 target sits inside the
            // driver-code address range but holds only zeros, so the report
            // keys on the byte AT the target, not on the address.
            check(buildSnes.find("[spc_lost] jump: JMP [$%04X+X] at $%04X x=$%02X slot=$%04X") != std::string::npos);
            check(buildSnes.find("(ZEROED - no code here)") != std::string::npos);
            check(buildSnes.find("[spc_lost] state(after slide) dp44=$%02X dp54=$%02X") != std::string::npos);
            // The $AA message must name its source: an SPC driver echoes $AA
            // from its own loop (DKC3 does, from $0538), and claiming the IPL
            // ROM re-ran sent one investigation chasing a reset that never was.
            check(buildSnes.find("const int ipl = apu->spc->pc >= 0xffc0u;") != std::string::npos);
            check(buildSnes.find("driver's own upload loop echoed it, not the IPL ROM") != std::string::npos);
            // ── Per-title patch scopes (all consoles) ────────────────────
            // One console-wide revision used to retire every build of that
            // console, so fixing Donkey Kong Country 3 cost a recompile of all
            // twenty-five SNES titles. The helpers now publish a per-title
            // fingerprint and the launcher keys build flavours to it.
            check(buildSnes.find("--describe") != std::string::npos);
            check(buildSnes.find("patch_scope") != std::string::npos);
            check(buildSnes.find("patch_fingerprint") != std::string::npos);
            check(buildSnes.find("_snes_registry") != std::string::npos);
            check(buildGenesis.find("--describe") != std::string::npos);
            check(buildGenesis.find("patch_fingerprint") != std::string::npos);
            check(buildGenesis.find("_genesis_registry") != std::string::npos);
            // The launcher must ask for that description, not the revision.
            check(mainCpp.find("--describe") != std::string::npos);
            check(mainCpp.find("patchFingerprintFor") != std::string::npos);
            check(mainCpp.find("patchRebuildReasons") != std::string::npos);
            check(mainCpp.find("buildPatchIdentities") != std::string::npos);
            // And it must not keep the console-wide revision as a gate, or the
            // per-title fingerprint would be undone by the version check.
            check(mainCpp.find("if (game.console == \"SNES\" || game.console == \"Genesis\" || game.console == \"GB\") return true;") != std::string::npos);
            check(buildGenesis.find("rr_genesis_invinc_tick()") != std::string::npos);
            const std::string rewindPatch = readSource("src/runner_rewind_patch.cpp");
            check(rewindPatch.find("RR_REWIND_UNLOCKED") != std::string::npos);
            check(rewindPatch.find("rr_rewind_unlocked()") != std::string::npos);
#endif
        }

        // Per-title NES runner scopes: the same promise as the Python side.
        {
            // Every step is named and has an identity, and each one reaches
            // some title.
            const auto& scopes = rr::runnerPatchScopes();
            check(!scopes.empty());
            std::set<std::string> names;
            for (const auto& scope : scopes) {
                check(!scope.name.empty());
                check(!scope.label.empty());
                check(!scope.revision.empty());
                check(names.insert(std::string(scope.name)).second);
            }

            // A player-scoped step reaches its own title and no other.
            const auto kirby = rr::runnerPatchStepsFor("Kirby’s Adventure");
            const auto pacman = rr::runnerPatchStepsFor("Pac-Man");
            auto reaches = [](const std::vector<const rr::RunnerPatchScope*>& steps,
                              std::string_view name) {
                for (const auto* step : steps)
                    if (step->name == name) return true;
                return false;
            };
            check(reaches(kirby, "player_kirby"));
            check(!reaches(kirby, "player_pacman"));
            check(reaches(pacman, "player_pacman"));
            check(!reaches(pacman, "player_kirby"));
            // Core steps reach both.
            check(reaches(kirby, "audio_controller"));
            check(reaches(pacman, "audio_controller"));

            // Two titles with identical step sets still key different build
            // directories, because the title is part of the fingerprint.
            check(rr::runnerPatchFingerprint("Kirby’s Adventure", 28) !=
                  rr::runnerPatchFingerprint("Pac-Man", 28));
            // The whole-console lever still moves everything.
            check(rr::runnerPatchFingerprint("Kirby’s Adventure", 28) !=
                  rr::runnerPatchFingerprint("Kirby’s Adventure", 29));
            // And the fingerprint is stable for the same inputs.
            check(rr::runnerPatchFingerprint("Kirby’s Adventure", 28) ==
                  rr::runnerPatchFingerprint("Kirby’s Adventure", 28));

            // A rebuilt-but-unchanged title has no reason to report, and a
            // changed player step is named rather than the whole console.
            const auto recorded = rr::runnerPatchIdentities("Kirby’s Adventure", 28);
            check(rr::runnerPatchChangedSteps("Kirby’s Adventure", 28, recorded).empty());
            // Dropping the player step from the record is what an older build
            // looks like; exactly that step must be named.
            std::vector<std::string> missingOne;
            for (const auto& entry : recorded)
                if (entry.rfind("player_kirby=", 0) != 0) missingOne.push_back(entry);
            const auto changed = rr::runnerPatchChangedSteps("Kirby’s Adventure", 28, missingOne);
            check(changed.size() == 1 && changed.front() == "player_kirby");
            // An empty record is "no information", not "nothing changed".
            check(rr::runnerPatchChangedSteps("Kirby’s Adventure", 28, {}).empty());
        }

        // Arkanoid: Doh It Again, Bust-A-Move, and Contra III: The Alien Wars (SNES).
        {
            struct NewSnesExpectation {
                const char* title;
                std::size_t fileSize;
                const char* sha1;
                std::uint32_t crc32;
                int maxLevel;
            };
            const NewSnesExpectation expected[] = {
                {"Arkanoid: Doh It Again", 524288, "6b08e8fa5c17aa3b435bf611aae7db0abb0a878e", 0xB50503A0u, rr::kArkanoidStageCount - 1},
                {"Bust-A-Move", 524288, "43b8da73ee83c82b3a70092503f26c73e2333eee", 0x3266FD23u, rr::kBustAMoveStageCount - 1},
                {"Contra III: The Alien Wars", 1048576, "265886e3f665adf2507e7b2f08b6b2ed9d0018b2", 0x84DA7CFEu, rr::kContra3StageCount - 1},
            };
            std::vector<rr::Game> newSnesGames;
            for (const auto& item : expected) {
                const auto* rom = rr::findSupportedRom(item.fileSize, item.sha1, item.crc32);
                check(rom && rom->gameTitle == item.title && rom->console == "SNES");
                newSnesGames.push_back({item.title, item.title, "SNES", 3, "", "", ""});
            }
            const auto run = rr::makeRun(newSnesGames, {0, 1, 2}, 15, "new-snes-seed");
            check(run.size() == 15);
            for (const auto& st : run) {
                check(st.gameLevel >= 0 && st.gameLevel <= expected[st.gameIndex].maxLevel);
            }
            check(std::string(rr::contra3StageName(0)).find("Neo City") != std::string::npos);
            check(std::string(rr::contra3StageName(5)).find("Alien Fortress") != std::string::npos);
        }

        // Donkey Kong Country 2/3, Mega Man 7, and Mega Man X/X2/X3 (SNES).
        {
            struct HostedSnesExpectation {
                const char* title;
                std::size_t fileSize;
                const char* sha1;
                std::uint32_t crc32;
                int stageCount;
                std::uint8_t firstId;
                std::uint8_t lastId;
            };
            const HostedSnesExpectation expected[] = {
                {"Donkey Kong Country 2: Diddy’s Kong Quest", 4194304, "69d0f91bfd05837b44023e33a6699aa28fca19cb", 0x4E2D90F4u, 46, 0x03, 0x6B},
                {"Donkey Kong Country 3: Dixie Kong’s Double Trouble!", 4194304, "d737e90d91dba8620fd5c2985eb6ff2cda7f23f9", 0x448EEC19u, 48, 0x25, 0x24},
                {"Mega Man 7", 2097152, "6e7c9c9dd397f771303ee4aec29d106b9f86c832", 0x2D947536u, 14, 0x00, 0x0D},
                {"Mega Man X", 1572864, "c65216760ba99178100a10d98457cf11496c2097", 0xDED53C64u, 13, 0x00, 0x0C},
                {"Mega Man X2", 1572864, "637079014421563283cded6aeaa0604597b2e33c", 0x947B0355u, 13, 0x00, 0x0C},
                {"Mega Man X3", 2097152, "b226f7ec59283b05c1e276e2f433893f45027cac", 0xFA0FE671u, 15, 0x00, 0x0E},
                {"The Jungle Book", 2097152, "f9dbb76fb1a62d47f8de4e7db46bfbcb1a038ca5", 0x3511EFB3u, 11, 0x00, 0x0A},
                {"The Lion King", 3145728, "e5319132495fd34d03f141962d9d6e3d76fe7b02", 0xC8FBFAA8u, 10, 0x00, 0x09},
                {"Kirby Super Star", 4194304, "cca1e67fa230bf4f60154f5ea55d06568229dc5d", 0x89D0F7DCu, 31, 0x01, 0x5E},
                {"Kirby’s Dream Course", 1048576, "e1f29ad02981ec84156b2dc8fb95b2182dc8cd82", 0xDF8153D9u, 128, 0x00, 0x7F},
                {"Super Castlevania IV", 1048576, "684c1dfaff8e5999422c24d48054d96bb12da2f4", 0xB64FFB12u, 12, 0x00, 0x42},
                {"Super Ghouls ’N Ghosts", 1048576, "f12280b13eea88ca03d700b75cf3c13a0e13f3bc", 0x6AABA901u, 8, 0x00, 0x09},
                {"Super Mario All-Stars", 2097152, "c05817c5b7df2fbfe631563e0b37237156a8f6b6", 0x925637C7u, 173, 0x00, 0xAC},
            };
            std::vector<rr::Game> hostedSnesGames;
            for (const auto& item : expected) {
                const auto* rom = rr::findSupportedRom(item.fileSize, item.sha1, item.crc32);
                check(rom && rom->gameTitle == item.title && rom->console == "SNES");
                check(rr::isSnesHostedStageTitle(item.title));
                check(rr::snesStageCount(item.title) == item.stageCount);
                const auto* firstSpec = rr::snesStageFor(item.title, 0);
                const auto* lastSpec = rr::snesStageFor(item.title, item.stageCount - 1);
                check(firstSpec && firstSpec->stageId == item.firstId);
                check(lastSpec && lastSpec->stageId == item.lastId);
                check(rr::snesStageFor(item.title, -1) == nullptr);
                check(rr::snesStageFor(item.title, item.stageCount) == nullptr);
                hostedSnesGames.push_back({item.title, item.title, "SNES", 3, "", "", ""});
            }
            const auto run = rr::makeRun(hostedSnesGames, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}, 65, "snes-hosted-seed");
            check(run.size() == 65);
            for (const auto& st : run) {
                check(st.gameLevel >= 0 && st.gameLevel < expected[st.gameIndex].stageCount);
            }
            check(std::string(rr::snesStageFor("Mega Man X2", 1)->name) == "Morph Moth");
            check(std::string(rr::snesStageFor("Mega Man X2", 2)->name) == "Wire Sponge");
            check(std::string(rr::snesStageFor("Mega Man X2", 8)->name) == "Wheel Gator");
        }

        // Ninja Gaiden (NES): RAM-based stage-clear detector tests.
        {
            rr::NinjaGaidenClearDetector ng;
            ng.reset(3); // Act 2-2 (stage index 3)
            // Title/intro/cutscene: HP == 0 must not arm.
            check(!ng.observe(3, 0, 0x00));
            check(!ng.isArmed());
            // Active gameplay with clear bit already high must not arm.
            check(!ng.observe(3, 0x10, 0x80));
            check(!ng.isArmed());
            // Active gameplay on stage 3 arms.
            check(!ng.observe(3, 0x10, 0x00));
            check(ng.isArmed());
            // Still in stage 3, no clear signal.
            check(!ng.observe(3, 0x08, 0x00));
            // Single-sample advance does not trigger yet; regressing disarms.
            check(!ng.observe(4, 0x10, 0x00));
            check(!ng.observe(0, 0x00, 0x00)); // Game Over -> stage 0 disarms
            check(!ng.isArmed());
            check(!ng.observe(4, 0x10, 0x00)); // Disarmed -> stage 4 ignored

            // Re-arm and confirm stage advance across two consecutive polls.
            check(!ng.observe(3, 0x10, 0x00));
            check(ng.isArmed());
            check(!ng.observe(4, 0x10, 0x00));
            check(ng.observe(4, 0x10, 0x00));

            // Boss / stage-exit flag ($00BE bit 7) triggers immediately when armed.
            ng.reset(5); // Act 3-2 (stage index 5)
            check(!ng.observe(5, 0x10, 0x00));
            check(ng.isArmed());
            check(ng.observe(5, 0x0A, 0x80));
        }
    }
}
