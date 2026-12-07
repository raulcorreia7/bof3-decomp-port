#include "core/log.h"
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

struct TreeFile {
    std::string path;
    std::uint32_t lba;
    std::uint32_t size;
};

bool IsXa(const TreeFile& file) {
    const std::string_view path = file.path;
    return path.ends_with(".STR") && file.size % kXaSectorSize == 0;
}

bool IsDiscContentPath(std::string_view path) {
    const std::size_t slashes = static_cast<std::size_t>(std::ranges::count(path, '/'));
    if (path.starts_with("BIN/") && slashes == 2) {
        return path.ends_with(".EMI") || path.ends_with(".STR") || path.ends_with(".XA");
    }
    if (path.starts_with("LOGO/") && slashes == 1) {
        return path.ends_with(".STR") || path.ends_with(".EXE");
    }
    return false;
}

std::pair<std::string_view, std::string_view> SplitDirAndName(std::string_view path) {
    const std::size_t slash = path.rfind('/');
    if (slash == std::string_view::npos) {
        return {{}, path};
    }
    return {path.substr(0, slash), path.substr(slash + 1)};
}

std::uint32_t FileSize(const std::filesystem::path& path) {
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(path, ec);
    return ec ? 0U : static_cast<std::uint32_t>(bytes);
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

std::vector<std::string> CollectSubfiles(
    const std::map<std::string, std::filesystem::path>& index) {
    std::vector<std::string> subfiles;
    for (const auto& [path, _] : index) {
        if (IsDiscContentPath(path)) {
            subfiles.push_back(path);
        }
    }
    if (subfiles.empty()) {
        for (const auto& [path, _] : index) {
            if (path.find('/') != std::string::npos) {
                subfiles.push_back(path);
            }
        }
    }
    std::ranges::sort(subfiles, [](const std::string& a, const std::string& b) {
        return SplitDirAndName(a) < SplitDirAndName(b);
    });
    return subfiles;
}

class ExtractedTree final : public DiscSource {
public:
    ExtractedTree(std::filesystem::path root, std::string_view boot_exe)
        : root_(std::move(root)),
          boot_exe_(disc::NormalizePath(boot_exe)),
          index_(IndexFiles(root_)) {
        std::uint32_t next_lba = 0;
        files_.reserve(index_.size());
        for (const auto& [path, disk_path] : index_) {
            const std::uint32_t size = FileSize(disk_path);
            TreeFile entry{.path = path, .lba = next_lba, .size = size};
            const std::uint32_t unit = IsXa(entry) ? kXaSectorSize : kSectorSize;
            const std::uint32_t sectors = std::max<std::uint32_t>(1U, (size + unit - 1U) / unit);
            files_.push_back(std::move(entry));
            next_lba += sectors;
        }
    }

    void BindSlotLbas(std::span<const std::uint32_t> slot_lbas) override {
        if (slot_lbas.empty()) {
            return;
        }
        if (slot_lbas.size() < 2) {
            Log::Warn("disc",
                      "extracted tree slot table has {} entry (need at least 2 for root files)",
                      slot_lbas.size());
            return;
        }
        const std::vector<std::string> subfiles = CollectSubfiles(index_);
        const std::size_t sub_slots = slot_lbas.size() - 2;
        const std::size_t sub_limit = std::min(subfiles.size(), sub_slots);
        if (subfiles.size() != sub_slots) {
            Log::Warn("disc",
                      "extracted tree has {} subfiles for {} slot LBAs; binding the first {}",
                      subfiles.size(), sub_slots, sub_limit);
        }
        std::vector<TreeFile> bound;
        bound.reserve(sub_limit + 2);
        for (std::size_t i = 0; i < sub_limit; ++i) {
            bound.push_back({.path = subfiles[i],
                             .lba = slot_lbas[i],
                             .size = FileSize(index_.at(subfiles[i]))});
        }
        BindRoot(bound, index_, "SYSTEM.CNF", slot_lbas[slot_lbas.size() - 2]);
        if (!boot_exe_.empty()) {
            BindRoot(bound, index_, boot_exe_, slot_lbas[slot_lbas.size() - 1]);
        }
        std::ranges::sort(bound, {}, &TreeFile::lba);
        files_ = std::move(bound);
    }

    std::optional<DiscFile> Find(std::string_view path) override {
        const std::string want = disc::NormalizePath(path);
        const auto file = std::ranges::find(files_, want, &TreeFile::path);
        if (file == files_.end()) {
            return std::nullopt;
        }
        const std::uint32_t size =
            IsXa(*file) ? file->size / kXaSectorSize * kSectorSize : file->size;
        return DiscFile{.lba = file->lba, .size = size};
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override {
        const auto next = std::ranges::upper_bound(files_, lba, {}, &TreeFile::lba);
        if (next == files_.begin()) {
            return false;
        }

        const TreeFile& file = *std::prev(next);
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
    static void BindRoot(std::vector<TreeFile>& bound,
                         const std::map<std::string, std::filesystem::path>& index,
                         std::string_view path, std::uint32_t lba) {
        const auto found = index.find(std::string(path));
        if (found == index.end()) {
            return;
        }
        bound.push_back({.path = std::string(path), .lba = lba, .size = FileSize(found->second)});
    }

    bool ReadPayload(const TreeFile& file, std::uint64_t offset, std::span<std::uint8_t> out) {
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
    std::string boot_exe_;
    std::map<std::string, std::filesystem::path> index_;
    std::vector<TreeFile> files_;
};

}

bool HoldsExtractedDisc(const std::filesystem::path& folder, std::string_view boot_exe) {
    const std::string want_exe = disc::NormalizePath(boot_exe);
    if (want_exe.empty()) {
        return false;
    }
    bool has_cnf = false;
    bool has_exe = false;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        const std::string name = disc::NormalizePath(entry.path().filename().string());
        has_cnf = has_cnf || name == "SYSTEM.CNF";
        has_exe = has_exe || name == want_exe;
    }
    return has_cnf && has_exe;
}

std::unique_ptr<DiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                              std::string_view boot_exe) {
    return std::make_unique<ExtractedTree>(root, boot_exe);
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
