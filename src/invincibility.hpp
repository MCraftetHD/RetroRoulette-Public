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
    };
    return specs;
}

inline const InvincibilityGameSpec* findInvincibilitySpec(std::string_view title) {
    for (const auto& spec : supportedInvincibilitySpecs()) {
        if (spec.title == title) return &spec;
    }
    return nullptr;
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
