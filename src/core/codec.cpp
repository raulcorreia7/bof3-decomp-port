#include "core/codec.h"

#include "core/arena.h"
#include "core/endian.h"
#include <lz4.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace core
{
namespace
{
constexpr std::uint8_t kZeroExtTag = 0x7FU;
constexpr std::uint8_t kLiteralFlag = 0x80U;
constexpr std::uint8_t kLiteralExtTag = 0xFFU;
constexpr std::size_t kMaxShortRun = 127U;
constexpr std::size_t kMinZeroRunBreak = 6U;

struct RleRun
{
    bool literal = false;
    std::size_t count = 0;
};

std::size_t CountZeroXorRun(std::span<const std::uint8_t> base,
                            std::span<const std::uint8_t> target, std::size_t start)
{
    const std::size_t total = base.size();
    std::size_t pos = start;
    while (pos + sizeof(std::uint64_t) <= total)
    {
        std::uint64_t lhs = 0;
        std::uint64_t rhs = 0;
        std::memcpy(&lhs, base.data() + pos, sizeof(lhs));
        std::memcpy(&rhs, target.data() + pos, sizeof(rhs));
        if (lhs != rhs)
        {
            break;
        }
        pos += sizeof(std::uint64_t);
    }
    while (pos < total && base[pos] == target[pos])
    {
        ++pos;
    }
    return pos - start;
}

std::size_t FindNextZeroRun(std::span<const std::uint8_t> base,
                            std::span<const std::uint8_t> target, std::size_t start)
{
    const std::size_t total = base.size();
    std::size_t pos = start;
    std::size_t zero_streak = 0;
    while (pos < total)
    {
        if (base[pos] == target[pos])
        {
            ++zero_streak;
            if (zero_streak >= kMinZeroRunBreak)
            {
                return pos + 1 - zero_streak;
            }
        }
        else
        {
            zero_streak = 0;
        }
        ++pos;
    }
    return total;
}

void EmitZeroRun(std::vector<std::uint8_t>& out, std::size_t count)
{
    if (count <= kMaxShortRun)
    {
        out.push_back(static_cast<std::uint8_t>(count - 1U));
        return;
    }
    out.push_back(kZeroExtTag);
    core::AppendLe<std::uint32_t>(out, static_cast<std::uint32_t>(count));
}

void EmitLiteralRun(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> base,
                    std::span<const std::uint8_t> target, std::size_t start, std::size_t count)
{
    if (count <= kMaxShortRun)
    {
        out.push_back(static_cast<std::uint8_t>(kLiteralFlag | (count - 1U)));
    }
    else
    {
        out.push_back(kLiteralExtTag);
        core::AppendLe<std::uint32_t>(out, static_cast<std::uint32_t>(count));
    }
    const std::size_t old_size = out.size();
    out.resize(old_size + count);
    for (std::size_t i = 0; i < count; ++i)
    {
        out[old_size + i] = static_cast<std::uint8_t>(base[start + i] ^ target[start + i]);
    }
}

std::optional<RleRun> DecodeNextRun(std::span<const std::uint8_t> delta, std::size_t& delta_pos)
{
    const std::uint8_t tag = delta[delta_pos++];
    const bool literal = (tag & kLiteralFlag) != 0U;
    const auto low_bits = static_cast<std::uint8_t>(tag & kZeroExtTag);
    if (low_bits != kZeroExtTag)
    {
        return RleRun{.literal = literal, .count = static_cast<std::size_t>(low_bits) + 1U};
    }
    const auto extended = core::TryReadLe32(delta, delta_pos);
    if (!extended || *extended == 0U)
    {
        return std::nullopt;
    }
    delta_pos += sizeof(std::uint32_t);
    return RleRun{.literal = literal, .count = static_cast<std::size_t>(*extended)};
}

std::span<std::uint8_t> AllocCodecScratch(std::size_t bytes, std::vector<std::uint8_t>& fallback)
{
    if (bytes == 0U)
    {
        return {};
    }
    if (const std::span<std::uint8_t> view = SharedScratchArena().AllocSpan<std::uint8_t>(bytes);
        !view.empty())
    {
        return view;
    }
    fallback.resize(bytes);
    return fallback;
}

} // namespace

bool XorRleEncode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> target,
                  std::vector<std::uint8_t>& out_delta)
{
    out_delta.clear();
    if (base.size() != target.size())
    {
        return false;
    }
    if constexpr (sizeof(std::size_t) > sizeof(std::uint32_t))
    {
        if (base.size() > std::numeric_limits<std::uint32_t>::max())
        {
            return false;
        }
    }

    const std::size_t total = base.size();
    std::size_t pos = 0;
    while (pos < total)
    {
        if (base[pos] == target[pos])
        {
            const std::size_t zeros = CountZeroXorRun(base, target, pos);
            EmitZeroRun(out_delta, zeros);
            pos += zeros;
        }
        else
        {
            const std::size_t end = FindNextZeroRun(base, target, pos);
            EmitLiteralRun(out_delta, base, target, pos, end - pos);
            pos = end;
        }
    }
    return true;
}

bool XorRleApplyInPlace(std::span<std::uint8_t> state, std::span<const std::uint8_t> delta)
{
    std::size_t state_pos = 0;
    std::size_t delta_pos = 0;
    while (delta_pos < delta.size())
    {
        const auto run = DecodeNextRun(delta, delta_pos);
        if (!run || run->count > state.size() - state_pos)
        {
            return false;
        }
        if (run->literal)
        {
            if (run->count > delta.size() - delta_pos)
            {
                return false;
            }
            for (std::size_t i = 0; i < run->count; ++i)
            {
                state[state_pos + i] ^= delta[delta_pos + i];
            }
            delta_pos += run->count;
        }
        state_pos += run->count;
    }
    return state_pos == state.size();
}

bool XorRleDecode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> delta,
                  std::vector<std::uint8_t>& out_target)
{
    out_target.assign(base.begin(), base.end());
    if (!XorRleApplyInPlace(out_target, delta))
    {
        out_target.clear();
        return false;
    }
    return true;
}

void CLZ4DeltaCodec::EnsureState()
{
    if (m_lz4_state.empty())
    {
        const auto state_bytes = static_cast<std::size_t>(LZ4_sizeofState());
        m_lz4_state.resize((state_bytes + sizeof(std::uint64_t) - 1U) / sizeof(std::uint64_t), 0U);
    }
}

void CLZ4DeltaCodec::ReleaseState()
{
    std::vector<std::uint64_t>().swap(m_lz4_state);
}

void CLZ4DeltaCodec::Reserve(std::size_t /*raw_bytes*/) {}

bool CLZ4DeltaCodec::Encode(std::span<const std::uint8_t> base,
                            std::span<const std::uint8_t> target,
                            std::vector<std::uint8_t>& out_delta)
{
    out_delta.clear();
    if (base.size() != target.size())
    {
        return false;
    }
    if (base.size() > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }

    const std::size_t total = base.size();
    ScratchLease lease;
    lease.Acquire();
    ArenaScope scope(SharedScratchArena());
    std::vector<std::uint8_t> xor_fallback;
    const std::span<std::uint8_t> xor_scratch = AllocCodecScratch(total, xor_fallback);
    std::size_t i = 0;
    for (; i + sizeof(std::uint64_t) <= total; i += sizeof(std::uint64_t))
    {
        std::uint64_t a = 0;
        std::uint64_t b = 0;
        std::memcpy(&a, base.data() + i, sizeof(a));
        std::memcpy(&b, target.data() + i, sizeof(b));
        const std::uint64_t diff = a ^ b;
        std::memcpy(xor_scratch.data() + i, &diff, sizeof(diff));
    }
    for (; i < total; ++i)
    {
        xor_scratch[i] = static_cast<std::uint8_t>(base[i] ^ target[i]);
    }

    constexpr std::size_t kDeltaHeaderBytes = sizeof(std::uint32_t);
    const int max_dst = LZ4_compressBound(static_cast<int>(total));
    if (max_dst <= 0)
    {
        return false;
    }
    std::vector<std::uint8_t> compress_fallback;
    const std::span<std::uint8_t> compress_scratch =
        AllocCodecScratch(kDeltaHeaderBytes + static_cast<std::size_t>(max_dst), compress_fallback);
    core::WriteInt<std::uint32_t, false>(compress_scratch.data(),
                                         static_cast<std::uint32_t>(total));

    const int written =
        (EnsureState(), LZ4_compress_fast_extState(
                            m_lz4_state.data(), reinterpret_cast<const char*>(xor_scratch.data()),
                            reinterpret_cast<char*>(compress_scratch.data() + kDeltaHeaderBytes),
                            static_cast<int>(total), max_dst, 1));
    if (written <= 0)
    {
        out_delta.clear();
        return false;
    }
    const std::size_t final_size = kDeltaHeaderBytes + static_cast<std::size_t>(written);
    out_delta.assign(compress_scratch.data(), compress_scratch.data() + final_size);
    return true;
}

bool CLZ4DeltaCodec::Compress(std::span<const std::uint8_t> raw,
                              std::vector<std::uint8_t>& out_compressed)
{
    out_compressed.clear();
    if (raw.size() > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }
    constexpr std::size_t kHeaderBytes = sizeof(std::uint32_t);
    const int max_dst = LZ4_compressBound(static_cast<int>(raw.size()));
    if (max_dst <= 0)
    {
        return false;
    }
    ScratchLease lease;
    lease.Acquire();
    ArenaScope scope(SharedScratchArena());
    std::vector<std::uint8_t> compress_fallback;
    const std::span<std::uint8_t> compress_scratch =
        AllocCodecScratch(kHeaderBytes + static_cast<std::size_t>(max_dst), compress_fallback);
    core::WriteInt<std::uint32_t, false>(compress_scratch.data(),
                                         static_cast<std::uint32_t>(raw.size()));
    const int written =
        (EnsureState(),
         LZ4_compress_fast_extState(m_lz4_state.data(), reinterpret_cast<const char*>(raw.data()),
                                    reinterpret_cast<char*>(compress_scratch.data() + kHeaderBytes),
                                    static_cast<int>(raw.size()), max_dst, 1));
    if (written <= 0)
    {
        return false;
    }
    const std::size_t final_size = kHeaderBytes + static_cast<std::size_t>(written);
    out_compressed.assign(compress_scratch.data(), compress_scratch.data() + final_size);
    return true;
}

bool CLZ4DeltaCodec::Decompress(std::span<const std::uint8_t> compressed,
                                std::vector<std::uint8_t>& out_raw)
{
    out_raw.clear();
    constexpr std::size_t kHeaderBytes = sizeof(std::uint32_t);
    if (compressed.size() < kHeaderBytes)
    {
        return false;
    }
    const auto expected = core::ReadInt<std::uint32_t, false>(compressed.data());
    if (expected == 0U)
    {
        return compressed.size() == kHeaderBytes;
    }
    out_raw.resize(expected);
    const int decoded = LZ4_decompress_safe(
        reinterpret_cast<const char*>(compressed.data() + kHeaderBytes),
        reinterpret_cast<char*>(out_raw.data()), static_cast<int>(compressed.size() - kHeaderBytes),
        static_cast<int>(expected));
    if (decoded < 0 || std::cmp_not_equal(decoded, expected))
    {
        out_raw.clear();
        return false;
    }
    return true;
}

bool CLZ4DeltaCodec::ApplyInPlace(std::span<std::uint8_t> state,
                                  std::span<const std::uint8_t> delta) const
{
    constexpr std::size_t kDeltaHeaderBytes = sizeof(std::uint32_t);
    if (delta.size() < kDeltaHeaderBytes)
    {
        return false;
    }
    const auto expected = core::ReadInt<std::uint32_t, false>(delta.data());
    if (expected != state.size())
    {
        return false;
    }
    if (expected == 0U)
    {
        return delta.size() == kDeltaHeaderBytes;
    }

    ScratchLease lease;
    lease.Acquire();
    ArenaScope scope(SharedScratchArena());
    std::vector<std::uint8_t> xor_fallback;
    const std::span<std::uint8_t> xor_scratch = AllocCodecScratch(expected, xor_fallback);
    const int decoded = LZ4_decompress_safe(
        reinterpret_cast<const char*>(delta.data() + kDeltaHeaderBytes),
        reinterpret_cast<char*>(xor_scratch.data()),
        static_cast<int>(delta.size() - kDeltaHeaderBytes), static_cast<int>(expected));
    if (decoded < 0 || std::cmp_not_equal(decoded, expected))
    {
        return false;
    }

    std::size_t i = 0;
    for (; i + sizeof(std::uint64_t) <= state.size(); i += sizeof(std::uint64_t))
    {
        std::uint64_t s = 0;
        std::uint64_t x = 0;
        std::memcpy(&s, state.data() + i, sizeof(s));
        std::memcpy(&x, xor_scratch.data() + i, sizeof(x));
        const std::uint64_t out = s ^ x;
        std::memcpy(state.data() + i, &out, sizeof(out));
    }
    for (; i < state.size(); ++i)
    {
        state[i] = static_cast<std::uint8_t>(state[i] ^ xor_scratch[i]);
    }
    return true;
}

bool CLZ4DeltaCodec::Decode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> delta,
                            std::vector<std::uint8_t>& out_target) const
{
    out_target.assign(base.begin(), base.end());
    if (!ApplyInPlace(out_target, delta))
    {
        out_target.clear();
        return false;
    }
    return true;
}

std::span<std::uint8_t> AllocCodecScratch(std::size_t bytes, std::vector<std::uint8_t>& fallback)
{
    if (bytes == 0U)
    {
        return {};
    }
    if (const std::span<std::uint8_t> view = SharedScratchArena().AllocSpan<std::uint8_t>(bytes);
        !view.empty())
    {
        return view;
    }
    fallback.resize(bytes);
    return fallback;
}

} // namespace core
