// Native cross-platform folder picker and error dialog for first-run disc selection.
#include "disc_prompt.h"

#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace bof3 {

namespace {

constexpr std::string_view kPortableMarker = "portable.txt";
constexpr std::string_view kSettingsFile = "bof3.toml";
constexpr std::uint32_t kPollIntervalMs = 16;

struct DialogState {
    std::mutex mutex;
    std::optional<std::filesystem::path> chosen;
    std::atomic<bool> done{false};
};

void SDLCALL OnFolderSelected(void* userdata, const char* const* filelist, int /*filter*/) {
    auto* state = static_cast<DialogState*>(userdata);
    if (filelist && filelist[0] && filelist[0][0] != '\0') {
        const std::scoped_lock lock(state->mutex);
        state->chosen = std::filesystem::path(filelist[0]);
    }
    state->done.store(true);
}

}  // namespace

std::filesystem::path ExecutableDir() {
    const char* base = SDL_GetBasePath();  // owned by SDL
    return base ? std::filesystem::path(base) : std::filesystem::path{};
}

std::filesystem::path SettingsDir() {
    std::error_code ec;
    std::filesystem::path exe_dir = ExecutableDir();
    if (!exe_dir.empty() && (std::filesystem::exists(exe_dir / kPortableMarker, ec) ||
                             std::filesystem::exists(exe_dir / kSettingsFile, ec))) {
        return exe_dir;
    }

    std::unique_ptr<char, decltype(&SDL_free)> pref(SDL_GetPrefPath("", "bof3-port"), SDL_free);
    return pref ? std::filesystem::path(pref.get()) : std::filesystem::path{};
}

std::optional<std::filesystem::path> BrowseDiscFolder(const std::filesystem::path& default_dir) {
    if (const char* driver = std::getenv("SDL_VIDEO_DRIVER")) {
        const std::string_view name(driver);
        if (name == "offscreen" || name == "dummy") {
            return std::nullopt;
        }
    }
    if (!SDL_InitSubSystem(SDL_INIT_EVENTS)) {
        return std::nullopt;
    }

    DialogState state;
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING,
                          "Select Breath of Fire III disc folder");
    const std::string start = default_dir.string();
    if (!start.empty()) {
        SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, start.c_str());
    }
    SDL_SetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, false);

    SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_OPENFOLDER, OnFolderSelected, &state, props);
    SDL_DestroyProperties(props);

    while (!state.done.load()) {
        SDL_PumpEvents();
        SDL_Delay(kPollIntervalMs);
    }

    SDL_QuitSubSystem(SDL_INIT_EVENTS);
    const std::scoped_lock lock(state.mutex);
    return state.chosen;
}

void ShowDiscError(std::string_view message) {
    const std::string text(message);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Breath of Fire III", text.c_str(), nullptr);
}

}  // namespace bof3
