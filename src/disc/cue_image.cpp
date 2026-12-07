#include "disc/disc_source.h"

#include "disc_path.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace bof3 {
namespace {
constexpr std::uint32_t kVolumeDescriptorLba = 16;
constexpr std::uint32_t kDataOffset = 24;
constexpr std::uint32_t kRootRecordOffset = 156;

constexpr std::uint32_t kRecordLba = 2;
constexpr std::uint32_t kRecordSize = 10;
constexpr std::uint32_t kRecordNameLength = 32;
constexpr std::uint32_t kRecordName = 33;

struct FileCloser {
    void operator()(std::FILE* file) const { std::fclose(file); }
};

using File = std::unique_ptr<std::FILE, FileCloser>;
using RawSector = std::array<std::uint8_t, kRawSectorSize>;

DiscFile RecordExtent(const std::uint8_t* record) {
    return {.lba = disc::ReadLe32(record + kRecordLba),
            .size = disc::ReadLe32(record + kRecordSize)};
}

std::string RecordName(const std::uint8_t* record) {
    const auto* name = reinterpret_cast<const char*>(record + kRecordName);
    return disc::NormalizePath({name, record[kRecordNameLength]});
}

class CueImage final : public DiscSource {
public:
    CueImage(std::filesystem::path cue, File track)
        : cue_(std::move(cue)), track_(std::move(track)) {}

    std::optional<DiscFile> Find(std::string_view path) override {
        RawSector raw{};
        if (!ReadSector(kVolumeDescriptorLba, raw.data())) {
            return std::nullopt;
        }

        std::optional<DiscFile> at = RecordExtent(raw.data() + kDataOffset + kRootRecordOffset);
        std::string rest = disc::NormalizePath(path);
        while (at && !rest.empty()) {
            const std::size_t slash = rest.find('/');
            at = FindInDirectory(*at, rest.substr(0, slash));
            rest = slash == std::string::npos ? std::string{} : rest.substr(slash + 1);
        }
        return at;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override {
        const long offset = static_cast<long>(lba) * static_cast<long>(kRawSectorSize);
        return std::fseek(track_.get(), offset, SEEK_SET) == 0 &&
               std::fread(raw, 1, kRawSectorSize, track_.get()) == kRawSectorSize;
    }

    [[nodiscard]] std::filesystem::path Cue() const override { return cue_; }

    [[nodiscard]] std::string Describe() const override { return "disc image " + cue_.string(); }

private:
    std::optional<DiscFile> FindInDirectory(const DiscFile& directory, std::string_view name) {
        RawSector raw{};
        for (std::uint32_t offset = 0; offset < directory.size; offset += kSectorSize) {
            if (!ReadSector(directory.lba + (offset / kSectorSize), raw.data())) {
                return std::nullopt;
            }

            const std::uint8_t* records = raw.data() + kDataOffset;
            for (std::uint32_t pos = 0; pos < kSectorSize && records[pos] != 0;
                 pos += records[pos]) {
                if (RecordName(records + pos) == name) {
                    return RecordExtent(records + pos);
                }
            }
        }
        return std::nullopt;
    }

    std::filesystem::path cue_;
    File track_;
};

std::optional<std::filesystem::path> FirstTrackFile(const std::filesystem::path& cue) {
    std::ifstream in(cue);
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos || line.compare(start, 5, "FILE ") != 0) {
            continue;
        }

        const std::size_t open = line.find('"', start);
        const std::size_t close =
            open == std::string::npos ? std::string::npos : line.find('"', open + 1);
        if (close == std::string::npos) {
            return std::nullopt;
        }
        return cue.parent_path() / line.substr(open + 1, close - open - 1);
    }
    return std::nullopt;
}

}

std::unique_ptr<DiscSource> OpenCueImage(const std::filesystem::path& cue) {
    const auto bin = FirstTrackFile(cue);
    File track(bin ? std::fopen(bin->string().c_str(), "rb") : nullptr);
    if (!track) {
        return nullptr;
    }
    return std::make_unique<CueImage>(cue, std::move(track));
}

}
