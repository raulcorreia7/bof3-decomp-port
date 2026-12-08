#include "psx/vsync.h"

#include "psx/kernel.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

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
    std::array<char*, kPadPortCount> pad_buffers{};
    std::array<int, kPadPortCount> pad_lens{};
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
}

std::uint64_t VSyncCount()
{
    return s_vsync.count;
}

int PendingVBlanks()
{
    return s_vsync.pending_vblanks;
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
        bof3::YieldAtVSync();
        return hblank;
    }
}
// NOLINTEND(readability-identifier-naming)
