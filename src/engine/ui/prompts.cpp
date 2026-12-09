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
#include <array>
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
constexpr float kGameChipPadPx = 6.0F;
constexpr float kGameChipMinPx = 14.0F;

constexpr Color32 kNeutral = Rgba32(232U, 234U, 240U, 255U);
constexpr Color32 kKeycapFill = Rgba32(60U, 64U, 74U, 255U);
constexpr Color32 kKeycapBorder = Rgba32(150U, 156U, 170U, 255U);
constexpr Color32 kBlue = Rgba32(110U, 168U, 232U, 255U);
constexpr Color32 kRed = Rgba32(240U, 92U, 96U, 255U);
constexpr Color32 kPink = Rgba32(228U, 132U, 196U, 255U);
constexpr Color32 kGreen = Rgba32(92U, 204U, 152U, 255U);
constexpr Color32 kXGreen = Rgba32(108U, 192U, 72U, 255U);
constexpr Color32 kXYellow = Rgba32(244U, 200U, 52U, 255U);

constexpr char32_t kUtf8Lead3 = 0xE0U;
constexpr char32_t kUtf8Cont = 0x80U;
constexpr char32_t kUtf8Mask = 0x3FU;
constexpr unsigned kUtf8ShiftHigh = 12U;
constexpr unsigned kUtf8ShiftMid = 6U;
constexpr char32_t kGlyphDefaultFace = 0x21D3;
constexpr char32_t kGlyphDefaultPlain = 0x21CE;

std::string Utf8(char32_t cp)
{
    return {static_cast<char>(kUtf8Lead3 | (cp >> kUtf8ShiftHigh)),
            static_cast<char>(kUtf8Cont | ((cp >> kUtf8ShiftMid) & kUtf8Mask)),
            static_cast<char>(kUtf8Cont | (cp & kUtf8Mask))};
}

struct Face
{
    char32_t glyph;
    Color32 color;
};

Face FaceFor(SDL_GamepadButtonLabel label, bool xbox)
{
    struct Entry
    {
        SDL_GamepadButtonLabel label;
        char32_t glyph;
        Color32 color;
        bool xbox_only;
    };

    static constexpr std::array<Entry, 7> kFaces = {{
        {SDL_GAMEPAD_BUTTON_LABEL_CROSS, 0x21E3, kBlue, false},
        {SDL_GAMEPAD_BUTTON_LABEL_CIRCLE, 0x21E2, kRed, false},
        {SDL_GAMEPAD_BUTTON_LABEL_SQUARE, 0x21E0, kPink, false},
        {SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE, 0x21E1, kGreen, false},
        {SDL_GAMEPAD_BUTTON_LABEL_B, 0x21D2, kRed, true},
        {SDL_GAMEPAD_BUTTON_LABEL_X, 0x21D0, kBlue, true},
        {SDL_GAMEPAD_BUTTON_LABEL_Y, 0x21D1, kXYellow, true},
    }};
    for (const Entry& e : kFaces)
    {
        if (e.label == label)
        {
            return {e.glyph, (!e.xbox_only || xbox) ? e.color : kNeutral};
        }
    }
    return {kGlyphDefaultFace, xbox ? kXGreen : kNeutral};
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

constexpr std::array<FamilyGlyphs, 3> kFamilies = {{
    {0x21B0, 0x21B1, 0x21B2, 0x21B3, 0x21E8, 0x21E6},
    {0x2198, 0x2199, 0x2196, 0x2197, 0x21FB, 0x21FA},
    {0x219C, 0x219D, 0x219A, 0x219B, 0x21FE, 0x21FD},
}};

std::size_t DeviceFamilyIndex(Device d) noexcept
{
    if (d == Device::PlayStation)
    {
        return 0U;
    }
    return d == Device::Switch ? 2U : 1U;
}

struct FaceTokenInfo
{
    PadToken token;
    SDL_GamepadButton button;
    int ps_index;
};

constexpr std::array<FaceTokenInfo, 4> kFaceTokens = {{
    {PadToken::East, SDL_GAMEPAD_BUTTON_EAST, 0},
    {PadToken::South, SDL_GAMEPAD_BUTTON_SOUTH, 1},
    {PadToken::North, SDL_GAMEPAD_BUTTON_NORTH, 2},
    {PadToken::West, SDL_GAMEPAD_BUTTON_WEST, 3},
}};

struct PlainTokenInfo
{
    PadToken token;
    char32_t glyph;
    int symbol_index;
    const char* game_label;
};

constexpr std::array<PlainTokenInfo, 15> kPlainTokens = {{
    {PadToken::DpadUp, 0x219F, 0, ""},
    {PadToken::DpadDown, 0x21A1, 1, ""},
    {PadToken::DpadLeft, 0x219E, 2, ""},
    {PadToken::DpadRight, 0x21A0, 3, ""},
    {PadToken::LeftStick, 0x21BA, -1, "L3"},
    {PadToken::RightStick, 0x21BB, -1, "R3"},
    {PadToken::Guide, 0x21F9, -1, "HOME"},
    {PadToken::LeftStickUp, 0x21BE, -1, "LS"},
    {PadToken::LeftStickDown, 0x21C2, -1, "LS"},
    {PadToken::LeftStickLeft, 0x21BC, -1, "LS"},
    {PadToken::LeftStickRight, 0x21C0, -1, "LS"},
    {PadToken::RightStickUp, 0x21BF, -1, "RS"},
    {PadToken::RightStickDown, 0x21C3, -1, "RS"},
    {PadToken::RightStickLeft, 0x21BD, -1, "RS"},
    {PadToken::RightStickRight, 0x21C1, -1, "RS"},
}};

struct FamilyTokenInfo
{
    PadToken token;
    char32_t FamilyGlyphs::* field;
    const char* game_label;
};

constexpr std::array<FamilyTokenInfo, 6> kFamilyTokens = {{
    {PadToken::LeftShoulder, &FamilyGlyphs::left_shoulder, "L1"},
    {PadToken::RightShoulder, &FamilyGlyphs::right_shoulder, "R1"},
    {PadToken::LeftTrigger, &FamilyGlyphs::left_trigger, "L2"},
    {PadToken::RightTrigger, &FamilyGlyphs::right_trigger, "R2"},
    {PadToken::Start, &FamilyGlyphs::start, "START"},
    {PadToken::Back, &FamilyGlyphs::select, "SELECT"},
}};

bool KeyDown(const bool* keys, int count, SDL_Scancode sc) noexcept
{
    const auto i = static_cast<int>(sc);
    return sc != SDL_SCANCODE_UNKNOWN && i >= 0 && i < count && keys[i];
}

NavMask SampleStick(const PadDeviceState& pad, float deadzone) noexcept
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

NavMask CancelOpposites(NavMask held) noexcept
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

const machine::SkinUvRect* FindSkinGlyph(std::span<const machine::SkinUvRect> table,
                                         int idx) noexcept
{
    if (idx >= 0 && std::cmp_less(idx, table.size()) &&
        table[static_cast<std::size_t>(idx)].Valid())
    {
        return &table[static_cast<std::size_t>(idx)];
    }
    return nullptr;
}

std::string_view GameChipLabel(const Chip& chip) noexcept
{
    return chip.game_label.empty() ? std::string_view(chip.text)
                                   : std::string_view(chip.game_label);
}

float GameChipWidth(const Canvas& c, const Chip& chip, float size, const theme::UiTheme& theme)
{
    const auto sf = static_cast<float>(GameFontScale(c, size));
    if (const machine::SkinUvRect* uv = FindSkinGlyph(theme.ps_buttons, chip.game_ps_index);
        uv != nullptr)
    {
        return static_cast<float>(uv->width) * sf;
    }
    const float pad = sf * kGameChipPadPx;
    const float min_w = sf * kGameChipMinPx;
    if (const machine::SkinUvRect* uv = FindSkinGlyph(theme.font_symbols, chip.game_symbol_index);
        uv != nullptr)
    {
        return std::max((static_cast<float>(uv->width) * sf) + pad, min_w);
    }
    return std::max(MeasureUiText(c, GameChipLabel(chip), size, theme, true).x + pad, min_w);
}

float DrawGameChip(const Canvas& c, Vec2 pos, float chip_h, float size, const Chip& chip,
                   const theme::UiTheme& theme)
{
    const auto sf = static_cast<float>(GameFontScale(c, size));
    const float w = GameChipWidth(c, chip, size, theme);
    if (const machine::SkinUvRect* uv = FindSkinGlyph(theme.ps_buttons, chip.game_ps_index);
        uv != nullptr)
    {
        const float gw = static_cast<float>(uv->width) * sf;
        const float gh = static_cast<float>(uv->height) * sf;
        const float gx = std::floor(pos.x);
        const float gy = std::floor(pos.y + ((chip_h - gh) * kCenterFrac));
        c.Image(theme.skin_tex, {gx, gy, gx + gw, gy + gh}, {uv->u0, uv->v0}, {uv->u1, uv->v1});
        return w;
    }
    const Rect r{std::floor(pos.x), std::floor(pos.y), std::floor(pos.x + w),
                 std::floor(pos.y + chip_h)};
    DrawGameSubBox(c, r, theme, 1.0F, false, false);
    if (const machine::SkinUvRect* uv = FindSkinGlyph(theme.font_symbols, chip.game_symbol_index);
        uv != nullptr)
    {
        const float gw = static_cast<float>(uv->width) * sf;
        const float gh = static_cast<float>(uv->height) * sf;
        const float gx = std::floor(r.x0 + ((r.W() - gw) * kCenterFrac));
        const float gy = std::floor(r.y0 + ((r.H() - gh) * kCenterFrac));
        c.Image(theme.skin_tex, {gx, gy, gx + gw, gy + gh}, {uv->u0, uv->v0}, {uv->u1, uv->v1},
                Color(theme.text_primary));
        return w;
    }
    const std::string_view label = GameChipLabel(chip);
    const Vec2 lt = MeasureUiText(c, label, size, theme, true);
    DrawUiText(c, {r.x0 + ((r.W() - lt.x) * kCenterFrac), r.y0 + ((r.H() - lt.y) * kCenterFrac)},
               size, theme.text_primary, 1.0F, label, theme, true);
    return w;
}

float DrawModernChip(const Canvas& c, Vec2 pos, float chip_h, float size, const Chip& chip,
                     const theme::UiTheme* ui_theme)
{
    const Vec2 t = c.Measure(chip.text, size, true);
    if (chip.keycap)
    {
        const float radius = size * kKeycapRadiusFrac;
        const float w = std::max(t.x + (size * kKeycapPadTotalFrac), size * kKeycapMinWidthFrac);
        const Rect r{pos.x, pos.y, pos.x + w, pos.y + chip_h};
        c.Fill(r, kKeycapFill, radius);
        c.Border(r, kKeycapBorder, 1.0F, radius);
        c.Text({pos.x + ((w - t.x) * kCenterFrac), pos.y + ((chip_h - t.y) * kCenterFrac)}, size,
               chip.color, chip.text, true);
        return w;
    }
    if (ui_theme != nullptr && ui_theme->HasSkin())
    {
        if (const machine::SkinUvRect* uv = FindSkinGlyph(ui_theme->ps_buttons, chip.ps_skin_index);
            uv != nullptr)
        {
            const float gw = size * static_cast<float>(uv->width) / static_cast<float>(uv->height);
            const float w = std::max(gw, t.x);
            const float gx = std::floor(pos.x + ((w - gw) * kCenterFrac));
            const float gy = std::floor(pos.y + ((chip_h - size) * kCenterFrac));
            c.Image(ui_theme->skin_tex, {gx, gy, gx + gw, gy + size}, {uv->u0, uv->v0},
                    {uv->u1, uv->v1});
            return w;
        }
    }
    c.Text({pos.x, pos.y + ((chip_h - t.y) * kCenterFrac)}, size, chip.color, chip.text, true);
    return t.x;
}

void DrawHintLabel(const Canvas& c, Vec2 pos, float row_h, float size, Vec2 lt, Color4 label_col,
                   std::string_view label, const theme::UiTheme* ui_theme)
{
    if (ui_theme != nullptr)
    {
        DrawUiText(c, {pos.x, pos.y + ((row_h - lt.y) * kCenterFrac)}, size, label_col, 1.0F, label,
                   *ui_theme);
        return;
    }
    c.Text({pos.x, pos.y + ((row_h - size) * kCenterFrac)}, size, Color(label_col), label);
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
    return CancelOpposites(static_cast<NavMask>(held | SampleStick(pad, deadzone)));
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
    static constexpr std::array<SDL_GamepadType, 3> kTypes = {
        SDL_GAMEPAD_TYPE_PS5, SDL_GAMEPAD_TYPE_XBOXONE, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO};
    return kTypes[DeviceFamilyIndex(device)];
}

Chip KeyChip(std::string_view name)
{
    struct KeyAlias
    {
        std::string_view lower;
        char32_t glyph;
        int sym;
    };

    static constexpr std::array<KeyAlias, 4> kArrows = {{
        {"up", 0x2191, 0},
        {"down", 0x2193, 1},
        {"left", 0x2190, 2},
        {"right", 0x2192, 3},
    }};
    const std::string lower = core::LowerAscii(name);
    for (const KeyAlias& a : kArrows)
    {
        if (lower == a.lower)
        {
            return Chip{Utf8(a.glyph), kNeutral, true, -1, -1, a.sym, {}};
        }
    }
    const std::string label = lower == "return" ? std::string("Enter") : std::string(name);
    return Chip{label, kNeutral, true, -1, -1, -1, label};
}

Chip PadChip(Device device, PadToken token)
{
    for (const FaceTokenInfo& ft : kFaceTokens)
    {
        if (ft.token == token)
        {
            const auto label =
                SDL_GetGamepadButtonLabelForType(RepresentativeType(device), ft.button);
            const Face f = FaceFor(label, device == Device::Xbox);
            return Chip{
                Utf8(f.glyph), f.color, false, device == Device::PlayStation ? ft.ps_index : -1,
                ft.ps_index,   -1,      {}};
        }
    }
    const FamilyGlyphs& fam = kFamilies[DeviceFamilyIndex(device)];
    for (const FamilyTokenInfo& fam_tok : kFamilyTokens)
    {
        if (fam_tok.token == token)
        {
            return Chip{Utf8(fam.*(fam_tok.field)), kNeutral, false, -1, -1, -1,
                        fam_tok.game_label};
        }
    }
    for (const PlainTokenInfo& pt : kPlainTokens)
    {
        if (pt.token == token)
        {
            return Chip{Utf8(pt.glyph), kNeutral, false, -1, -1, pt.symbol_index, pt.game_label};
        }
    }
    return Chip{Utf8(kGlyphDefaultPlain), kNeutral, false, -1, -1, -1, "?"};
}

std::vector<Chip> NavChips(NavKey key, Device device)
{
    const NavBinding& b = kNavBindings[static_cast<std::size_t>(key)];
    if (device == Device::Keyboard)
    {
        const char* name = SDL_GetScancodeName(b.key);
        return {KeyChip(name != nullptr ? name : "")};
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

float ChipsWidth(const Canvas& c, std::span<const Chip> chips, float size,
                 const theme::UiTheme* ui_theme)
{
    const bool gs = ui_theme != nullptr && ui_theme->HasGameStyle();
    float w = 0.0F;
    const float spacing = size * kChipSpacingFrac;
    for (const Chip& chip : chips)
    {
        if (gs)
        {
            w += GameChipWidth(c, chip, size, *ui_theme);
        }
        else
        {
            const float tw = c.Measure(chip.text, size, true).x;
            w += chip.keycap
                     ? std::max(tw + (size * kKeycapPadTotalFrac), size * kKeycapMinWidthFrac)
                     : tw;
        }
        w += spacing;
    }
    return std::max(0.0F, w - spacing);
}

float DrawChips(const Canvas& c, Vec2 pos, float size, std::span<const Chip> chips,
                const theme::UiTheme* ui_theme)
{
    const bool gs = ui_theme != nullptr && ui_theme->HasGameStyle();
    float x = pos.x;
    const float chip_h = size * kChipHeightFrac;
    const float spacing = size * kChipSpacingFrac;
    for (const Chip& chip : chips)
    {
        x += (gs ? DrawGameChip(c, {x, pos.y}, chip_h, size, chip, *ui_theme)
                 : DrawModernChip(c, {x, pos.y}, chip_h, size, chip, ui_theme)) +
             spacing;
    }
    return x - pos.x;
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
        const float cw = ChipsWidth(c, chips, size, ui_theme);
        const Vec2 lt = ui_theme != nullptr ? MeasureUiText(c, h.label, size, *ui_theme)
                                            : c.Measure(h.label, size);
        const float label_x = x + cw + label_gap;
        if (label_x + lt.x > area.x1)
        {
            break;
        }
        if (draw)
        {
            DrawChips(c, {x, y}, size, chips, ui_theme);
            c.Note(ProbeKind::Value, "hint-key", {x, y, x + cw, y + row_h});
            DrawHintLabel(c, {label_x, y}, row_h, size, lt, label_col, h.label, ui_theme);
            c.Note(ProbeKind::Label, "hint-label", {label_x, y, label_x + lt.x, y + row_h});
        }
        x = label_x + lt.x + gap;
    }
    return {area.x0, y, std::max(area.x0, x - gap), y + row_h};
}

}
