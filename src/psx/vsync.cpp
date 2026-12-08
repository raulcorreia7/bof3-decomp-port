#include "psx/vsync.h"

#include "psx/kernel.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void Psyz_KernelPoll(void);
    void Psyz_KernelVBlank(void);
    void Psyz_PadsGet(int port, char* dst, int len);
    int psyz_InitPAD(char* buf_a, int len_a, char* buf_b, int len_b);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr int kBaseHBlankLine = 0x20;
constexpr int kHBlankStep = 0x10;
constexpr int kMaxHBlankLine = 0xC0;
constexpr std::size_t kPadPortCount = 2;

struct VSyncState
{
    std::uint64_t count = 0;
    int pending_vblanks = 0;
    int hblank_queries = 0;
    int last_yield_mode = 0;
    std::array<char*, kPadPortCount> pad_buffers{};
    std::array<int, kPadPortCount> pad_lens{};
};

struct VSyncSnapshotPod
{
    std::uint64_t count = 0;
    std::int32_t pending_vblanks = 0;
    std::int32_t hblank_queries = 0;
    std::int32_t last_yield_mode = 0;
    std::int32_t reserved = 0;
};

VSyncState s_vsync;

}

namespace bof3
{

void ResetVSyncState()
{
    s_vsync.count = 0;
    s_vsync.pending_vblanks = 0;
    s_vsync.hblank_queries = 0;
    s_vsync.last_yield_mode = 0;
}

std::uint64_t VSyncCount()
{
    return s_vsync.count;
}

int PendingVBlanks()
{
    return s_vsync.pending_vblanks;
}

int LastYieldMode()
{
    return s_vsync.last_yield_mode;
}

void ConsumeOneVBlank()
{
    ++s_vsync.count;
    s_vsync.hblank_queries = 0;
    if (s_vsync.pending_vblanks > 0)
    {
        --s_vsync.pending_vblanks;
    }
}

int SyntheticHBlank()
{
    const int line = kBaseHBlankLine + (s_vsync.hblank_queries * kHBlankStep);
    ++s_vsync.hblank_queries;
    return std::min(line, kMaxHBlankLine);
}

void RefreshPadBuffers()
{
    for (std::size_t port = 0; port < kPadPortCount; ++port)
    {
        if (s_vsync.pad_buffers[port] != nullptr && s_vsync.pad_lens[port] > 0)
        {
            Psyz_PadsGet(static_cast<int>(port), s_vsync.pad_buffers[port], s_vsync.pad_lens[port]);
        }
    }
}

void RunKernelVBlank()
{
    Psyz_KernelPoll();
    Psyz_KernelVBlank();
}

std::vector<std::uint8_t> CaptureVSyncSnapshot()
{
    const VSyncSnapshotPod pod{
        .count = s_vsync.count,
        .pending_vblanks = static_cast<std::int32_t>(s_vsync.pending_vblanks),
        .hblank_queries = static_cast<std::int32_t>(s_vsync.hblank_queries),
        .last_yield_mode = static_cast<std::int32_t>(s_vsync.last_yield_mode),
        .reserved = 0,
    };
    std::vector<std::uint8_t> out(sizeof(pod));
    std::memcpy(out.data(), &pod, sizeof(pod));
    return out;
}

bool RestoreVSyncSnapshot(std::span<const std::uint8_t> data)
{
    if (data.size() != sizeof(VSyncSnapshotPod))
    {
        return false;
    }
    VSyncSnapshotPod pod{};
    std::memcpy(&pod, data.data(), sizeof(pod));
    s_vsync.count = pod.count;
    s_vsync.pending_vblanks = static_cast<int>(pod.pending_vblanks);
    s_vsync.hblank_queries = static_cast<int>(pod.hblank_queries);
    s_vsync.last_yield_mode = static_cast<int>(pod.last_yield_mode);
    return true;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int InitPAD(char* buf_a, int len_a, char* buf_b, int len_b)
    {
        s_vsync.pad_buffers = {buf_a, buf_b};
        s_vsync.pad_lens = {len_a, len_b};
        return psyz_InitPAD(buf_a, len_a, buf_b, len_b);
    }

    int VSync(int mode)
    {
        if (mode < 0)
        {
            return static_cast<int>(s_vsync.count);
        }
        if (mode == 1)
        {
            return bof3::SyntheticHBlank();
        }
        Psyz_KernelPoll();
        const int hblank = bof3::SyntheticHBlank();
        s_vsync.pending_vblanks = mode > 0 ? mode : 1;
        s_vsync.last_yield_mode = mode;
        bof3::YieldAtVSync();
        return hblank;
    }
}
// NOLINTEND(readability-identifier-naming)
