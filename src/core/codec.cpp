#include "core/codec.h"

#include "core/arena.h"
#include "core/endian.h"
#include <lz4.h>

#include <algorithm>
#include <bit>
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
constexpr std::size_t kDeltaPageBytes = 4096U;
constexpr unsigned kBitsPerByte = 8U;
constexpr std::size_t kHeaderBytes = sizeof(std::uint32_t);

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

void XorBuffers(std::span<const std::uint8_t> base, std::span<const std::uint8_t> target,
                std::span<std::uint8_t> out)
{
    std::size_t i = 0;
    for (; i + sizeof(std::uint64_t) <= out.size(); i += sizeof(std::uint64_t))
    {
        std::uint64_t a = 0;
        std::uint64_t b = 0;
        std::memcpy(&a, base.data() + i, sizeof(a));
        std::memcpy(&b, target.data() + i, sizeof(b));
        const std::uint64_t diff = a ^ b;
        std::memcpy(out.data() + i, &diff, sizeof(diff));
    }
    for (; i < out.size(); ++i)
    {
        out[i] = static_cast<std::uint8_t>(base[i] ^ target[i]);
    }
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

namespace
{
std::size_t DeltaPageCount(std::size_t raw_bytes) noexcept
{
    return (raw_bytes + kDeltaPageBytes - 1U) / kDeltaPageBytes;
}

std::size_t DeltaBitmapBytes(std::size_t page_count) noexcept
{
    return (page_count + kBitsPerByte - 1U) / kBitsPerByte;
}

void XorInPlace(std::uint8_t* dst, const std::uint8_t* src, std::size_t count) noexcept
{
    std::size_t i = 0U;
    for (; i + sizeof(std::uint64_t) <= count; i += sizeof(std::uint64_t))
    {
        std::uint64_t a = 0U;
        std::uint64_t b = 0U;
        std::memcpy(&a, dst + i, sizeof(a));
        std::memcpy(&b, src + i, sizeof(b));
        const std::uint64_t out = a ^ b;
        std::memcpy(dst + i, &out, sizeof(out));
    }
    for (; i < count; ++i)
    {
        dst[i] = static_cast<std::uint8_t>(dst[i] ^ src[i]);
    }
}

bool CompressWithLz4(std::vector<std::uint64_t>& lz4_state, std::span<const std::uint8_t> raw,
                     std::vector<std::uint8_t>& out_compressed)
{
    const int max_dst = LZ4_compressBound(static_cast<int>(raw.size()));
    if (max_dst <= 0)
    {
        return false;
    }
    std::vector<std::uint8_t> compress_fallback;
    const std::span<std::uint8_t> compress_scratch =
        AllocCodecScratch(kHeaderBytes + static_cast<std::size_t>(max_dst), compress_fallback);
    core::WriteInt<std::uint32_t, false>(compress_scratch.data(),
                                         static_cast<std::uint32_t>(raw.size()));
    const int written =
        LZ4_compress_fast_extState(lz4_state.data(), reinterpret_cast<const char*>(raw.data()),
                                   reinterpret_cast<char*>(compress_scratch.data() + kHeaderBytes),
                                   static_cast<int>(raw.size()), max_dst, 1);
    if (written <= 0)
    {
        return false;
    }
    const std::size_t final_size = kHeaderBytes + static_cast<std::size_t>(written);
    out_compressed.assign(compress_scratch.data(), compress_scratch.data() + final_size);
    return true;
}

std::size_t CollectDirtyXorPages(std::span<const std::uint8_t> base,
                                 std::span<const std::uint8_t> target,
                                 std::span<std::uint8_t> bitmap,
                                 std::span<std::uint8_t> dirty_xor) noexcept
{
    const std::size_t raw_size = base.size();
    const std::size_t page_count = DeltaPageCount(raw_size);
    std::memset(bitmap.data(), 0, bitmap.size());
    std::size_t dirty_bytes = 0U;
    for (std::size_t page = 0U; page < page_count; ++page)
    {
        const std::size_t off = page * kDeltaPageBytes;
        const std::size_t len = std::min(kDeltaPageBytes, raw_size - off);
        if (std::memcmp(base.data() + off, target.data() + off, len) != 0)
        {
            bitmap[page / kBitsPerByte] =
                static_cast<std::uint8_t>(bitmap[page / kBitsPerByte] |
                                          static_cast<std::uint8_t>(1U << (page % kBitsPerByte)));
            XorBuffers(base.subspan(off, len), target.subspan(off, len),
                       dirty_xor.subspan(dirty_bytes, len));
            dirty_bytes += len;
        }
    }
    return dirty_bytes;
}

bool CountBitmapDirtyBytes(const std::uint8_t* bitmap, std::size_t bitmap_bytes,
                           std::size_t page_count, std::size_t last_page_len,
                           std::size_t& out_dirty_bytes) noexcept
{
    const std::size_t last_page = page_count - 1U;
    std::size_t dirty_bytes = 0U;
    for (std::size_t b = 0U; b < bitmap_bytes; ++b)
    {
        unsigned mask = bitmap[b];
        while (mask != 0U)
        {
            const auto bit = static_cast<std::size_t>(std::countr_zero(mask));
            mask &= (mask - 1U);
            const std::size_t page = (b * kBitsPerByte) + bit;
            if (page >= page_count)
            {
                return false;
            }
            dirty_bytes += (page == last_page) ? last_page_len : kDeltaPageBytes;
        }
    }
    out_dirty_bytes = dirty_bytes;
    return true;
}

void ApplyDirtyXorPages(std::span<std::uint8_t> state, const std::uint8_t* bitmap,
                        std::size_t bitmap_bytes, std::size_t last_page, std::size_t last_page_len,
                        const std::uint8_t* dirty_xor) noexcept
{
    std::size_t src_off = 0U;
    for (std::size_t b = 0U; b < bitmap_bytes; ++b)
    {
        unsigned mask = bitmap[b];
        while (mask != 0U)
        {
            const auto bit = static_cast<std::size_t>(std::countr_zero(mask));
            mask &= (mask - 1U);
            const std::size_t page = (b * kBitsPerByte) + bit;
            const std::size_t dst_off = page * kDeltaPageBytes;
            const std::size_t len = (page == last_page) ? last_page_len : kDeltaPageBytes;
            XorInPlace(state.data() + dst_off, dirty_xor + src_off, len);
            src_off += len;
        }
    }
}

bool CompressDirtyDelta(std::vector<std::uint64_t>& lz4_state, std::size_t raw_size,
                        std::span<const std::uint8_t> bitmap,
                        std::span<const std::uint8_t> dirty_xor,
                        std::vector<std::uint8_t>& out_delta)
{
    const std::size_t prefix_bytes = kHeaderBytes + bitmap.size();
    const int max_dst = LZ4_compressBound(static_cast<int>(dirty_xor.size()));
    if (max_dst <= 0)
    {
        return false;
    }
    std::vector<std::uint8_t> compress_fallback;
    const std::span<std::uint8_t> compress_scratch =
        AllocCodecScratch(prefix_bytes + static_cast<std::size_t>(max_dst), compress_fallback);
    core::WriteInt<std::uint32_t, false>(compress_scratch.data(),
                                         static_cast<std::uint32_t>(raw_size));
    std::memcpy(compress_scratch.data() + kHeaderBytes, bitmap.data(), bitmap.size());
    const int written = LZ4_compress_fast_extState(
        lz4_state.data(), reinterpret_cast<const char*>(dirty_xor.data()),
        reinterpret_cast<char*>(compress_scratch.data() + prefix_bytes),
        static_cast<int>(dirty_xor.size()), max_dst, 1);
    if (written <= 0)
    {
        return false;
    }
    const std::size_t final_size = prefix_bytes + static_cast<std::size_t>(written);
    out_delta.assign(compress_scratch.data(), compress_scratch.data() + final_size);
    return true;
}

bool DecodeAndApplyDirtyPages(std::span<std::uint8_t> state, std::span<const std::uint8_t> delta,
                              std::size_t prefix_bytes, const std::uint8_t* bitmap,
                              std::size_t bitmap_bytes, std::size_t last_page,
                              std::size_t last_page_len, std::size_t dirty_bytes)
{
    ScratchLease lease;
    lease.Acquire();
    ArenaScope scope(SharedScratchArena());
    std::vector<std::uint8_t> xor_fallback;
    const std::span<std::uint8_t> dirty_xor = AllocCodecScratch(dirty_bytes, xor_fallback);
    const int decoded = LZ4_decompress_safe(
        reinterpret_cast<const char*>(delta.data() + prefix_bytes),
        reinterpret_cast<char*>(dirty_xor.data()), static_cast<int>(delta.size() - prefix_bytes),
        static_cast<int>(dirty_bytes));
    if (decoded < 0 || std::cmp_not_equal(decoded, dirty_bytes))
    {
        return false;
    }
    ApplyDirtyXorPages(state, bitmap, bitmap_bytes, last_page, last_page_len, dirty_xor.data());
    return true;
}
} // namespace

bool CLZ4DeltaCodec::Encode(std::span<const std::uint8_t> base,
                            std::span<const std::uint8_t> target,
                            std::vector<std::uint8_t>& out_delta)
{
    out_delta.clear();
    if (base.size() != target.size() || base.size() > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }
    const std::size_t raw_size = base.size();
    if (raw_size == 0U)
    {
        out_delta.resize(kHeaderBytes, 0U);
        return true;
    }
    const std::size_t bitmap_bytes = DeltaBitmapBytes(DeltaPageCount(raw_size));
    const std::size_t prefix_bytes = kHeaderBytes + bitmap_bytes;

    ScratchLease lease;
    lease.Acquire();
    ArenaScope scope(SharedScratchArena());
    std::vector<std::uint8_t> xor_fallback;
    const std::span<std::uint8_t> dirty_xor = AllocCodecScratch(raw_size, xor_fallback);
    std::vector<std::uint8_t> bitmap_fallback;
    const std::span<std::uint8_t> bitmap = AllocCodecScratch(bitmap_bytes, bitmap_fallback);
    const std::size_t dirty_bytes = CollectDirtyXorPages(base, target, bitmap, dirty_xor);
    if (dirty_bytes == 0U)
    {
        out_delta.resize(prefix_bytes, 0U);
        core::WriteInt<std::uint32_t, false>(out_delta.data(),
                                             static_cast<std::uint32_t>(raw_size));
        return true;
    }
    EnsureState();
    return CompressDirtyDelta(m_lz4_state, raw_size, bitmap, dirty_xor.first(dirty_bytes),
                              out_delta);
}

bool CLZ4DeltaCodec::Compress(std::span<const std::uint8_t> raw,
                              std::vector<std::uint8_t>& out_compressed)
{
    out_compressed.clear();
    if (raw.size() > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }
    ScratchLease lease;
    lease.Acquire();
    ArenaScope scope(SharedScratchArena());
    EnsureState();
    return CompressWithLz4(m_lz4_state, raw, out_compressed);
}

bool CLZ4DeltaCodec::Decompress(std::span<const std::uint8_t> compressed,
                                std::vector<std::uint8_t>& out_raw)
{
    out_raw.clear();
    if (compressed.size() < kHeaderBytes)
    {
        return false;
    }
    const auto expected = core::ReadInt<std::uint32_t, false>(compressed.data());
    if (expected == 0U)
    {
        return compressed.size() == kHeaderBytes;
    }
    if (expected > static_cast<std::uint32_t>(LZ4_MAX_INPUT_SIZE) ||
        compressed.size() - kHeaderBytes > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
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
                                  std::span<const std::uint8_t> delta)
{
    if (delta.size() < kHeaderBytes)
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
        return delta.size() == kHeaderBytes;
    }
    if (expected > static_cast<std::uint32_t>(LZ4_MAX_INPUT_SIZE) ||
        delta.size() - kHeaderBytes > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }
    const std::size_t page_count = DeltaPageCount(expected);
    const std::size_t bitmap_bytes = DeltaBitmapBytes(page_count);
    const std::size_t prefix_bytes = kHeaderBytes + bitmap_bytes;
    if (delta.size() < prefix_bytes)
    {
        return false;
    }

    const std::uint8_t* const bitmap = delta.data() + kHeaderBytes;
    const std::size_t last_page = page_count - 1U;
    const std::size_t last_page_len = expected - (last_page * kDeltaPageBytes);
    std::size_t dirty_bytes = 0U;
    if (!CountBitmapDirtyBytes(bitmap, bitmap_bytes, page_count, last_page_len, dirty_bytes))
    {
        return false;
    }
    if (dirty_bytes == 0U)
    {
        return delta.size() == prefix_bytes;
    }

    return DecodeAndApplyDirtyPages(state, delta, prefix_bytes, bitmap, bitmap_bytes, last_page,
                                    last_page_len, dirty_bytes);
}

bool CLZ4DeltaCodec::Decode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> delta,
                            std::vector<std::uint8_t>& out_target)
{
    out_target.assign(base.begin(), base.end());
    if (!ApplyInPlace(out_target, delta))
    {
        out_target.clear();
        return false;
    }
    return true;
}

} // namespace core
