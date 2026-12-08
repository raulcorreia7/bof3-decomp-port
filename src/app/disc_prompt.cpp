#include "app/disc_prompt.h"

#include "base/log.h"

#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace bof3
{
namespace
{
constexpr std::string_view kPortableMarker = "portable.txt";
constexpr std::string_view kSettingsFile = "bof3.toml";
constexpr std::string_view kTitle = "Breath of Fire III";
constexpr std::string_view kSerialShape = "AAAA_000.00";
constexpr std::size_t kSerialLetters = 4;
constexpr std::size_t kSerialMidDigits = 3;
constexpr std::size_t kSerialTailOffset = 9;
constexpr std::size_t kSerialTailDigits = 2;
constexpr std::uint32_t kPollIntervalMs = 16;
constexpr int kWindowWidth = 800;
constexpr int kWindowHeight = 320;
constexpr float kTextScale = 2.0F;
constexpr float kMargin = 12.0F;
constexpr float kLineHeight = 12.0F;
constexpr std::size_t kLineChars = 46;

constexpr SDL_Color kBgColor{16, 16, 32, SDL_ALPHA_OPAQUE};
constexpr SDL_Color kTextColor{255, 255, 255, SDL_ALPHA_OPAQUE};
constexpr SDL_Color kHintColor{255, 208, 96, SDL_ALPHA_OPAQUE};

bool MatchesShape(char shape, char c)
{
    const auto byte = static_cast<unsigned char>(c);
    if (shape == 'A')
    {
        return std::isupper(byte) != 0;
    }
    if (shape == '0')
    {
        return std::isdigit(byte) != 0;
    }
    return c == shape;
}

bool FitsSerial(std::string_view text, std::size_t at)
{
    if (at + kSerialShape.size() > text.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < kSerialShape.size(); ++i)
    {
        if (!MatchesShape(kSerialShape[i], text[at + i]))
        {
            return false;
        }
    }
    return true;
}

struct Pick
{
    std::mutex mutex;
    std::optional<std::filesystem::path> chosen;
    std::atomic<bool> open{false};
};

void SDLCALL OnPicked(void* userdata, const char* const* filelist, [[maybe_unused]] int filter)
{
    auto* pick = static_cast<Pick*>(userdata);
    if (filelist != nullptr && filelist[0] != nullptr && filelist[0][0] != '\0')
    {
        const std::scoped_lock lock(pick->mutex);
        pick->chosen = std::filesystem::path(filelist[0]);
    }
    pick->open.store(false);
}

bool WindowlessDriver()
{
    const char* driver = std::getenv("SDL_VIDEO_DRIVER");
    return driver != nullptr &&
           (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
}

std::vector<std::string> Wrap(std::string_view text)
{
    std::vector<std::string> lines;
    std::istringstream words{std::string(text)};
    std::string line;
    for (std::string word; words >> word;)
    {
        if (!line.empty() && line.size() + 1 + word.size() > kLineChars)
        {
            lines.push_back(line);
            line.clear();
        }
        line += (line.empty() ? "" : " ") + word;
    }
    if (!line.empty())
    {
        lines.push_back(line);
    }
    return lines;
}

void SetDrawColor(SDL_Renderer* renderer, SDL_Color color)
{
    SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
}

void Draw(SDL_Renderer* renderer, std::string_view message)
{
    SetDrawColor(renderer, kBgColor);
    SDL_RenderClear(renderer);
    SDL_SetRenderScale(renderer, kTextScale, kTextScale);
    float y = kMargin;
    SetDrawColor(renderer, kTextColor);
    for (const std::string_view line :
         {"Drop your Breath of Fire III disc here,", "or press Enter to browse.",
          "Press F to pick a folder of extracted files."})
    {
        SDL_RenderDebugText(renderer, kMargin, y, std::string(line).c_str());
        y += kLineHeight;
    }
    y += kLineHeight;
    SetDrawColor(renderer, kHintColor);
    for (const std::string& line : Wrap(message))
    {
        SDL_RenderDebugText(renderer, kMargin, y, line.c_str());
        y += kLineHeight;
    }
    SDL_RenderPresent(renderer);
}

void HandleKey(SDL_Window* window, SDL_Keycode key, Pick& pick, bool& quit)
{
    static constexpr SDL_DialogFileFilter kFilters[] = {{"Disc image", "cue;bin;iso"}};
    if (key == SDLK_ESCAPE)
    {
        quit = true;
    }
    else if ((key == SDLK_RETURN || key == SDLK_KP_ENTER) && !pick.open.exchange(true))
    {
        SDL_ShowOpenFileDialog(OnPicked, &pick, window, kFilters, 1, nullptr, false);
    }
    else if (key == SDLK_F && !pick.open.exchange(true))
    {
        SDL_ShowOpenFolderDialog(OnPicked, &pick, window, nullptr, false);
    }
}

void PumpEvents(SDL_Window* window, Pick& pick, bool& quit,
                std::optional<std::filesystem::path>& candidate)
{
    for (SDL_Event event; SDL_PollEvent(&event);)
    {
        if (event.type == SDL_EVENT_QUIT)
        {
            quit = true;
        }
        else if (event.type == SDL_EVENT_KEY_DOWN)
        {
            HandleKey(window, event.key.key, pick, quit);
        }
        else if (event.type == SDL_EVENT_DROP_FILE && event.drop.data != nullptr)
        {
            candidate = std::filesystem::path(event.drop.data);
        }
    }
    const std::scoped_lock lock(pick.mutex);
    if (pick.chosen)
    {
        candidate = std::exchange(pick.chosen, std::nullopt);
    }
}

}

std::optional<std::string> SerialInSystemCnf(std::string_view text)
{
    for (std::size_t at = 0; at < text.size(); ++at)
    {
        if (FitsSerial(text, at))
        {
            return std::format("{}-{}{}", text.substr(at, kSerialLetters),
                               text.substr(at + kSerialLetters + 1, kSerialMidDigits),
                               text.substr(at + kSerialTailOffset, kSerialTailDigits));
        }
    }
    return std::nullopt;
}

std::string WrongDiscSentence(const std::optional<std::string>& found, std::string_view supported,
                              std::string_view region, std::string_view reason)
{
    if (!found)
    {
        return std::format("This is not a PlayStation disc. Drop your Breath of Fire III ({}, {}) "
                           "disc image or its extracted folder.",
                           region, supported);
    }
    if (*found != supported)
    {
        return std::format("This is {}, but this build plays Breath of Fire III ({}, {}). Drop "
                           "that disc instead.",
                           *found, region, supported);
    }
    return std::format("This disc is not the supported release ({}): {}. It may be damaged; make "
                       "the image again.",
                       supported, reason);
}

std::filesystem::path ExecutableDir()
{
    const char* base = SDL_GetBasePath();
    return base != nullptr ? std::filesystem::path(base) : std::filesystem::path{};
}

std::filesystem::path SettingsDir()
{
    std::error_code ec;
    std::filesystem::path exe_dir = ExecutableDir();
    if (!exe_dir.empty() && (std::filesystem::exists(exe_dir / kPortableMarker, ec) ||
                             std::filesystem::exists(exe_dir / kSettingsFile, ec)))
    {
        return exe_dir;
    }

    std::unique_ptr<char, decltype(&SDL_free)> pref(SDL_GetPrefPath("", "bof3-port"), SDL_free);
    return pref ? std::filesystem::path(pref.get()) : std::filesystem::path{};
}

bool AskForDisc(std::string_view message, const DiscCheck& check)
{
    if (WindowlessDriver())
    {
        return false;
    }
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    {
        Log::Warn("video", "cannot open a window to ask for the disc: {}", SDL_GetError());
        return false;
    }
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    if (!SDL_CreateWindowAndRenderer(std::string(kTitle).c_str(), kWindowWidth, kWindowHeight, 0,
                                     &window, &renderer))
    {
        Log::Warn("video", "cannot open a window to ask for the disc: {}", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return false;
    }

    Pick pick;
    std::string shown(message);
    bool accepted = false;
    bool quit = false;
    while (!quit && !accepted)
    {
        std::optional<std::filesystem::path> candidate;
        PumpEvents(window, pick, quit, candidate);
        if (candidate)
        {
            shown = check(*candidate);
            accepted = shown.empty();
        }
        Draw(renderer, shown);
        SDL_Delay(kPollIntervalMs);
    }

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return accepted;
}

void ShowFatal(std::string_view sentence)
{
    std::string text(sentence);
    if (const auto log = Log::Path(); !log.empty())
    {
        text += "\n\nDetails are in " + log.string();
    }
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, std::string(kTitle).c_str(), text.c_str(),
                             nullptr);
}

}
