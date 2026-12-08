#pragma once

#include "app/overlay_registry.h"
#include "game/images.h"
#include "psx/snapshot.h"

#include <cstdint>
#include <memory>
#include <span>

namespace bof3
{
class DiscSource;

struct Pads
{
    std::uint16_t port1 = 0;
};

struct VBlankStep
{
    std::uint64_t vsync = 0;
    long frame = 0;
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

    static std::unique_ptr<Machine> Boot(DiscSource& disc, ExitFn on_exit);

    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
    ~Machine() = default;

    VBlankStep StepVBlank(const Pads& pads, bool present_display = true);

    [[nodiscard]] bool SoftReset(DiscSource& disc);

    [[nodiscard]] bool CanSnapshot() const;
    [[nodiscard]] SnapshotError CaptureSnapshot(SnapshotArchive& out,
                                                const SnapshotSlotMeta* extra_meta = nullptr) const;
    [[nodiscard]] SnapshotError CaptureSnapshotBytes(std::vector<std::uint8_t>& out_bytes) const;
    [[nodiscard]] SnapshotError RestoreSnapshot(const SnapshotArchive& archive);
    [[nodiscard]] static bool PreviewSnapshotVisuals(const SnapshotArchive& archive);

    [[nodiscard]] static bool Read(std::uint32_t address, std::span<std::uint8_t> out);
    static bool Write(std::uint32_t address, std::span<const std::uint8_t> in);

    [[nodiscard]] static std::span<const ProgramImage> Functions();

    [[nodiscard]] const OverlayRegistry& Images() const { return m_overlays; }

    [[nodiscard]] long FrameCount() const { return m_frame; }

    [[nodiscard]] std::uint64_t VSync() const { return m_vsync; }

private:
    Machine();

    OverlayRegistry m_overlays;
    std::uint64_t m_vsync = 0;
    long m_frame = 0;
    bool m_running = true;
};

}
