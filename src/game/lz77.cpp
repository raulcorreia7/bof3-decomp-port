#include "game/lz77.h"

#include "psx/arena.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace
{

constexpr std::size_t kLz77ContextOffset = 0x7A0U;
constexpr std::size_t kLz77ContextSlotBytes = 0x40U;
constexpr std::uint32_t kLz77HeaderSize = 6U;
constexpr std::uint32_t kControlLiteralFlag = 0x10U;
constexpr std::uint32_t kControlEnd = 0xFFU;
constexpr std::uint32_t kControlLiteralLenMask = 0x1FU;
constexpr std::uint32_t kLiteralBase = 0x20U;
constexpr std::uint32_t kLongLiteralSentinel = 16U;
constexpr std::uint32_t kControlMatchDistMask = 0xE0U;
constexpr std::uint32_t kMatchDistShift = 3U;
constexpr std::uint32_t kControlMatchLenMask = 0x0FU;
constexpr std::uint32_t kLongMatchSentinel = 15U;
constexpr std::uint32_t kMatchMinLen = 3U;
constexpr std::uint32_t kMatchWindowSize = 0x800U;
constexpr std::int32_t kDecodeEndResult = 15;

enum class Lz77State : std::uint8_t
{
    Main = 0U,
    MatchOffset = 4U,
    LiteralTail = 8U,
    MatchLength = 12U,
    LiteralLength = 16U,
};

enum class StepOutcome : std::uint8_t
{
    Continue,
    Yield,
    End,
};

struct Lz77Context
{
    std::uint8_t* dest = nullptr;
    const std::uint8_t* match = nullptr;
    std::uint32_t src_offset = 0U;
    Lz77State state = Lz77State::Main;
    std::uint32_t pending = 0U;
};

static_assert(sizeof(Lz77Context) <= kLz77ContextSlotBytes);

std::uint8_t* ContextSlot() noexcept
{
    const std::span<std::uint8_t> area_height =
        psx::ActiveArenas()->Region(psx::ArenaId::AreaHeight);
    return area_height.data() + kLz77ContextOffset;
}

Lz77Context LoadContext() noexcept
{
    Lz77Context ctx{};
    std::memcpy(&ctx, ContextSlot(), sizeof(ctx));
    return ctx;
}

void StoreContext(const Lz77Context& ctx) noexcept
{
    std::memcpy(ContextSlot(), &ctx, sizeof(ctx));
}

std::uint8_t* CopyForward(std::uint8_t* dest, const std::uint8_t* src, std::uint32_t count) noexcept
{
    for (std::uint32_t i = 0; i < count; ++i)
    {
        *dest++ = *src++;
    }
    return dest;
}

bool RunLiteral(Lz77Context& ctx, std::uint8_t*& dest, const std::uint8_t*& src,
                const std::uint8_t* limit, std::uint32_t len) noexcept
{
    const auto avail = static_cast<std::uint32_t>(limit - src);
    if (len > avail)
    {
        ctx.pending = len - avail;
        if (avail > 0U)
        {
            dest = CopyForward(dest, src, avail);
        }
        ctx.dest = dest;
        ctx.state = Lz77State::LiteralTail;
        return true;
    }
    dest = CopyForward(dest, src, len);
    src += len;
    ctx.state = Lz77State::Main;
    return false;
}

bool RunMatchFromCtrl(Lz77Context& ctx, std::uint8_t*& dest, const std::uint8_t*& src,
                      const std::uint8_t* limit, std::uint32_t ctrl) noexcept
{
    const std::uint32_t dist =
        kMatchWindowSize - (((ctrl & kControlMatchDistMask) << kMatchDistShift) | *src++);
    const std::uint8_t* const match = dest - dist;
    std::uint32_t len = ctrl & kControlMatchLenMask;
    if (len == kLongMatchSentinel)
    {
        if (src == limit)
        {
            ctx.match = match;
            ctx.dest = dest;
            ctx.state = Lz77State::MatchLength;
            return true;
        }
        len += *src++;
    }
    dest = CopyForward(dest, match, len + kMatchMinLen);
    return false;
}

bool ResumePendingState(Lz77Context& ctx, std::uint8_t*& dest, const std::uint8_t*& src,
                        const std::uint8_t* window, const std::uint8_t* limit) noexcept
{
    switch (ctx.state)
    {
    case Lz77State::MatchOffset:
        src = window;
        return RunMatchFromCtrl(ctx, dest, src, limit, ctx.pending);
    case Lz77State::LiteralTail:
        src = window;
        dest = CopyForward(dest, src, ctx.pending);
        src += ctx.pending;
        ctx.state = Lz77State::Main;
        return false;
    case Lz77State::MatchLength:
    {
        src = window;
        const std::uint32_t len = kLongMatchSentinel + *src++;
        dest = CopyForward(dest, ctx.match, len + kMatchMinLen);
        return false;
    }
    case Lz77State::LiteralLength:
    {
        src = window;
        const std::uint32_t len = kLongLiteralSentinel + *src++;
        return RunLiteral(ctx, dest, src, limit, len);
    }
    case Lz77State::Main:
        return false;
    }
    return false;
}

StepOutcome DecodeLiteralToken(Lz77Context& ctx, std::uint8_t*& dest, const std::uint8_t*& src,
                               const std::uint8_t* limit, std::uint32_t ctrl) noexcept
{
    if (ctrl == kControlEnd)
    {
        ctx.dest = dest;
        ctx.state = Lz77State::Main;
        return StepOutcome::End;
    }
    std::uint32_t len = kLiteralBase - (ctrl & kControlLiteralLenMask);
    if (len == kLongLiteralSentinel)
    {
        if (src == limit)
        {
            ctx.dest = dest;
            ctx.state = Lz77State::LiteralLength;
            return StepOutcome::Yield;
        }
        len += *src++;
    }
    return RunLiteral(ctx, dest, src, limit, len) ? StepOutcome::Yield : StepOutcome::Continue;
}

StepOutcome DecodeMatchToken(Lz77Context& ctx, std::uint8_t*& dest, const std::uint8_t*& src,
                             const std::uint8_t* limit, std::uint32_t ctrl) noexcept
{
    if (src == limit)
    {
        ctx.pending = ctrl;
        ctx.dest = dest;
        ctx.state = Lz77State::MatchOffset;
        return StepOutcome::Yield;
    }
    return RunMatchFromCtrl(ctx, dest, src, limit, ctrl) ? StepOutcome::Yield
                                                         : StepOutcome::Continue;
}

} // namespace

namespace bof3
{

void ResetLz77Decoder() noexcept
{
    std::memset(ContextSlot(), 0, kLz77ContextSlotBytes);
}

} // namespace bof3

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void LZ77_DecodeBegin(std::uint8_t* dest)
    {
        const Lz77Context ctx{
            .dest = dest,
            .match = nullptr,
            .src_offset = kLz77HeaderSize,
            .state = Lz77State::Main,
            .pending = 0U,
        };
        StoreContext(ctx);
    }

    std::int32_t LZ77_DecodeStep(void)
    {
        Lz77Context ctx = LoadContext();
        const std::span<const std::uint8_t> sp = psx::ActiveArenas()->Scratchpad();
        const std::uint8_t* const window = sp.data();
        const std::uint8_t* const limit = window + sp.size();

        std::uint8_t* dest = ctx.dest;
        const std::uint8_t* src = window + ctx.src_offset;

        if (ResumePendingState(ctx, dest, src, window, limit))
        {
            StoreContext(ctx);
            return 0;
        }

        while (src != limit)
        {
            const std::uint32_t ctrl = *src++;
            const StepOutcome outcome = (ctrl & kControlLiteralFlag) != 0U
                                            ? DecodeLiteralToken(ctx, dest, src, limit, ctrl)
                                            : DecodeMatchToken(ctx, dest, src, limit, ctrl);
            if (outcome != StepOutcome::Continue)
            {
                StoreContext(ctx);
                return outcome == StepOutcome::End ? kDecodeEndResult : 0;
            }
        }

        ctx.dest = dest;
        ctx.state = Lz77State::Main;
        ctx.src_offset = 0U;
        StoreContext(ctx);
        return 0;
    }

} // extern "C"
// NOLINTEND(readability-identifier-naming)
