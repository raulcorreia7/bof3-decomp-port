#include "psx/pad_bits.h"

#include "core/log.h"
#include "engine/keybindings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{

constexpr int kDecimalBase = 10;
constexpr std::uint16_t kAllButtons = std::numeric_limits<std::uint16_t>::max();

bool ParseExact(std::string_view text, auto& value, int base)
{
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value, base);
    return ec == std::errc{} && ptr == end;
}

using Words = std::span<const std::string>;

struct RouteParser
{
    InputScript& script;
    std::size_t line = 0;
    std::string error;

    bool Fail(std::string message)
    {
        error = std::move(message);
        return false;
    }

    bool Add(RouteStatement statement)
    {
        statement.line = line;
        statement.step = script.steps.size() - 1;
        script.statements.push_back(statement);
        return true;
    }

    bool Buttons(Words& words, std::uint16_t& mask)
    {
        mask = 0;
        while (!words.empty())
        {
            const std::string_view word = words.front();
            std::uint16_t bit = word == "all" ? kAllButtons : std::uint16_t{0};
            for (std::size_t i = 0; i < kPadButtonCount && bit == 0; ++i)
            {
                const auto button = static_cast<PadButton>(i);
                bit = PadButtonName(button) == word
                          ? psx::PadBit::FromPsyqMask(static_cast<std::uint16_t>(1U << i))
                          : std::uint16_t{0};
            }
            if (bit == 0)
            {
                break;
            }
            mask = static_cast<std::uint16_t>(mask | bit);
            words = words.subspan(1);
        }
        return mask != 0 || Fail("expected a button name");
    }

    bool Number(Words& words, std::int64_t& value)
    {
        if (words.empty() || !ParseExact(words.front(), value, kDecimalBase) || value < 0)
        {
            return Fail("expected a number");
        }
        words = words.subspan(1);
        return true;
    }

    static bool Keyword(Words& words, std::string_view keyword)
    {
        if (words.empty() || words.front() != keyword)
        {
            return false;
        }
        words = words.subspan(1);
        return true;
    }

    bool Event(Words& words, RouteStatement& out)
    {
        const bool image = Keyword(words, "image");
        if (!image && !Keyword(words, "display"))
        {
            return Fail("expected image or display");
        }
        if (words.empty())
        {
            return Fail("expected an event name");
        }
        script.events.push_back((image ? "image:" : "display:") + words.front());
        out.event = script.events.size();
        words = words.subspan(1);
        return true;
    }

    bool Timeout(Words& words, RouteStatement& out)
    {
        return !Keyword(words, "timeout") || Number(words, out.timeout);
    }

    bool End(Words words) { return words.empty() || Fail("unexpected \"" + words.front() + "\""); }

    bool ParseWait(Words words)
    {
        RouteStatement s{.op = RouteOp::WaitEvent};
        Keyword(words, "until");
        if (Keyword(words, "vblanks"))
        {
            s.op = RouteOp::WaitVBlanks;
            return Number(words, s.amount) && End(words) && Add(s);
        }
        return Event(words, s) && Timeout(words, s) && End(words) && Add(s);
    }

    bool ParsePress(Words words)
    {
        RouteStatement s{.op = RouteOp::Press};
        if (!Buttons(words, s.mask))
        {
            return false;
        }
        if (words.empty())
        {
            return Add(s);
        }
        s.op = RouteOp::Every;
        if (!Keyword(words, "every") || !Number(words, s.period) || s.period < kTapVBlanks)
        {
            return Fail("expected \"every\" with a period of at least 8");
        }
        if (Keyword(words, "for"))
        {
            return Number(words, s.amount) && End(words) && Add(s);
        }
        if (!Keyword(words, "until"))
        {
            return Fail(R"(expected "for N" or "until image NAME")");
        }
        return Event(words, s) && Timeout(words, s) && End(words) && Add(s);
    }

    bool ParseRelease(Words words)
    {
        RouteStatement s{.op = RouteOp::Release};
        return Buttons(words, s.mask) && End(words) && Add(s);
    }

    bool ParseHold(Words words)
    {
        RouteStatement s{.op = RouteOp::Hold};
        return Buttons(words, s.mask) && (Keyword(words, "for") || Fail("expected \"for\"")) &&
               Number(words, s.amount) && End(words) && Add(s);
    }

    bool ParseTap(Words words)
    {
        RouteStatement s{.op = RouteOp::Hold, .amount = kTapVBlanks};
        return Buttons(words, s.mask) && End(words) && Add(s);
    }

    bool ParseWalk(Words words)
    {
        RouteStatement s{.op = RouteOp::Walk};
        if (!Buttons(words, s.mask))
        {
            return false;
        }
        if (Keyword(words, "for"))
        {
            return Number(words, s.amount) && End(words) && Add(s);
        }
        if (!Keyword(words, "until"))
        {
            return Fail(R"(expected "for N" or "until image NAME")");
        }
        return Event(words, s) && Timeout(words, s) && End(words) && Add(s);
    }

    bool ParseStep(Words words)
    {
        std::string name;
        for (const std::string& word : words)
        {
            name += (name.empty() ? "" : " ") + word;
        }
        std::erase(name, '"');
        script.steps.push_back(name);
        return !name.empty() || Fail("expected a step name");
    }

    bool ParseAt(Words words);
};

struct RouteVerb
{
    std::string_view word;
    bool (RouteParser::*parse)(Words);
};

constexpr std::array<RouteVerb, 8> kRouteVerbs = {{
    {"at", &RouteParser::ParseAt},
    {"wait", &RouteParser::ParseWait},
    {"press", &RouteParser::ParsePress},
    {"release", &RouteParser::ParseRelease},
    {"hold", &RouteParser::ParseHold},
    {"tap", &RouteParser::ParseTap},
    {"walk", &RouteParser::ParseWalk},
    {"step", &RouteParser::ParseStep},
}};

bool RouteParser::ParseAt(Words words)
{
    RouteStatement wait{.op = RouteOp::WaitAt};
    if (!Number(words, wait.amount))
    {
        return false;
    }
    Add(wait);
    for (const RouteVerb& verb : kRouteVerbs)
    {
        if (!words.empty() && words.front() == verb.word && verb.word != "at")
        {
            return (this->*verb.parse)(words.subspan(1));
        }
    }
    return Fail("expected a statement after the time");
}

struct RouteCursor
{
    std::uint16_t held = 0;
    std::int64_t now = 0;
    std::optional<std::uint16_t> result;
};

void FailRoute(const InputScript& script, const RouteStatement& s, std::string_view what)
{
    if (!script.failed)
    {
        script.failed = true;
        core::Log::Error("input", R"(route failed at line {} (step "{}"): {})", s.line,
                         script.steps[s.step], what);
    }
}

std::uint16_t WithMask(const RouteCursor& cursor, const RouteStatement& s)
{
    return static_cast<std::uint16_t>(cursor.held | s.mask);
}

void StepHold(RouteCursor& cursor, const RouteStatement& s, std::int64_t vblank)
{
    if (vblank < cursor.now + s.amount)
    {
        cursor.result = WithMask(cursor, s);
        return;
    }
    cursor.now += s.amount;
}

void StepWaitEvent(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
                   std::int64_t vblank, std::optional<std::int64_t> at)
{
    const std::int64_t limit = cursor.now + s.timeout;
    const bool expired = s.timeout > 0 && vblank > limit;
    if (!at && !expired)
    {
        cursor.result = cursor.held;
        return;
    }
    if (!at || (s.timeout > 0 && *at > limit))
    {
        FailRoute(script, s, std::format("the event did not happen within {} VBlanks", s.timeout));
        cursor.result = cursor.held;
        return;
    }
    cursor.now = std::max(cursor.now, *at);
}

void StepEveryFor(RouteCursor& cursor, const RouteStatement& s, std::int64_t vblank)
{
    const std::int64_t taps =
        s.amount < kTapVBlanks ? 0 : ((s.amount - kTapVBlanks) / s.period) + 1;
    const std::int64_t k = std::min(taps - 1, (vblank - cursor.now) / s.period);
    if (k >= 0 && vblank < cursor.now + k * s.period + kTapVBlanks)
    {
        cursor.result = WithMask(cursor, s);
        return;
    }
    cursor.now += s.amount;
}

void StepEveryUntil(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
                    std::int64_t vblank, std::optional<std::int64_t> at)
{
    for (std::int64_t tick = cursor.now; tick <= vblank; tick += s.period)
    {
        if (at && *at <= tick)
        {
            cursor.now = tick;
            return;
        }
        if (s.timeout > 0 && tick - cursor.now >= s.timeout)
        {
            FailRoute(script, s,
                      std::format("the event did not happen within {} VBlanks", s.timeout));
            break;
        }
        if (vblank < tick + kTapVBlanks)
        {
            cursor.result = WithMask(cursor, s);
            return;
        }
    }
    cursor.result = cursor.held;
}

constexpr std::array<std::uint16_t, 8> kWalkCompassMasks = {
    psx::PadBit::kUp,    static_cast<std::uint16_t>(psx::PadBit::kUp | psx::PadBit::kRight),
    psx::PadBit::kRight, static_cast<std::uint16_t>(psx::PadBit::kDown | psx::PadBit::kRight),
    psx::PadBit::kDown,  static_cast<std::uint16_t>(psx::PadBit::kDown | psx::PadBit::kLeft),
    psx::PadBit::kLeft,  static_cast<std::uint16_t>(psx::PadBit::kUp | psx::PadBit::kLeft),
};
constexpr std::uint16_t kWalkDirBits = static_cast<std::uint16_t>(
    psx::PadBit::kUp | psx::PadBit::kRight | psx::PadBit::kDown | psx::PadBit::kLeft);
constexpr std::array<int, 5> kWalkProbeOffsets = {0, 1, -1, 2, -2};
constexpr std::int64_t kWalkCheckInterval = 24;
constexpr std::int64_t kWalkNudgeVBlanks = 28;
constexpr std::int32_t kWalkMinMoveFixed = 0x2000;

std::uint16_t ResolveWalkMask(const InputScript& script, const RouteStatement& s,
                              std::int64_t vblank, PartyPosFn party_pos)
{
    const auto base_dir = static_cast<std::uint16_t>(s.mask & kWalkDirBits);
    const auto extra = static_cast<std::uint16_t>(s.mask & ~kWalkDirBits);
    const auto* const it = std::ranges::find(kWalkCompassMasks, base_dir);
    if (it == kWalkCompassMasks.end() || party_pos == nullptr)
    {
        return s.mask;
    }
    const int base_idx = static_cast<int>(it - kWalkCompassMasks.begin());
    WalkNavState& nav = script.walk;
    std::int32_t x = 0;
    std::int32_t y = 0;
    if (party_pos(x, y))
    {
        if (nav.active_line != s.line || nav.last_check_vblank < 0 ||
            vblank < nav.last_check_vblank)
        {
            nav = WalkNavState{.active_line = s.line,
                               .last_check_vblank = vblank,
                               .nudge_until_vblank = -1,
                               .last_x = x,
                               .last_y = y,
                               .probe_index = 0};
        }
        else if (vblank - nav.last_check_vblank >= kWalkCheckInterval)
        {
            const std::int64_t dx =
                std::abs(static_cast<std::int64_t>(x) - static_cast<std::int64_t>(nav.last_x));
            const std::int64_t dy =
                std::abs(static_cast<std::int64_t>(y) - static_cast<std::int64_t>(nav.last_y));
            if (dx + dy < kWalkMinMoveFixed)
            {
                const int probe_count = static_cast<int>(kWalkProbeOffsets.size()) - 1;
                nav.probe_index = (nav.probe_index % probe_count) + 1;
                nav.nudge_until_vblank = vblank + kWalkNudgeVBlanks;
            }
            else if (nav.probe_index != 0 && vblank >= nav.nudge_until_vblank)
            {
                nav.probe_index = 0;
            }
            nav.last_x = x;
            nav.last_y = y;
            nav.last_check_vblank = vblank;
        }
    }
    const int dir_count = static_cast<int>(kWalkCompassMasks.size());
    const int offset = kWalkProbeOffsets[static_cast<std::size_t>(nav.probe_index)];
    const int idx = ((base_idx + offset) % dir_count + dir_count) % dir_count;
    return static_cast<std::uint16_t>(kWalkCompassMasks[static_cast<std::size_t>(idx)] | extra);
}

void StepWalk(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
              std::int64_t vblank, std::optional<std::int64_t> at, PartyPosFn party_pos)
{
    if (s.event == 0)
    {
        if (vblank < cursor.now + s.amount)
        {
            cursor.result = static_cast<std::uint16_t>(
                cursor.held | ResolveWalkMask(script, s, vblank, party_pos));
            return;
        }
        cursor.now += s.amount;
        return;
    }
    if (at && *at <= vblank)
    {
        cursor.now = std::max(cursor.now, *at);
        return;
    }
    if (s.timeout > 0 && vblank - cursor.now >= s.timeout)
    {
        FailRoute(script, s, std::format("the event did not happen within {} VBlanks", s.timeout));
        cursor.result = cursor.held;
        return;
    }
    cursor.result =
        static_cast<std::uint16_t>(cursor.held | ResolveWalkMask(script, s, vblank, party_pos));
}

void Step(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
          std::int64_t vblank, EventVBlankFn event_vblank, const void* event_user,
          PartyPosFn party_pos)
{
    std::optional<std::int64_t> at;
    if (s.event != 0 && event_vblank != nullptr)
    {
        at = event_vblank(script.events[s.event - 1], event_user);
    }
    switch (s.op)
    {
    case RouteOp::Press:
        cursor.held = static_cast<std::uint16_t>(cursor.held | s.mask);
        break;
    case RouteOp::Release:
        cursor.held = static_cast<std::uint16_t>(cursor.held & ~s.mask);
        break;
    case RouteOp::Hold:
        StepHold(cursor, s, vblank);
        break;
    case RouteOp::WaitVBlanks:
        cursor.now += s.amount;
        break;
    case RouteOp::WaitAt:
        cursor.now = s.amount;
        break;
    case RouteOp::WaitEvent:
        StepWaitEvent(script, cursor, s, vblank, at);
        break;
    case RouteOp::Every:
        if (s.event == 0)
        {
            StepEveryFor(cursor, s, vblank);
        }
        else
        {
            StepEveryUntil(script, cursor, s, vblank, at);
        }
        break;
    case RouteOp::Walk:
        StepWalk(script, cursor, s, vblank, at, party_pos);
        break;
    }
}

}

bool ParseInputScript(std::string_view text, InputScript& out, std::string& error)
{
    out = InputScript{};
    RouteParser parser{.script = out, .line = 0, .error = {}};
    std::istringstream lines{std::string(text)};
    std::string raw;
    while (std::getline(lines, raw))
    {
        ++parser.line;
        raw.resize(std::min(raw.find('#'), raw.size()));
        std::istringstream tokens(raw);
        std::vector<std::string> words{std::istream_iterator<std::string>(tokens),
                                       std::istream_iterator<std::string>()};
        if (words.empty())
        {
            continue;
        }
        const auto* const verb = std::ranges::find(kRouteVerbs, words.front(), &RouteVerb::word);
        const bool ok = verb != kRouteVerbs.end()
                            ? (parser.*verb->parse)(Words(words).subspan(1))
                            : parser.Fail("unknown statement \"" + words.front() + "\"");
        if (!ok)
        {
            error = "line " + std::to_string(parser.line) + ": " + parser.error;
            return false;
        }
    }
    return true;
}

std::uint16_t SampleInputScript(const InputScript& script, std::int64_t vblank,
                                EventVBlankFn event_vblank, const void* event_user,
                                PartyPosFn party_pos)
{
    RouteCursor cursor;
    for (const RouteStatement& s : script.statements)
    {
        if (cursor.now > vblank)
        {
            break;
        }
        Step(script, cursor, s, vblank, event_vblank, event_user, party_pos);
        if (cursor.result)
        {
            return *cursor.result;
        }
    }
    return cursor.held;
}

}
