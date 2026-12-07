#include "disc/disc_source.h"

#include "sha1.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace bof3 {
namespace {
constexpr std::uint32_t kDataOffset = 24;

std::optional<std::filesystem::path> SingleCueIn(const std::filesystem::path& folder) {
    std::optional<std::filesystem::path> cue;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        if (entry.path().extension() != ".cue") {
            continue;
        }
        if (cue) {
            return std::nullopt;
        }
        cue = entry.path();
    }
    return cue;
}

std::unique_ptr<DiscSource> OpenCandidate(const std::filesystem::path& candidate,
                                          std::span<const LayoutFile> layout) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(candidate, ec) && candidate.extension() == ".cue") {
        return OpenCueImage(candidate);
    }
    if (!std::filesystem::is_directory(candidate, ec)) {
        return nullptr;
    }

    if (HoldsExtractedDisc(candidate)) {
        return OpenExtractedTree(candidate, layout);
    }
    const auto cue = SingleCueIn(candidate);
    return cue ? OpenCueImage(*cue) : nullptr;
}

}

std::optional<std::vector<std::uint8_t>> DiscSource::ReadFile(std::string_view path) {
    const auto file = Find(path);
    if (!file) {
        return std::nullopt;
    }

    std::vector<std::uint8_t> data(file->size);
    std::array<std::uint8_t, kRawSectorSize> raw{};
    for (std::uint32_t offset = 0; offset < file->size; offset += kSectorSize) {
        if (!ReadSector(file->lba + (offset / kSectorSize), raw.data())) {
            return std::nullopt;
        }
        const std::uint32_t count = std::min(kSectorSize, file->size - offset);
        std::copy_n(raw.data() + kDataOffset, count, data.data() + offset);
    }
    return data;
}

std::unique_ptr<DiscSource> LocateDisc(std::span<const std::filesystem::path> candidates,
                                       std::span<const LayoutFile> layout) {
    for (const std::filesystem::path& candidate : candidates) {
        if (candidate.empty()) {
            continue;
        }
        if (auto source = OpenCandidate(candidate, layout)) {
            return source;
        }
    }
    return nullptr;
}

std::string Sha1Hex(std::span<const std::uint8_t> data) {
    std::string hex;
    hex.reserve(2 * disc::kSha1Size);
    for (const std::uint8_t byte : disc::Sha1(data)) {
        hex += std::format("{:02x}", byte);
    }
    return hex;
}

std::optional<std::string> CheckIdentity(DiscSource& disc, const DiscIdentity& identity) {
    for (const IdentityFile& want : identity.files) {
        const auto data = disc.ReadFile(want.path);
        if (!data) {
            return std::format("{} is missing", want.path);
        }
        if (data->size() != want.size || Sha1Hex(*data) != want.sha1) {
            return std::format("{} is not the one on {} ({})", want.path, identity.serial,
                               identity.region);
        }
    }
    return std::nullopt;
}

}
