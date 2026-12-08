#pragma once

#include "psx/disc_source.h"

#include <cstddef>
#include <filesystem>
#include <memory>

namespace psx
{

[[nodiscard]] std::size_t CountModFiles(const std::filesystem::path& mods_dir);

[[nodiscard]] std::unique_ptr<DiscSource> WrapWithMods(std::unique_ptr<DiscSource> base,
                                                       const std::filesystem::path& mods_dir,
                                                       std::size_t* override_count = nullptr);

} // namespace psx
