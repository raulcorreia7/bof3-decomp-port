#include "disc/disc_source.h"

#include "disc_path.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace bof3 {
namespace {
constexpr std::uint32_t kLeadIn = 150;
constexpr std::uint32_t kFramesPerSecond = 75;
constexpr std::uint32_t kSecondsPerMinute = 60;
constexpr std::uint8_t kMode2 = 2;
constexpr std::uint8_t kSubmodeData = 0x08;

constexpr std::size_t kHeaderOffset = 12;
constexpr std::size_t kSubheaderOffset = 16;
constexpr std::size_t kDataOffset = 24;

constexpr std::array<std::uint8_t, kHeaderOffset> kSync = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                                           0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};

std::uint8_t Bcd(std::uint32_t value) {
    return static_cast<std::uint8_t>(((value / 10) << 4) | (value % 10));
}

bool IsXa(const LayoutFile& file) {
    const std::string_view path = file.path;
    return path.ends_with(".STR") && file.size % kXaSectorSize == 0;
}

std::map<std::string, std::filesystem::path> IndexFiles(const std::filesystem::path& root) {
    std::map<std::string, std::filesystem::path> index;
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
        if (entry.is_regular_file(ec)) {
            const std::string relative = entry.path().lexically_relative(root).generic_string();
            index.emplace(disc::NormalizePath(relative), entry.path());
        }
    }
    return index;
}

class ExtractedTree final : public DiscSource {
public:
    ExtractedTree(std::filesystem::path root, std::span<const LayoutFile> layout)
        : root_(std::move(root)), index_(IndexFiles(root_)), files_(layout.begin(), layout.end()) {
        std::ranges::sort(files_, {}, &LayoutFile::lba);
    }

    std::optional<DiscFile> Find(std::string_view path) override {
        const std::string want = disc::NormalizePath(path);
        const auto file = std::ranges::find(files_, want, &LayoutFile::path);
        if (file == files_.end()) {
            return std::nullopt;
        }
        const std::uint32_t size =
            IsXa(*file) ? file->size / kXaSectorSize * kSectorSize : file->size;
        return DiscFile{.lba = file->lba, .size = size};
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override {
        const auto next = std::ranges::upper_bound(files_, lba, {}, &LayoutFile::lba);
        if (next == files_.begin()) {
            return false;
        }

        const LayoutFile& file = *std::prev(next);
        const std::uint32_t unit = IsXa(file) ? kXaSectorSize : kSectorSize;
        const std::uint64_t offset = static_cast<std::uint64_t>(lba - file.lba) * unit;
        if (offset >= file.size) {
            return false;
        }

        std::array<std::uint8_t, kXaSectorSize> payload{};
        if (!ReadPayload(file, offset, std::span(payload).first(unit))) {
            return false;
        }
        ComposeSector(lba, std::span(payload).first(unit), raw);
        return true;
    }

    [[nodiscard]] std::string Describe() const override {
        return "extracted disc " + root_.string();
    }

private:
    bool ReadPayload(const LayoutFile& file, std::uint64_t offset, std::span<std::uint8_t> out) {
        const auto found = index_.find(file.path);
        if (found == index_.end()) {
            return false;
        }

        std::ifstream in(found->second, std::ios::binary);
        in.seekg(static_cast<std::streamoff>(offset));
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        return static_cast<bool>(in) || in.eof();
    }

    std::filesystem::path root_;
    std::map<std::string, std::filesystem::path> index_;
    std::vector<LayoutFile> files_;
};

}

bool HoldsExtractedDisc(const std::filesystem::path& folder) {
    bool has_cnf = false;
    bool has_exe = false;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        const std::string name = disc::NormalizePath(entry.path().filename().string());
        has_cnf = has_cnf || name == "SYSTEM.CNF";
        has_exe = has_exe || name == "SLUS_004.22";
    }
    return has_cnf && has_exe;
}

std::unique_ptr<DiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                              std::span<const LayoutFile> layout) {
    return std::make_unique<ExtractedTree>(root, layout);
}

void ComposeSector(std::uint32_t lba, std::span<const std::uint8_t> payload, std::uint8_t* raw) {
    std::memset(raw, 0, kRawSectorSize);
    std::memcpy(raw, kSync.data(), kSync.size());

    const std::uint32_t frames = lba + kLeadIn;
    raw[kHeaderOffset + 0] = Bcd(frames / (kSecondsPerMinute * kFramesPerSecond));
    raw[kHeaderOffset + 1] = Bcd(frames / kFramesPerSecond % kSecondsPerMinute);
    raw[kHeaderOffset + 2] = Bcd(frames % kFramesPerSecond);
    raw[kHeaderOffset + 3] = kMode2;

    if (payload.size() == kXaSectorSize) {
        std::memcpy(raw + kSubheaderOffset, payload.data(), kXaSectorSize);
        return;
    }

    const std::array<std::uint8_t, 8> subheader = {0, 0, kSubmodeData, 0, 0, 0, kSubmodeData, 0};
    std::memcpy(raw + kSubheaderOffset, subheader.data(), subheader.size());
    std::memcpy(raw + kDataOffset, payload.data(),
                std::min<std::size_t>(payload.size(), kSectorSize));
}

}
