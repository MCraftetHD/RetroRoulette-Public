#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rr {
struct SupportedRom {
    std::string gameTitle;
    std::string revision;
    std::uint64_t fileSize;
    std::string sha1;
    int difficulty;
};

const std::vector<SupportedRom>& supportedRoms();
const SupportedRom* findSupportedRom(std::uint64_t fileSize, const std::string& sha1);
} // namespace rr
