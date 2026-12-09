#include "core/rewind.h"

#include "core/codec.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace core
{

RewindBuffer::RewindBuffer(RewindConfig config) : m_config(config)
{
    if (m_config.keyframe_interval == 0U)
    {
        m_config.keyframe_interval = 1U;
    }
}

void RewindBuffer::Clear()
{
    m_gops.clear();
    m_active_keyframe.clear();
    m_frame_count = 0;
    m_stored_bytes = 0;
}

bool RewindBuffer::DecodeKeyframe(const Gop& gop, std::vector<std::uint8_t>& out_bytes)
{
    if (!gop.keyframe_compressed)
    {
        out_bytes = gop.keyframe;
        return true;
    }
    return CLZ4DeltaCodec::Decompress(gop.keyframe, out_bytes);
}

void RewindBuffer::PushKeyframe(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes)
{
    Gop gop;
    gop.keyframe_vsync = vsync;
    gop.keyframe_raw_size = raw_bytes.size();
    m_scratch.clear();
    if (m_codec.Compress(raw_bytes, m_scratch) && m_scratch.size() < raw_bytes.size())
    {
        gop.keyframe_compressed = true;
        gop.keyframe.assign(m_scratch.begin(), m_scratch.end());
    }
    else
    {
        gop.keyframe_compressed = false;
        gop.keyframe.assign(raw_bytes.begin(), raw_bytes.end());
    }
    gop.total_bytes = gop.keyframe.size();
    m_stored_bytes += gop.total_bytes;
    ++m_frame_count;
    m_gops.push_back(std::move(gop));
    m_active_keyframe.assign(raw_bytes.begin(), raw_bytes.end());
}

void RewindBuffer::EvictToBudget(std::uint64_t latest_vsync,
                                 std::span<const std::uint8_t> latest_bytes)
{
    while (m_gops.size() > 1U && m_stored_bytes > m_config.max_memory_bytes)
    {
        const Gop& oldest = m_gops.front();
        m_stored_bytes -= oldest.total_bytes;
        m_frame_count -= 1U + oldest.deltas.size();
        m_gops.pop_front();
    }
    if (m_stored_bytes > m_config.max_memory_bytes)
    {
        Clear();
        PushKeyframe(latest_vsync, latest_bytes);
    }
}

bool RewindBuffer::Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes)
{
    if (raw_bytes.size() > m_config.max_memory_bytes)
    {
        return false;
    }
    m_codec.Reserve(raw_bytes.size());
    const bool can_delta = !m_gops.empty() &&
                           (1U + m_gops.back().deltas.size() < m_config.keyframe_interval) &&
                           (raw_bytes.size() == m_gops.back().keyframe_raw_size) &&
                           (m_active_keyframe.size() == raw_bytes.size());
    if (can_delta)
    {
        m_scratch.clear();
        if (m_codec.Encode(m_active_keyframe, raw_bytes, m_scratch) &&
            m_scratch.size() <= raw_bytes.size())
        {
            const std::size_t delta_bytes = m_scratch.size();
            std::vector<std::uint8_t> stored(m_scratch.begin(), m_scratch.end());
            m_gops.back().deltas.push_back(DeltaFrame{.vsync = vsync, .delta = std::move(stored)});
            m_gops.back().total_bytes += delta_bytes;
            m_stored_bytes += delta_bytes;
            ++m_frame_count;
            EvictToBudget(vsync, raw_bytes);
            return true;
        }
    }
    PushKeyframe(vsync, raw_bytes);
    EvictToBudget(vsync, raw_bytes);
    return true;
}

bool RewindBuffer::Pop(std::uint64_t& out_vsync, std::vector<std::uint8_t>& out_bytes)
{
    if (m_gops.empty())
    {
        return false;
    }
    Gop& top = m_gops.back();
    if (top.deltas.empty())
    {
        out_vsync = top.keyframe_vsync;
        const bool ok = DecodeKeyframe(top, out_bytes);
        m_stored_bytes -= top.total_bytes;
        --m_frame_count;
        m_gops.pop_back();
        if (m_gops.empty())
        {
            m_active_keyframe.clear();
        }
        else
        {
            (void)DecodeKeyframe(m_gops.back(), m_active_keyframe);
        }
        return ok;
    }

    const DeltaFrame popped = std::move(top.deltas.back());
    top.deltas.pop_back();
    out_vsync = popped.vsync;
    top.total_bytes -= popped.delta.size();
    m_stored_bytes -= popped.delta.size();
    --m_frame_count;
    return m_codec.Decode(m_active_keyframe, popped.delta, out_bytes);
}

bool RewindBuffer::PeekAt(std::size_t index, std::uint64_t& out_vsync,
                          std::vector<std::uint8_t>& out_bytes) const
{
    if (index >= m_frame_count)
    {
        return false;
    }
    const Gop* target_gop = nullptr;
    std::size_t local = 0;
    std::size_t cursor = 0;
    for (const Gop& gop : m_gops)
    {
        const std::size_t gop_frames = 1U + gop.deltas.size();
        if (index < cursor + gop_frames)
        {
            target_gop = &gop;
            local = index - cursor;
            break;
        }
        cursor += gop_frames;
    }
    if (target_gop == nullptr)
    {
        return false;
    }
    if (local == 0U)
    {
        out_vsync = target_gop->keyframe_vsync;
        return DecodeKeyframe(*target_gop, out_bytes);
    }
    const DeltaFrame& frame = target_gop->deltas[local - 1U];
    out_vsync = frame.vsync;
    if (target_gop == &m_gops.back() && m_active_keyframe.size() == target_gop->keyframe_raw_size)
    {
        return m_codec.Decode(m_active_keyframe, frame.delta, out_bytes);
    }
    std::vector<std::uint8_t> base;
    if (!DecodeKeyframe(*target_gop, base))
    {
        return false;
    }
    return m_codec.Decode(base, frame.delta, out_bytes);
}

std::optional<std::uint64_t> RewindBuffer::VSyncAt(std::size_t index) const
{
    if (index >= m_frame_count)
    {
        return std::nullopt;
    }
    std::size_t cursor = 0;
    for (const Gop& gop : m_gops)
    {
        const std::size_t gop_frames = 1U + gop.deltas.size();
        if (index < cursor + gop_frames)
        {
            const std::size_t local = index - cursor;
            return local == 0U ? gop.keyframe_vsync : gop.deltas[local - 1U].vsync;
        }
        cursor += gop_frames;
    }
    return std::nullopt;
}

void RewindBuffer::TruncateTo(std::size_t keep_count)
{
    if (keep_count >= m_frame_count)
    {
        return;
    }
    if (keep_count == 0U)
    {
        Clear();
        return;
    }
    std::uint64_t dummy_vsync = 0;
    std::vector<std::uint8_t> dummy_bytes;
    while (m_frame_count > keep_count && Pop(dummy_vsync, dummy_bytes))
    {
    }
}

} // namespace core
