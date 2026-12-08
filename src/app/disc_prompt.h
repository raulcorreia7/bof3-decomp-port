#pragma once

#include "app/options.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace bof3
{
using DiscCheck = std::function<std::string(const std::filesystem::path&)>;

std::optional<std::string> SerialInSystemCnf(std::string_view text);

std::string WrongDiscSentence(const std::optional<std::string>& found, std::string_view supported,
                              std::string_view region, std::string_view reason);

std::filesystem::path ExecutableDir();

std::filesystem::path SettingsDir();

bool AskForDisc(std::string_view message, const DiscCheck& check,
                const std::filesystem::path& settings_file = {}, Settings* settings = nullptr);

void ShowFatal(std::string_view sentence);

}
