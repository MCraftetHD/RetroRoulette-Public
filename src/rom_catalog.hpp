#pragma once

#include <cstddef>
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
    std::string publisher;
    std::string series;
    int releaseYear;
    std::vector<std::string> genres;
    std::string console = "NES";
    std::uint32_t crc32 = 0;
};

struct DerivedRomImage {
    const SupportedRom* catalog = nullptr;
    std::vector<std::uint8_t> bytes;
    std::uint32_t crc32 = 0;
};

const std::vector<SupportedRom>& supportedRoms();
const SupportedRom* findSupportedRom(std::uint64_t fileSize,
                                     const std::string& sha1,
                                     std::uint32_t crc32 = 0);
std::vector<DerivedRomImage> extractLockOnDerivedRoms(const std::uint8_t* data,
                                                      std::size_t size,
                                                      std::uint32_t crc32 = 0);
std::uint32_t crc32Update(std::uint32_t crc, const std::uint8_t* data, std::size_t size);
std::uint32_t computeCrc32(const std::uint8_t* data, std::size_t size);
} // namespace rr
