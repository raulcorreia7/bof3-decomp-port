#pragma once

#include "psx/snapshot.h"

#include "engine/game.h"
#include "engine/images.h"
#include "engine/overlay_registry.h"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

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

struct SnapshotSlotMeta
{
    std::uint32_t frame = 0;
    std::int64_t timestamp_sec = 0;
    std::uint32_t thumb_w = 0;
    std::uint32_t thumb_h = 0;
    std::span<const std::uint8_t> thumb_rgb;
};

class Machine
{
public:
    using ExitFn = void (*)(int status, const char* why);

    static std::unique_ptr<Machine> Boot(psx::IDiscSource& disc, const Game& game, ExitFn on_exit);

    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
    ~Machine();

    VBlankStep StepVBlank(const Pads& pads, bool present_display = true, unsigned ff_substeps = 1U);

    [[nodiscard]] bool SoftReset(psx::IDiscSource& disc);

    [[nodiscard]] bool CanSnapshot() const;
    [[nodiscard]] psx::SnapshotError
    CaptureSnapshot(psx::SnapshotArchive& out, const SnapshotSlotMeta* extra_meta = nullptr) const;
    [[nodiscard]] psx::SnapshotError
    CaptureSnapshotBytes(std::vector<std::uint8_t>& out_bytes) const;
    [[nodiscard]] psx::SnapshotError RestoreSnapshot(const psx::SnapshotArchive& archive);
    [[nodiscard]] static bool PreviewSnapshotVisuals(const psx::SnapshotArchive& archive);

    [[nodiscard]] static bool Read(std::uint32_t address, std::span<std::uint8_t> out);
    static bool Write(std::uint32_t address, std::span<const std::uint8_t> in);

    [[nodiscard]] static bool PlayLogoMovie();
    static void OnFrameBoundary();
    [[nodiscard]] static std::uint64_t FrameBoundaryCount();

    [[nodiscard]] const OverlayRegistry& Images() const { return m_overlays; }

    [[nodiscard]] std::int64_t FrameCount() const { return m_frame; }

    [[nodiscard]] std::uint64_t VSync() const { return m_vsync; }

private:
    explicit Machine(std::span<const ProgramImage> overlays);

    OverlayRegistry m_overlays;
    std::uint64_t m_vsync = 0;
    std::int64_t m_frame = 0;
    bool m_running = true;
};

}
