#pragma once

#include "psx/console.h"
#include "psx/snapshot.h"
#include "psx/video.h"

#include "machine/game.h"
#include "machine/images.h"
#include "machine/overlay_registry.h"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace core
{
class Arena;
}

namespace psx
{
class IDiscSource;
}

namespace engine
{

struct Pads
{
    std::uint16_t port1 = 0;
};

struct VBlankStep
{
    std::uint64_t vsync = 0;
    std::int64_t frame = 0;
    bool presented = false;
    bool running = false;
};

class Machine
{
public:
    using FrameInfo = psx::FrameInfo;

    static std::unique_ptr<Machine> Create(psx::IDiscSource& disc, const Game& game,
                                           psx::IVideo& video);

    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
    ~Machine();

    VBlankStep RunVBlank(const Pads& pads);

    [[nodiscard]] FrameInfo Frame() const;

    [[nodiscard]] std::span<const std::int16_t> Audio() const noexcept { return m_audio; }

    [[nodiscard]] bool CanSnapshot() const;
    [[nodiscard]] psx::SnapshotError SnapshotToArena(core::Arena& arena,
                                                     std::span<const std::uint8_t>& out_view) const;
    [[nodiscard]] psx::SnapshotError Snapshot(std::vector<std::uint8_t>& out_bytes) const;
    [[nodiscard]] psx::SnapshotError Restore(std::span<const std::uint8_t> bytes);

    [[nodiscard]] static bool PlayLogoMovie();
    static void OnFrameBoundary();

    [[nodiscard]] const OverlayRegistry& Images() const { return m_overlays; }

    void SetOnImagesChanged(OverlayRegistry::OnChangeFn fn);

    void SetSkipLogo(bool skip) noexcept { m_skip_logo = skip; }

    [[nodiscard]] bool SkipLogo() const noexcept { return m_skip_logo; }

    [[nodiscard]] std::int64_t FrameCount() const { return m_frame; }

    [[nodiscard]] std::uint64_t VSync() const { return m_vsync; }

private:
    Machine(const Game& game, psx::IVideo& video);
    [[nodiscard]] bool PlayLogoMovieImpl();
    static void RunGameTrampoline();

    mutable psx::Console m_console;
    psx::Console* m_prev_console = nullptr;
    const Game& m_game;
    psx::IVideo& m_video;
    psx::IVideo* m_prev_video = nullptr;
    OverlayRegistry m_overlays;
    OverlayRegistry::OnChangeFn m_on_images_changed = nullptr;
    std::vector<std::int16_t> m_audio;
    std::uint64_t m_vsync = 0;
    std::int64_t m_frame = 0;
    bool m_running = true;
    bool m_skip_logo = false;
};

}
