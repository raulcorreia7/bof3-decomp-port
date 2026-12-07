#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bof3 {
inline constexpr std::uint32_t kRawSectorSize = 2352;
inline constexpr std::uint32_t kSectorSize = 2048;
inline constexpr std::uint32_t kXaSectorSize = 2336;

struct DiscFile {
    std::uint32_t lba;
    std::uint32_t size;
};

struct LayoutFile {
    const char* path;
    std::uint32_t lba;
    std::uint32_t size;
};

class DiscSource {
public:
    DiscSource() = default;
    DiscSource(const DiscSource&) = delete;
    DiscSource& operator=(const DiscSource&) = delete;
    virtual ~DiscSource() = default;

    virtual std::optional<DiscFile> Find(std::string_view path) = 0;

    virtual bool ReadSector(std::uint32_t lba, std::uint8_t* raw) = 0;

    [[nodiscard]] virtual std::filesystem::path Cue() const { return {}; }

    [[nodiscard]] virtual std::string Describe() const = 0;

    std::optional<std::vector<std::uint8_t>> ReadFile(std::string_view path);
};

std::unique_ptr<DiscSource> OpenCueImage(const std::filesystem::path& cue);

bool HoldsExtractedDisc(const std::filesystem::path& folder);

std::unique_ptr<DiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                              std::span<const LayoutFile> layout);

std::unique_ptr<DiscSource> LocateDisc(std::span<const std::filesystem::path> candidates,
                                       std::span<const LayoutFile> layout);

struct IdentityFile {
    const char* path;
    std::uint32_t size;
    const char* sha1;
};

struct DiscIdentity {
    const char* serial;
    const char* region;
    std::span<const IdentityFile> files;
};

std::string Sha1Hex(std::span<const std::uint8_t> data);

std::optional<std::string> CheckIdentity(DiscSource& disc, const DiscIdentity& identity);

void ComposeSector(std::uint32_t lba, std::span<const std::uint8_t> payload, std::uint8_t* raw);

}
