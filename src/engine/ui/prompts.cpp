#include "engine/ui/prompts.h"

#include "core/strings.h"
#include "engine/keybindings.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/theme.h"
#include "engine/ui/widgets.h"
#include "machine/ui_skin.h"
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::ui
{
namespace
{
constexpr float kRepeatDelaySec = 0.38F;
constexpr float kRepeatStartSec = 0.18F;
constexpr float kRepeatMinSec = 0.04F;
constexpr float kRepeatDecay = 0.82F;
constexpr float kKeycapPadFrac = 0.45F;
constexpr float kKeycapPadTotalFrac = kKeycapPadFrac * 2.0F;
constexpr float kKeycapMinWidthFrac = 1.6F;
constexpr float kKeycapRadiusFrac = 0.25F;
constexpr float kChipHeightFrac = 1.3F;
constexpr float kChipSpacingFrac = 0.2F;
constexpr float kHintGapFrac = 1.4F;
constexpr float kHintLabelGapFrac = 0.4F;
constexpr float kCenterFrac = 0.5F;

constexpr Color32 kNeutral = Rgba32(232U, 234U, 240U, 255U);
constexpr Color32 kKeycapFill = Rgba32(60U, 64U, 74U, 255U);
constexpr Color32 kKeycapBorder = Rgba32(150U, 156U, 170U, 255U);

constexpr char32_t kUtf8Lead3 = 0xE0U;
constexpr char32_t kUtf8Cont = 0x80U;
constexpr char32_t kUtf8Mask = 0x3FU;
constexpr unsigned kUtf8ShiftHigh = 12U;
constexpr unsigned kUtf8ShiftMid = 6U;
constexpr char32_t kCross = 0x21E3;
constexpr char32_t kCircle = 0x21E2;
constexpr char32_t kSquare = 0x21E0;
constexpr char32_t kTriangle = 0x21E1;
constexpr char32_t kB = 0x21D2;
constexpr char32_t kX = 0x21D0;
constexpr char32_t kY = 0x21D1;
constexpr char32_t kDpadup = 0x219F;
constexpr char32_t kDpaddown = 0x21A1;
constexpr char32_t kDpadleft = 0x219E;
constexpr char32_t kDpadright = 0x21A0;
constexpr char32_t kLeftstick = 0x21BA;
constexpr char32_t kRightstick = 0x21BB;
constexpr char32_t kGuide = 0x21F9;
constexpr char32_t kLeftstickup = 0x21BE;
constexpr char32_t kLeftstickdown = 0x21C2;
constexpr char32_t kLeftstickleft = 0x21BC;
constexpr char32_t kLeftstickright = 0x21C0;
constexpr char32_t kRightstickup = 0x21BF;
constexpr char32_t kRightstickdown = 0x21C3;
constexpr char32_t kRightstickleft = 0x21BD;
constexpr char32_t kRightstickright = 0x21C1;
constexpr char32_t kGlyphDefaultFace = 0x21D3;
constexpr char32_t kGlyphDefaultPlain = 0x21CE;
constexpr char32_t kArrowUp = 0x2191;
constexpr char32_t kArrowDown = 0x2193;
constexpr char32_t kArrowLeft = 0x2190;
constexpr char32_t kArrowRight = 0x2192;

std::string Utf8(char32_t cp)
{
    std::string out;
    out += static_cast<char>(kUtf8Lead3 | (cp >> kUtf8ShiftHigh));
    out += static_cast<char>(kUtf8Cont | ((cp >> kUtf8ShiftMid) & kUtf8Mask));
    out += static_cast<char>(kUtf8Cont | (cp & kUtf8Mask));
    return out;
}

struct Face
{
    char32_t glyph;
    Color32 color;
};

Face FaceFor(SDL_GamepadButtonLabel label, bool xbox)
{
    constexpr Color32 kBlue = Rgba32(110U, 168U, 232U, 255U);
    constexpr Color32 kRed = Rgba32(240U, 92U, 96U, 255U);
    constexpr Color32 kPink = Rgba32(228U, 132U, 196U, 255U);
    constexpr Color32 kGreen = Rgba32(92U, 204U, 152U, 255U);
    constexpr Color32 kXGreen = Rgba32(108U, 192U, 72U, 255U);
    constexpr Color32 kXYellow = Rgba32(244U, 200U, 52U, 255U);
    switch (label)
    {
    case SDL_GAMEPAD_BUTTON_LABEL_CROSS:
        return {kCross, kBlue};
    case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE:
        return {kCircle, kRed};
    case SDL_GAMEPAD_BUTTON_LABEL_SQUARE:
        return {kSquare, kPink};
    case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE:
        return {kTriangle, kGreen};
    case SDL_GAMEPAD_BUTTON_LABEL_B:
        return {kB, xbox ? kRed : kNeutral};
    case SDL_GAMEPAD_BUTTON_LABEL_X:
        return {kX, xbox ? kBlue : kNeutral};
    case SDL_GAMEPAD_BUTTON_LABEL_Y:
        return {kY, xbox ? kXYellow : kNeutral};
    default:
        return {kGlyphDefaultFace, xbox ? kXGreen : kNeutral};
    }
}

struct FamilyGlyphs
{
    char32_t left_shoulder;
    char32_t right_shoulder;
    char32_t left_trigger;
    char32_t right_trigger;
    char32_t start;
    char32_t select;
};

constexpr FamilyGlyphs kPlayStation = {0x21B0, 0x21B1, 0x21B2, 0x21B3, 0x21E8, 0x21E6};
constexpr FamilyGlyphs kXbox = {0x2198, 0x2199, 0x2196, 0x2197, 0x21FB, 0x21FA};
constexpr FamilyGlyphs kSwitch = {0x219C, 0x219D, 0x219A, 0x219B, 0x21FE, 0x21FD};

const FamilyGlyphs& Family(Device d)
{
    if (d == Device::PlayStation)
    {
        return kPlayStation;
    }
    if (d == Device::Switch)
    {
        return kSwitch;
    }
    return kXbox;
}

SDL_GamepadButton FaceButton(PadToken t)
{
    switch (t)
    {
    case PadToken::East:
        return SDL_GAMEPAD_BUTTON_EAST;
    case PadToken::West:
        return SDL_GAMEPAD_BUTTON_WEST;
    case PadToken::North:
        return SDL_GAMEPAD_BUTTON_NORTH;
    default:
        return SDL_GAMEPAD_BUTTON_SOUTH;
    }
}

char32_t PlainGlyph(PadToken t)
{
    switch (t)
    {
    case PadToken::DpadUp:
        return kDpadup;
    case PadToken::DpadDown:
        return kDpaddown;
    case PadToken::DpadLeft:
        return kDpadleft;
    case PadToken::DpadRight:
        return kDpadright;
    case PadToken::LeftStick:
        return kLeftstick;
    case PadToken::RightStick:
        return kRightstick;
    case PadToken::Guide:
        return kGuide;
    case PadToken::LeftStickUp:
        return kLeftstickup;
    case PadToken::LeftStickDown:
        return kLeftstickdown;
    case PadToken::LeftStickLeft:
        return kLeftstickleft;
    case PadToken::LeftStickRight:
        return kLeftstickright;
    case PadToken::RightStickUp:
        return kRightstickup;
    case PadToken::RightStickDown:
        return kRightstickdown;
    case PadToken::RightStickLeft:
        return kRightstickleft;
    case PadToken::RightStickRight:
        return kRightstickright;
    default:
        return kGlyphDefaultPlain;
    }
}

bool KeyDown(const bool* keys, int count, SDL_Scancode sc)
{
    const auto i = static_cast<int>(sc);
    return sc != SDL_SCANCODE_UNKNOWN && i >= 0 && i < count && keys[i];
}

std::string KeyLabel(std::string_view name)
{
    const std::string lower = core::LowerAscii(name);
    if (lower == "return")
    {
        return "Enter";
    }
    if (lower == "up")
    {
        return Utf8(kArrowUp);
    }
    if (lower == "down")
    {
        return Utf8(kArrowDown);
    }
    if (lower == "left")
    {
        return Utf8(kArrowLeft);
    }
    if (lower == "right")
    {
        return Utf8(kArrowRight);
    }
    return std::string(name);
}

std::string ScancodeLabel(SDL_Scancode sc)
{
    const char* n = SDL_GetScancodeName(sc);
    return KeyLabel(n != nullptr ? n : "");
}

NavMask SampleStick(const PadDeviceState& pad, float deadzone)
{
    const float ax = std::fabs(pad.left_x);
    const float ay = std::fabs(pad.left_y);
    if (std::max(ax, ay) < deadzone)
    {
        return 0;
    }
    if (ax >= ay)
    {
        return pad.left_x < 0.0F ? Bit(NavKey::Left) : Bit(NavKey::Right);
    }
    return pad.left_y < 0.0F ? Bit(NavKey::Up) : Bit(NavKey::Down);
}

NavMask CancelOpposites(NavMask held)
{
    for (const auto [a, b] :
         {std::pair{NavKey::Up, NavKey::Down}, std::pair{NavKey::Left, NavKey::Right}})
    {
        if ((held & Bit(a)) != 0U && (held & Bit(b)) != 0U)
        {
            held = static_cast<NavMask>(held & ~(Bit(a) | Bit(b)));
        }
    }
    return held;
}
}

NavMask SampleNav(const PadDeviceState& pad, const bool* keys, int key_count, float deadzone)
{
    NavMask held = 0;
    for (std::size_t i = 0; i < kNavKeyCount; ++i)
    {
        const NavBinding& b = kNavBindings[i];
        if (pad.buttons[static_cast<std::size_t>(b.pad)] || KeyDown(keys, key_count, b.key) ||
            KeyDown(keys, key_count, b.alt))
        {
            held = static_cast<NavMask>(held | (1U << i));
        }
    }
    held = static_cast<NavMask>(held | SampleStick(pad, deadzone));
    return CancelOpposites(held);
}

void NavInput::Rearm(NavMask held)
{
    m_blocked = held;
    m_prev = held;
    m_timer.fill(0.0F);
    m_repeats.fill(0);
}

NavMask NavInput::Update(NavMask held, float dt)
{
    m_blocked = static_cast<NavMask>(m_blocked & held);
    const auto live = static_cast<NavMask>(held & ~m_blocked);
    auto fired = static_cast<NavMask>(live & ~m_prev);
    for (std::size_t i = 0; i < m_timer.size(); ++i)
    {
        const auto bit = static_cast<NavMask>(1U << i);
        if ((fired & bit) != 0U)
        {
            m_timer[i] = kRepeatDelaySec;
            m_repeats[i] = 0;
        }
        else if ((live & bit) != 0U)
        {
            m_timer[i] -= dt;
            if (m_timer[i] <= 0.0F)
            {
                fired = static_cast<NavMask>(fired | bit);
                m_timer[i] += std::max(
                    kRepeatMinSec,
                    kRepeatStartSec * std::pow(kRepeatDecay, static_cast<float>(++m_repeats[i])));
            }
        }
    }
    m_prev = live;
    return fired;
}

SDL_GamepadType RepresentativeType(Device device)
{
    switch (device)
    {
    case Device::PlayStation:
        return SDL_GAMEPAD_TYPE_PS5;
    case Device::Switch:
        return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO;
    default:
        return SDL_GAMEPAD_TYPE_XBOXONE;
    }
}

Chip KeyChip(std::string_view name)
{
    return Chip{KeyLabel(name), kNeutral, true};
}

int PsFaceSkinIndex(Device device, PadToken token)
{
    if (device != Device::PlayStation)
    {
        return -1;
    }
    constexpr int kPsCircle = 0;
    constexpr int kPsCross = 1;
    constexpr int kPsTriangle = 2;
    constexpr int kPsSquare = 3;
    switch (token)
    {
    case PadToken::East:
        return kPsCircle;
    case PadToken::South:
        return kPsCross;
    case PadToken::North:
        return kPsTriangle;
    default:
        return kPsSquare;
    }
}

Chip PadChip(Device device, PadToken token)
{
    const FamilyGlyphs& fam = Family(device);
    switch (token)
    {
    case PadToken::South:
    case PadToken::East:
    case PadToken::West:
    case PadToken::North:
    {
        const auto label =
            SDL_GetGamepadButtonLabelForType(RepresentativeType(device), FaceButton(token));
        const Face f = FaceFor(label, device == Device::Xbox);
        return Chip{Utf8(f.glyph), f.color, false, PsFaceSkinIndex(device, token)};
    }
    case PadToken::LeftShoulder:
        return Chip{Utf8(fam.left_shoulder), kNeutral, false};
    case PadToken::RightShoulder:
        return Chip{Utf8(fam.right_shoulder), kNeutral, false};
    case PadToken::LeftTrigger:
        return Chip{Utf8(fam.left_trigger), kNeutral, false};
    case PadToken::RightTrigger:
        return Chip{Utf8(fam.right_trigger), kNeutral, false};
    case PadToken::Start:
        return Chip{Utf8(fam.start), kNeutral, false};
    case PadToken::Back:
        return Chip{Utf8(fam.select), kNeutral, false};
    default:
        return Chip{Utf8(PlainGlyph(token)), kNeutral, false};
    }
}

std::vector<Chip> NavChips(NavKey key, Device device)
{
    const NavBinding& b = kNavBindings[static_cast<std::size_t>(key)];
    if (device == Device::Keyboard)
    {
        return {Chip{ScancodeLabel(b.key), kNeutral, true}};
    }
    return {PadChip(device, b.pad)};
}

std::vector<Chip> SpecChips(std::string_view spec, Device device)
{
    std::vector<Chip> out;
    for (const std::string_view part : core::SplitTrimmed(spec, '+', false))
    {
        out.push_back(device == Device::Keyboard ? KeyChip(part)
                                                 : PadChip(device, ParsePadToken(part)));
    }
    return out;
}

std::vector<Chip> BindingChips(const Keybindings& bindings, InputAction action, Device device)
{
    const auto idx = static_cast<std::size_t>(action);
    const auto& list = device == Device::Keyboard ? bindings.keys[idx] : bindings.pad[idx];
    return list.empty() ? std::vector<Chip>{} : SpecChips(list.front(), device);
}

std::vector<Chip> HintChips(const HintSpec& hint, const Keybindings& bindings, Device device)
{
    std::vector<Chip> out;
    for (const NavKey k : hint.nav)
    {
        if (k != NavKey::Count)
        {
            const auto c = NavChips(k, device);
            out.insert(out.end(), c.begin(), c.end());
        }
    }
    if (hint.action != InputAction::Count)
    {
        out = BindingChips(bindings, hint.action, device);
    }
    if (hint.literal != nullptr && device == Device::Keyboard)
    {
        out.push_back(KeyChip(hint.literal));
    }
    return out;
}

float ChipsWidth(const Canvas& c, std::span<const Chip> chips, float size)
{
    float w = 0.0F;
    const float spacing = size * kChipSpacingFrac;
    for (const Chip& chip : chips)
    {
        const float tw = c.Measure(chip.text, size, true).x;
        w += chip.keycap ? std::max(tw + (size * kKeycapPadTotalFrac), size * kKeycapMinWidthFrac)
                         : tw;
        w += spacing;
    }
    return std::max(0.0F, w - spacing);
}

float DrawChips(const Canvas& c, Vec2 pos, float size, std::span<const Chip> chips,
                const theme::UiTheme* ui_theme)
{
    float x = pos.x;
    const float chip_h = size * kChipHeightFrac;
    const float radius = size * kKeycapRadiusFrac;
    const float spacing = size * kChipSpacingFrac;
    for (const Chip& chip : chips)
    {
        const Vec2 t = c.Measure(chip.text, size, true);
        if (chip.keycap)
        {
            const float w =
                std::max(t.x + (size * kKeycapPadTotalFrac), size * kKeycapMinWidthFrac);
            const Rect r{x, pos.y, x + w, pos.y + chip_h};
            c.Fill(r, kKeycapFill, radius);
            c.Border(r, kKeycapBorder, 1.0F, radius);
            c.Text(Vec2(x + ((w - t.x) * kCenterFrac), pos.y + ((chip_h - t.y) * kCenterFrac)),
                   size, chip.color, chip.text, true);
            x += w;
        }
        else if (ui_theme != nullptr && ui_theme->HasSkin() && chip.ps_skin_index >= 0 &&
                 static_cast<std::size_t>(chip.ps_skin_index) < ui_theme->ps_buttons.size())
        {
            const machine::SkinUvRect& uv =
                ui_theme->ps_buttons[static_cast<std::size_t>(chip.ps_skin_index)];
            const float gh = ui_theme->HasGameStyle()
                                 ? static_cast<float>(uv.height * GameFontScale(c, size))
                                 : size;
            const float gw =
                ui_theme->HasGameStyle()
                    ? static_cast<float>(uv.width * GameFontScale(c, size))
                    : (gh * static_cast<float>(uv.width) / static_cast<float>(uv.height));
            const float w = std::max(gw, t.x);
            const float gx = std::floor(x + ((w - gw) * kCenterFrac));
            const float gy = std::floor(pos.y + ((chip_h - gh) * kCenterFrac));
            c.Image(ui_theme->skin_tex, Rect{gx, gy, gx + gw, gy + gh}, {uv.u0, uv.v0},
                    {uv.u1, uv.v1});
            x += w;
        }
        else
        {
            c.Text(Vec2(x, pos.y + ((chip_h - t.y) * kCenterFrac)), size, chip.color, chip.text,
                   true);
            x += t.x;
        }
        x += spacing;
    }
    return x - pos.x;
}

void DrawHintLabel(const Canvas& c, Vec2 pos, float row_h, float size, Vec2 lt, Color4 label_col,
                   std::string_view label, const theme::UiTheme* ui_theme)
{
    if (ui_theme != nullptr)
    {
        DrawUiText(c, Vec2(pos.x, pos.y + ((row_h - lt.y) * kCenterFrac)), size, label_col, 1.0F,
                   label, *ui_theme);
        return;
    }
    c.Text(Vec2(pos.x, pos.y + ((row_h - size) * kCenterFrac)), size, Color(label_col), label);
}

Rect DrawHints(const Canvas& c, const Rect& area, float size, std::span<const HintSpec> hints,
               const Keybindings& bindings, Device device, bool draw,
               const theme::UiTheme* ui_theme)
{
    const float gap = size * kHintGapFrac;
    const float label_gap = size * kHintLabelGapFrac;
    float x = area.x0;
    const float row_h = size * kChipHeightFrac;
    const float y = area.y0 + ((area.H() - row_h) * kCenterFrac);
    const Color4 label_col = ui_theme != nullptr ? ui_theme->text_secondary : theme::kTextSecondary;
    for (const HintSpec& h : hints)
    {
        const auto chips = HintChips(h, bindings, device);
        if (chips.empty())
        {
            continue;
        }
        const float cw = ChipsWidth(c, chips, size);
        const Vec2 lt = ui_theme != nullptr ? MeasureUiText(c, h.label, size, *ui_theme)
                                            : c.Measure(h.label, size);
        const float label_x = x + cw + label_gap;
        if (label_x + lt.x > area.x1)
        {
            break;
        }
        if (draw)
        {
            DrawChips(c, Vec2(x, y), size, chips, ui_theme);
            c.Note(ProbeKind::Value, "hint-key", Rect{x, y, x + cw, y + row_h});
            DrawHintLabel(c, Vec2(label_x, y), row_h, size, lt, label_col, h.label, ui_theme);
            c.Note(ProbeKind::Label, "hint-label", Rect{label_x, y, label_x + lt.x, y + row_h});
        }
        x = label_x + lt.x + gap;
    }
    return Rect{area.x0, y, std::max(area.x0, x - gap), y + row_h};
}

}
