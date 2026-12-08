#pragma once

#include "engine/game.h"
#include "engine/options.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace engine
{
using DiscCheck = std::function<std::string(const std::filesystem::path&)>;

std::optional<std::string> SerialInSystemCnf(std::string_view text);

std::string WrongDiscSentence(const std::optional<std::string>& found, const Game& game,
                              std::string_view reason);

std::filesystem::path ExecutableDir();

[[nodiscard]] bool IsPortableMode();

std::filesystem::path SettingsDir(std::string_view config_name);

bool AskForDisc(const Game& game, std::string_view message, const DiscCheck& check,
                const std::filesystem::path& settings_file = {}, Settings* settings = nullptr);

void ShowFatal(const Game& game, std::string_view sentence);

}
