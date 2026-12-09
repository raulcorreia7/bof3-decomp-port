#pragma once

#include "core/arena.h"
#include "core/codec.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <vector>

namespace core
{

inline constexpr std::size_t kDefaultRewindBytes = 32U * 1024U * 1024U;
inline constexpr std::size_t kDefaultKeyframeInterval = 16U;

struct RewindConfig
{
    std::size_t max_memory_bytes = kDefaultRewindBytes;
    std::size_t keyframe_interval = kDefaultKeyframeInterval;
};

class RewindBuffer
{
public:
    explicit RewindBuffer(RewindConfig config = {});

    bool Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes);

    [[nodiscard]] bool CanRewind() const { return m_frame_count > 0; }

    [[nodiscard]] bool Pop(std::uint64_t& out_vsync, std::vector<std::uint8_t>& out_bytes);

    [[nodiscard]] bool PeekAt(std::size_t index, std::uint64_t& out_vsync,
                              std::vector<std::uint8_t>& out_bytes) const;

    [[nodiscard]] std::optional<std::uint64_t> VSyncAt(std::size_t index) const;

    void TruncateTo(std::size_t keep_count);

    [[nodiscard]] std::size_t Size() const { return m_frame_count; }

    [[nodiscard]] std::size_t MemoryBytes() const { return m_stored_bytes; }

    [[nodiscard]] std::size_t GopCount() const { return m_gops.size(); }

    void Clear();

private:
    struct DeltaFrame
    {
        std::uint64_t vsync = 0;
        std::vector<std::uint8_t> delta;
    };

    struct Gop
    {
        std::uint64_t keyframe_vsync = 0;
        std::size_t keyframe_raw_size = 0;
        bool keyframe_compressed = false;
        std::vector<std::uint8_t> keyframe;
        std::vector<DeltaFrame> deltas;
        std::size_t total_bytes = 0;
    };

    void PushKeyframe(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes);
    void EvictToBudget(std::uint64_t latest_vsync, std::span<const std::uint8_t> latest_bytes);
    [[nodiscard]] static bool DecodeKeyframe(const Gop& gop, std::vector<std::uint8_t>& out_bytes);

    RewindConfig m_config{};
    CLZ4DeltaCodec m_codec;
    std::deque<Gop> m_gops;
    std::vector<std::uint8_t> m_active_keyframe;
    ScratchLease m_scratch_lease;
    std::size_t m_frame_count = 0;
    std::size_t m_stored_bytes = 0;
};

} // namespace core
