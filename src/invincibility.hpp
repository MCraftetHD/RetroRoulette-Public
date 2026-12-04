#pragma once

#include "rom_catalog.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace rr {

inline constexpr const char* kInvincibilityPassword = "1337";

inline bool isValidInvincibilityPassword(std::string_view input) noexcept {
    return input == kInvincibilityPassword;
}

struct InvincibilityHoldCheat {
    std::uint16_t address = 0;
    std::uint8_t value = 0;

    std::string formatHoldCommand() const {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "HOLD %04X %02X",
                      static_cast<unsigned>(address), static_cast<unsigned>(value));
        return std::string(buf);
    }

    std::string formatUnholdCommand() const {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "UNHOLD %04X", static_cast<unsigned>(address));
        return std::string(buf);
    }
};

struct InvincibilityGameSpec {
    std::string title;
    bool defaultHardEnabled = false;
    std::string summary;
    std::vector<InvincibilityHoldCheat> cheats;
    std::string console = "NES";
    /* Game Boy titles are written as Game Genie codes rather than addresses.
     *
     * The reason is not tidiness: a Game Boy code carries a *compare* byte, so
     * it only fires when the cartridge byte it expects is there. That is what
     * makes "invincible after being hit" (Bubble Bobble Part 2) expressible --
     * the code patches the one instruction that clears the i-frame counter, and
     * it refuses to fire anywhere else. Reproducing that from an address and a
     * value would mean knowing which instruction it was.
     *
     * These are handed to the engine, which decodes them with SameBoy's own
     * decoder, so a typo here is an engine-side rejection rather than a
     * misunderstanding of what the code means.
     *
     * ``= {}`` is not decoration: every spec written before this member existed
     * omits it, and without a default each one raises
     * -Wmissing-field-initializers. Fifteen warnings for a member they cannot
     * possibly use would train the reader to ignore the warning. */
    std::vector<std::string> gameGenieCodes = {};

    /* rr::Game::console is "GB" -- the same string every dispatch in main.cpp
     * compares against, so a spec that said "Game Boy" would silently never
     * match. */
    bool isGameBoy() const { return console == "GB"; }
};

inline const std::vector<InvincibilityGameSpec>& supportedInvincibilitySpecs() {
    static const std::vector<InvincibilityGameSpec> specs{
        {
            "Zelda II: The Adventure of Link",
            true,
            "Full HP & MP ($0774 / $0773)",
            {{0x0774, 0xFF}, {0x0773, 0xFF}},
            "NES",
        },
        {
            "Ninja Gaiden",
            true,
            "Full 16-bar HP ($0065)",
            {{0x0065, 0x10}},
            "NES",
        },
        {
            "Mega Man",
            true,
            "Full 28-bar HP ($006A)",
            {{0x006A, 0x1C}},
            "NES",
        },
        {
            "Mega Man 2",
            true,
            "Full 28-bar HP & i-frames ($06C0 / $004B)",
            {{0x06C0, 0x1C}, {0x004B, 0x10}},
            "NES",
        },
        {
            "Mega Man 3",
            true,
            "Full 28-bar HP ($00A2)",
            {{0x00A2, 0x9C}},
            "NES",
        },
        {
            "Mega Man 4",
            true,
            "Full 28-bar HP ($00B0)",
            {{0x00B0, 0x9C}},
            "NES",
        },
        {
            "Mega Man 5",
            true,
            "Full 28-bar HP ($00B0)",
            {{0x00B0, 0x9C}},
            "NES",
        },
        {
            "Mega Man 6",
            true,
            "Full 27-bar HP ($03E5)",
            {{0x03E5, 0x1B}},
            "NES",
        },
        {
            "Super Mario Bros.",
            false,
            "Damage invincibility frames ($079E)",
            {{0x079E, 0x20}},
            "NES",
        },
        {
            "Kirby’s Adventure",
            false,
            "Full 6-bar HP ($0597)",
            {{0x0597, 0x06}},
            "NES",
        },
        {
            "Contra",
            false,
            "Spawn invincibility ($00B0)",
            {{0x00B0, 0x80}},
            "NES",
        },
        {
            "Super Mario World",
            false,
            "Damage invincibility frames ($7E:1497)",
            {{0x1497, 0x02}},
            "SNES",
        },
        {
            "Mega Man 7",
            true,
            "Full 28-bar HP ($7E:0C2E)",
            {{0x0C2E, 0x1C}},
            "SNES",
        },
        {
            "Super Castlevania IV",
            true,
            "Full 16-bar HP ($7E:13F4)",
            {{0x13F4, 0x10}},
            "SNES",
        },
        {
            "Sonic the Hedgehog 3",
            false,
            "Invulnerability frames ($FFB034)",
            {{0xB034, 0x02}},
            "Genesis",
        },
        {
            "Sonic 3 & Knuckles",
            true,
            "Invulnerability frames ($FFB034)",
            {{0xB034, 0x02}},
            "Genesis",
        },
        /* ── Game Boy ──────────────────────────────────────────────────────
         * Codes rather than addresses: see InvincibilityGameSpec above.
         *
         * Each set is "and" -- every code in a group must hold for the effect,
         * because they patch different instructions of the same behaviour. They
         * were supplied from gamehacking.org by terpsfan101, Mezmorize and
         * others, and each line names its author where one is known. */
        {
            "Bubble Bobble Part 2",
            false,
            "Invincible after being hit (00B-4CE-19E)",
            {},
            "GB",
            {"00B-4CE-19E"},
        },
        {
            "Donkey Kong Land 2",
            false,
            "Invincibility (C31-17A-E61)",
            {},
            "GB",
            {"C31-17A-E61"},
        },
        {
            "Donkey Kong Land III",
            false,
            "Invulnerability (C31-8AA-E61)",
            {},
            "GB",
            {"C31-8AA-E61"},
        },
        {
            "Super Mario Land 2: 6 Golden Coins",
            false,
            "Complete invincibility (C9E-8ED-081, 49C-38E-B3E, 18C-4CE-6EA)",
            {},
            "GB",
            {"C9E-8ED-081", "49C-38E-B3E", "18C-4CE-6EA"},
        },
        {
            "Wario Land II",
            false,
            "Invincibility (00D-FDB-E69, C3E-09B-E61, C08-B48-C49)",
            {},
            "GB",
            {"00D-FDB-E69", "C3E-09B-E61", "C08-B48-C49"},
        },
    };
    return specs;
}

inline const InvincibilityGameSpec* findInvincibilitySpec(std::string_view title) {
    for (const auto& spec : supportedInvincibilitySpecs()) {
        if (spec.title == title) return &spec;
    }
    return nullptr;
}

/* The code list for one title, as the engine reads it: one code per line, with
 * a comment naming the title so a support log says what was active. Empty when
 * the title has no codes, which is every title that is not Game Boy. */
inline std::string gameGenieCodeList(std::string_view title) {
    const auto* spec = findInvincibilitySpec(title);
    if (!spec || spec->gameGenieCodes.empty()) return {};
    std::string text = "# " + spec->title + ": " + spec->summary + "\n";
    for (const auto& code : spec->gameGenieCodes) text += code + "\n";
    return text;
}

inline std::vector<std::string> defaultHardInvincibilityTitles() {
    std::vector<std::string> titles;
    for (const auto& spec : supportedInvincibilitySpecs()) {
        if (spec.defaultHardEnabled) titles.push_back(spec.title);
    }
    return titles;
}

inline std::string invincibilityUnsupportedReason(const SupportedRom& rom) {
    for (const auto& genre : rom.genres) {
        if (genre == "Puzzle") {
            return "Puzzle game (no player HP / invincibility)";
        }
    }
    if (rom.console == "SNES" || rom.console == "Genesis" ||
        rom.gameTitle == "Mike Tyson’s Punch-Out!!") {
        return "No verified runtime RAM invincibility code yet";
    }
    return "Arcade / score-based title (no invincibility code)";
}

inline std::vector<InvincibilityHoldCheat> invincibilityCheatsForStage(
    std::string_view title, int zelda2MpHp = -1) {
    const InvincibilityGameSpec* spec = findInvincibilitySpec(title);
    if (!spec) return {};
    std::vector<InvincibilityHoldCheat> result = spec->cheats;
    if (title == "Zelda II: The Adventure of Link" && zelda2MpHp >= 0 && zelda2MpHp <= 0xFF) {
        const auto clamped = static_cast<std::uint8_t>(zelda2MpHp);
        for (auto& cheat : result) {
            if (cheat.address == 0x0774 || cheat.address == 0x0773) {
                cheat.value = clamped;
            }
        }
    }
    return result;
}

inline std::vector<std::string> invincibilityHoldCommandsForStage(
    std::string_view title, int zelda2MpHp = -1) {
    std::vector<std::string> commands;
    for (const auto& cheat : invincibilityCheatsForStage(title, zelda2MpHp)) {
        commands.push_back(cheat.formatHoldCommand());
    }
    return commands;
}

} // namespace rr
