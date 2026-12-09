#pragma once

#include "core/raii.h"
#include "engine/input.h"
#include "engine/keybindings.h"
#include "frontend/host.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

struct SDL_Gamepad;
union SDL_Event;

namespace engine
{
class IFileWorker;

class CSDLInput final : public IInput, public psx::IEventListener
{
public:
    explicit CSDLInput(IFileWorker* worker = nullptr) noexcept : m_worker(worker) {}

    ~CSDLInput() override;

    CSDLInput(const CSDLInput&) = delete;
    CSDLInput& operator=(const CSDLInput&) = delete;

    void Install(std::filesystem::path file) override;
    void Close() override;

    void SetLayer(InputLayer layer) override;
    [[nodiscard]] const Keybindings& CurrentBindings() const noexcept override;
    void ApplyBindings(const Keybindings& bindings) override;

    [[nodiscard]] PadDeviceState GamepadState() const noexcept override;
    [[nodiscard]] int ConnectedGamepadCount() const noexcept override;

    [[nodiscard]] float LastGamepadPollUs() const noexcept override { return m_last_pad_poll_us; }

    [[nodiscard]] PadKind ActivePadKind() const noexcept override;
    RouterOutput PollRouter() override;

    void OnEvent(const SDL_Event& event) override;

private:
    struct GamepadDeleter
    {
        void operator()(SDL_Gamepad* pad) const noexcept;
    };

    using UniqueGamepad = core::UniqueHandle<SDL_Gamepad, GamepadDeleter>;

    struct ConnectedPad
    {
        std::uint32_t id = 0;
        UniqueGamepad pad;
    };

    struct PendingHotplug
    {
        std::uint32_t id = 0;
        bool added = false;
    };

    static constexpr std::size_t kMaxHiddenKeys = 32U;
    static constexpr std::size_t kPendingHotplugCap = 32U;

    struct HiddenKeys
    {
        std::array<int, kMaxHiddenKeys> codes{};
        std::size_t count = 0U;
    };

    void CompileBindings(const Keybindings& bindings);
    void LoadOrReload(bool log_reload);
    void MaybeReloadFile();
    void EnqueueHotplug(std::uint32_t id, bool added);
    void ErasePendingAt(std::size_t index) noexcept;
    [[nodiscard]] bool CancelPendingAdd(std::uint32_t id) noexcept;
    [[nodiscard]] bool HasPadId(std::uint32_t id) const noexcept;
    [[nodiscard]] bool HasPendingHotplug(std::uint32_t id, bool added) const noexcept;
    void DrainHotplug(bool one_add_limit);
    void AddGamepad(std::uint32_t id);
    void RemoveGamepad(std::uint32_t id);
    void RefreshConnectedCount() noexcept;

    std::uint32_t ReadShellKeyboardActions(const bool* state, int key_count,
                                           HiddenKeys& hidden) const;
    std::uint32_t ReadKeyboardActions() const;
    PadDeviceState ReadGamepadState();

    IFileWorker* m_worker = nullptr;
    std::filesystem::path m_file;
    bool m_active = false;
    bool m_registered_listener = false;
    bool m_watching_file = false;
    Keybindings m_current_bindings = DefaultKeybindings();
    std::array<std::vector<Chord<int>>, kInputActionCount> m_key_chords{};
    std::array<ConnectedPad, kMaxGamepads> m_pads{};
    std::size_t m_pad_count = 0U;
    int m_connected_pad_count = 0;
    std::array<PendingHotplug, kPendingHotplugCap> m_pending_hotplug{};
    std::size_t m_pending_hotplug_count = 0U;
    PadDeviceState m_last_pad_state{};
    float m_last_pad_poll_us = 0.0F;
    InputRouter m_router;
};

} // namespace engine
