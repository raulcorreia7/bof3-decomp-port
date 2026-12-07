#include "sdl_log.h"

#include "core/log.h"

#include <SDL3/SDL_log.h>

#include <cstddef>
#include <string_view>

namespace bof3 {
namespace {
constexpr std::string_view kPsyzMarkers = "DIWE";

Log::Level LevelOf(SDL_LogPriority priority) {
    switch (priority) {
        case SDL_LOG_PRIORITY_CRITICAL:
        case SDL_LOG_PRIORITY_ERROR:
            return Log::Level::Error;
        case SDL_LOG_PRIORITY_WARN:
            return Log::Level::Warn;
        case SDL_LOG_PRIORITY_INFO:
            return Log::Level::Info;
        default:
            return Log::Level::Debug;
    }
}

std::string_view CategoryOf(int category) {
    switch (category) {
        case SDL_LOG_CATEGORY_AUDIO:
            return "audio";
        case SDL_LOG_CATEGORY_VIDEO:
        case SDL_LOG_CATEGORY_RENDER:
        case SDL_LOG_CATEGORY_GPU:
            return "video";
        case SDL_LOG_CATEGORY_INPUT:
            return "input";
        case SDL_LOG_CATEGORY_APPLICATION:
            return "psyz";
        default:
            return "sdl";
    }
}

Log::Level PsyzLevel(std::string_view& message, Log::Level fallback) {
    constexpr std::size_t kTagSize = 3;
    if (message.size() <= kTagSize || message[0] != '[' || message[2] != ']' ||
        message[kTagSize] != '[') {
        return fallback;
    }
    const auto marker = kPsyzMarkers.find(message[1]);
    const auto end = message.find("] ", kTagSize);
    if (marker == std::string_view::npos || end == std::string_view::npos) {
        return fallback;
    }
    message.remove_prefix(end + 2);
    constexpr Log::Level kLevels[] = {Log::Level::Debug, Log::Level::Info, Log::Level::Warn,
                                      Log::Level::Error};
    return kLevels[marker];
}

void Forward([[maybe_unused]] void* user, int category, SDL_LogPriority priority,
             const char* message) {
    std::string_view text = message;
    Log::Level level = LevelOf(priority);
    if (category == SDL_LOG_CATEGORY_APPLICATION) {
        level = PsyzLevel(text, level);
    }
    Log::Write(level, CategoryOf(category), text);
}

}

void InstallSdlLog() {
    SDL_SetLogOutputFunction(Forward, nullptr);
}

}
