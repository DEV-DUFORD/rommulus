#include "rommdsi/stream_controls.hpp"
#include "rommdsi/storage.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

namespace rommdsi::stream {
namespace {

using json = nlohmann::json;

constexpr uint16_t kSelect = keyBit(PadKey::Select);
constexpr uint16_t kDpad = keyBit(PadKey::Dpad);
constexpr uint16_t kDpadDirs = keyBit(PadKey::Up) | keyBit(PadKey::Down) |
                               keyBit(PadKey::Left) | keyBit(PadKey::Right);

bool isPlainShoulder(uint16_t binding) {
    return binding == keyBit(PadKey::L) || binding == keyBit(PadKey::R);
}

bool validJsonNumber(const json& value, int max) {
    return value.is_number_integer() && value >= 0 && value <= max;
}

bool bindingsOverlap(uint16_t a, uint16_t b) {
    if (!a || !b) return false;
    if (a == b) return true;
    // Dpad (2D stick) overlaps any individual D-pad direction sharing the same SELECT modifier.
    const bool aSel = (a & kSelect) != 0;
    const bool bSel = (b & kSelect) != 0;
    if (aSel != bSel) return false;
    const uint16_t aBase = a & ~kSelect;
    const uint16_t bBase = b & ~kSelect;
    if (aBase == kDpad && (bBase & kDpadDirs)) return true;
    if (bBase == kDpad && (aBase & kDpadDirs)) return true;
    return false;
}

int scaleAxis(int pos, int center, int halfSpan) {
    if (halfSpan <= 0) return 0;
    int delta = pos - center;
    // Small deadzone (~8% of half-span) so tapping near center stays neutral.
    int dead = std::max(3, halfSpan / 12);
    if (std::abs(delta) <= dead) return 0;
    int usable = std::max(1, halfSpan - dead);
    int mag = std::abs(delta) - dead;
    int scaled = (mag * 10 + usable / 2) / usable;
    scaled = std::clamp(scaled, 1, 10);
    return delta < 0 ? -scaled : scaled;
}

} // namespace

PadLayout::PadLayout() {
    bindings = {
        keyBit(PadKey::B),            // 0: Xbox A (South)
        keyBit(PadKey::A),            // 1: Xbox B (East)
        keyBit(PadKey::Y),            // 2: Xbox X (West)
        keyBit(PadKey::X),            // 3: Xbox Y (North)
        keyBit(PadKey::L),            // 4: LB
        keyBit(PadKey::R),            // 5: RB
        keyChord(PadKey::L),          // 6: LT
        keyChord(PadKey::R),          // 7: RT
        kSelect,                      // 8: Back
        keyBit(PadKey::Start),        // 9: Start
        keyChord(PadKey::Y),          // 10: L3
        keyChord(PadKey::X),          // 11: R3
        keyChord(PadKey::Up),         // 12: D-Pad Up
        keyChord(PadKey::Down),       // 13: D-Pad Down
        keyChord(PadKey::Left),       // 14: D-Pad Left
        keyChord(PadKey::Right),      // 15: D-Pad Right
        kDpad,                        // 16: Left Stick
        0                             // 17: Right Stick (touch Aim deck or user chord)
    };
}

bool PadLayout::isValidBinding(uint16_t binding, bool stick) {
    if (!binding) return true;
    if (stick) return (binding & ~kSelect) == kDpad;
    uint16_t key = binding == kSelect ? kSelect : (binding & ~kSelect);
    return key > 0 && key < kDpad && (key & (key - 1)) == 0;
}

uint32_t PadLayout::conflicts(int action, uint16_t binding) const {
    if (!binding) return 0;
    uint32_t mask = 0;
    for (int i = 0; i < kCount; ++i) {
        if (i != action && bindingsOverlap(bindings[i], binding)) {
            mask |= (1u << i);
        }
    }
    return mask;
}

int PadLayout::firstConflict(int action, uint16_t binding) const {
    uint32_t mask = conflicts(action, binding);
    if (!mask) return -1;
    for (int i = 0; i < kCount; ++i) {
        if (mask & (1u << i)) return i;
    }
    return -1;
}

bool PadLayout::assign(int action, uint16_t binding, bool replace) {
    if (action < 0 || action >= kCount || !isValidBinding(binding, action >= kButtons)) return false;
    uint32_t mask = conflicts(action, binding);
    if (mask) {
        if (!replace) return false;
        for (int i = 0; i < kCount; ++i) {
            if (mask & (1u << i)) bindings[i] = 0;
        }
    }
    bindings[action] = binding;
    return true;
}

bool PadLayout::load(const std::string& path) {
    if (!StorageManager::fileExists(path)) return true;
    std::string text;
    if (!StorageManager::readFileText(path, text)) return false;
    const auto doc = json::parse(text, nullptr, false);
    if (doc.is_discarded() || !doc.is_array() || doc.size() != static_cast<size_t>(kCount)) return false;
    PadLayout loaded;
    loaded.bindings.fill(0);
    for (int i = 0; i < kCount; ++i) {
        if (!validJsonNumber(doc[i], kDpad | kSelect) ||
            !loaded.assign(i, doc[i].get<uint16_t>(), false)) {
            return false;
        }
    }
    *this = loaded;
    return true;
}

bool PadLayout::save(const std::string& path) const {
    auto doc = json::array();
    for (int i = 0; i < kCount; ++i) doc.push_back(bindings[i]);
    return StorageManager::writeFileAtomic(path, doc.dump());
}

const char* PadLayout::actionName(int action) {
    static const char* const kNames[kCount] = {
        "A (South)", "B (East)", "X (West)", "Y (North)",
        "Left bumper (LB)", "Right bumper (RB)",
        "Left trigger (LT)", "Right trigger (RT)",
        "Back", "Start",
        "Left stick (L3)", "Right stick (R3)",
        "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right",
        "Left stick", "Right stick"
    };
    if (action < 0 || action >= kCount) return "";
    return kNames[action];
}

std::string PadLayout::bindingName(uint16_t binding) {
    if (!binding) return "Unbound";
    struct Info { PadKey key; const char* name; };
    static constexpr Info kKeys[] = {
        {PadKey::B, "B"}, {PadKey::A, "A"}, {PadKey::Y, "Y"}, {PadKey::X, "X"},
        {PadKey::L, "L"}, {PadKey::R, "R"}, {PadKey::Start, "START"}, {PadKey::Select, "SELECT"},
        {PadKey::Up, "D-Up"}, {PadKey::Down, "D-Down"},
        {PadKey::Left, "D-Left"}, {PadKey::Right, "D-Right"},
        {PadKey::Dpad, "D-Pad"}
    };
    for (const auto& k : kKeys) {
        if (binding == keyBit(k.key)) return k.name;
        if (k.key != PadKey::Select && binding == keyChord(k.key)) {
            return std::string("SEL + ") + k.name;
        }
    }
    return "Invalid";
}

BindingCapture::State BindingCapture::update(PadInput input, bool stick) {
    // Wait for menu confirmation button to be released; complete only after full gesture is released.
    if (!input.keys) {
        if (state_ == State::Listening && held_ && PadLayout::isValidBinding(held_, stick)) {
            return state_ = State::Complete;
        }
        held_ = 0;
        return state_ = State::Listening;
    }
    if (state_ != State::Listening) return state_;

    uint16_t keys = input.keys;
    if (stick && (keys & kDpadDirs)) {
        // Any D-Pad direction captures the aggregate D-Pad binding for stick actions.
        keys = (keys & ~kDpadDirs) | kDpad;
    }
    if (!keys) return state_;
    if (held_ && !(held_ & kSelect) && (keys & kSelect)) return state_ = State::Invalid;
    held_ |= keys;
    if (held_ != kSelect && !PadLayout::isValidBinding(held_, stick)) return state_ = State::Invalid;
    return state_;
}

void PadMapper::pause(PadInput input) {
    *this = {};
    blocked_ = input.keys;
}

MappedPad PadMapper::sample(const PadLayout& layout, PadInput input, uint64_t nowMs) {
    MappedPad out;
    uint16_t keys = input.keys;
    blocked_ &= keys;

    uint16_t modifiers = 0;
    for (uint16_t binding : layout.bindings) {
        if (binding & kSelect) {
            uint16_t base = binding & ~kSelect;
            modifiers |= (base == kDpad) ? kDpadDirs : base;
        }
    }

    const bool sel = ((keys & ~blocked_) & kSelect) != 0;
    // Releasing SELECT before the chorded key must not trigger the unshifted action.
    if (!sel) blocked_ |= shifted_ & keys;
    keys &= ~blocked_;
    shifted_ = sel ? (keys & modifiers) : 0;
    if (shifted_) chordUsed_ = true;
    if (selectHeld_ && !sel && !chordUsed_ && modifiers) tapUntil_ = nowMs + 70;
    if (!sel) chordUsed_ = false;
    selectHeld_ = sel;

    const uint16_t unshifted = keys & ~shifted_;
    for (int i = 0; i < PadLayout::kCount; ++i) {
        const uint16_t binding = layout.bindings[i];
        if (!binding) continue;

        if (i < PadLayout::kButtons) {
            bool active = false;
            if (binding == kSelect) active = modifiers ? (nowMs < tapUntil_) : sel;
            else if (binding & kSelect) active = (shifted_ & (binding & ~kSelect)) != 0;
            else active = (unshifted & binding) != 0;
            if (active) out.buttons |= (1u << i);
        } else {
            // Stick action bound to D-Pad or SELECT + D-Pad
            uint16_t src = (binding & kSelect) ? (shifted_ & kDpadDirs) : (unshifted & kDpadDirs);
            int sx = 10 * (int((src & keyBit(PadKey::Right)) != 0) - int((src & keyBit(PadKey::Left)) != 0));
            int sy = 10 * (int((src & keyBit(PadKey::Down)) != 0) - int((src & keyBit(PadKey::Up)) != 0));
            if (i == PadLayout::kLeftStick) {
                out.axes.lx = sx;
                out.axes.ly = sy;
            } else {
                out.axes.rx = sx;
                out.axes.ry = sy;
            }
        }
    }
    return out;
}

const char* hudModeName(HudMode mode) {
    switch (mode) {
        case HudMode::Off:  return "Off";
        case HudMode::Mini: return "Mini";
        case HudMode::Full: return "Full Debug";
    }
    return "Off";
}

const char* touchDeckName(TouchDeck deck) {
    switch (deck) {
        case TouchDeck::Standard: return "Standard";
        case TouchDeck::Aim:      return "Aim (Right Stick)";
        case TouchDeck::Minimal:  return "Minimal";
    }
    return "Standard";
}

const char* touchDeckShortName(TouchDeck deck) {
    switch (deck) {
        case TouchDeck::Standard: return "Std";
        case TouchDeck::Aim:      return "Aim";
        case TouchDeck::Minimal:  return "Min";
    }
    return "Std";
}

TouchShoulders resolveTouchShoulders(const PadLayout& layout) {
    TouchShoulders out;
    if (isPlainShoulder(layout.bindings[PadLayout::kLT]) && layout.bindings[PadLayout::kLB] == 0) {
        out.leftButton = PadLayout::kLB;
        out.leftLabel = "LB";
    }
    if (isPlainShoulder(layout.bindings[PadLayout::kRT]) && layout.bindings[PadLayout::kRB] == 0) {
        out.rightButton = PadLayout::kRB;
        out.rightLabel = "RB";
    }
    return out;
}

DeckGeometry computeDeckGeometry(TouchDeck deck, HudMode hud) {
    DeckGeometry g{};
    if (hud == HudMode::Full) {
        g.headerHeight = 44;
        g.menuBtn = {208, 3, 44, 17};
        g.deckBtn = {208, 23, 44, 17};
    } else {
        g.headerHeight = 26;
        g.deckBtn = {150, 4, 54, 18};
        g.menuBtn = {208, 4, 42, 18};
    }

    const int topY = g.headerHeight + 4;
    const int contentBottom = 156;
    const int contentH = contentBottom - topY;
    const int row1H = (contentH - 4) / 2;
    const int row2Y = topY + row1H + 4;
    const int row2H = contentBottom - row2Y;
    constexpr int lockH = 16;

    if (deck == TouchDeck::Standard) {
        g.leftShoulderPad   = {6, topY, 60, row1H - lockH};
        g.leftShoulderLock  = {6, topY + row1H - lockH, 60, lockH};
        g.l3Pad             = {6, row2Y, 60, row2H - lockH};
        g.l3Lock            = {6, row2Y + row2H - lockH, 60, lockH};

        g.stickPad          = {72, topY, 112, contentH};

        g.rightShoulderPad  = {190, topY, 60, row1H - lockH};
        g.rightShoulderLock = {190, topY + row1H - lockH, 60, lockH};
        g.r3Pad             = {190, row2Y, 60, row2H - lockH};
        g.r3Lock            = {190, row2Y + row2H - lockH, 60, lockH};

        g.stickFlipBtn = {6, 160, 74, 26};
        g.audioBtn     = {84, 160, 68, 26};
        g.unlockBtn    = {156, 160, 52, 26};
        g.dimBtn       = {212, 160, 38, 26};
    } else if (deck == TouchDeck::Aim) {
        g.stickPad          = {6, topY, 176, contentH};

        g.leftShoulderPad   = {188, topY, 62, row1H - lockH};
        g.leftShoulderLock  = {188, topY + row1H - lockH, 62, lockH};
        g.rightShoulderPad  = {188, row2Y, 62, row2H - lockH};
        g.rightShoulderLock = {188, row2Y + row2H - lockH, 62, lockH};

        g.l3Pad        = {6, 160, 36, 26};
        g.r3Pad        = {46, 160, 36, 26};
        g.audioBtn     = {86, 160, 66, 26};
        g.unlockBtn    = {156, 160, 52, 26};
        g.dimBtn       = {212, 160, 38, 26};
    } else {
        g.audioBtn     = {6, 160, 118, 26};
        g.dimBtn       = {130, 160, 120, 26};
    }

    return g;
}

TouchAction TouchDeckState::update(bool touchHeld, bool touchTap, int px, int py,
                                   HudMode hud, const TouchShoulders& shoulders) {
    clearTransient();
    if (!touchHeld && !touchTap) return TouchAction::None;

    const DeckGeometry g = computeDeckGeometry(deck, hud);

    if (touchTap) {
        if (g.menuBtn.contains(px, py)) return TouchAction::OpenMenu;
        if (g.deckBtn.contains(px, py)) return TouchAction::CycleDeck;
        if (g.audioBtn.contains(px, py)) return TouchAction::ToggleAudio;
        if (g.dimBtn.contains(px, py)) return TouchAction::DimScreen;
        if (g.stickFlipBtn.w > 0 && g.stickFlipBtn.contains(px, py)) {
            standardRightStick = !standardRightStick;
            return TouchAction::FlipStandardStick;
        }
        if (g.unlockBtn.w > 0 && g.unlockBtn.contains(px, py) && lockedButtons != 0) {
            lockedButtons = 0;
            return TouchAction::UnlockAll;
        }
        if (g.leftShoulderLock.w > 0 && g.leftShoulderLock.contains(px, py)) {
            lockedButtons ^= (1u << shoulders.leftButton);
            return TouchAction::ToggleLockLeftShoulder;
        }
        if (g.rightShoulderLock.w > 0 && g.rightShoulderLock.contains(px, py)) {
            lockedButtons ^= (1u << shoulders.rightButton);
            return TouchAction::ToggleLockRightShoulder;
        }
        if (g.l3Lock.w > 0 && g.l3Lock.contains(px, py)) {
            lockedButtons ^= (1u << PadLayout::kL3);
            return TouchAction::ToggleLockL3;
        }
        if (g.r3Lock.w > 0 && g.r3Lock.contains(px, py)) {
            lockedButtons ^= (1u << PadLayout::kR3);
            return TouchAction::ToggleLockR3;
        }
    }

    if (!touchHeld) return TouchAction::None;

    if (g.leftShoulderPad.w > 0 && g.leftShoulderPad.contains(px, py)) {
        pressedButtons |= (1u << shoulders.leftButton);
    } else if (g.rightShoulderPad.w > 0 && g.rightShoulderPad.contains(px, py)) {
        pressedButtons |= (1u << shoulders.rightButton);
    } else if (g.l3Pad.w > 0 && g.l3Pad.contains(px, py)) {
        pressedButtons |= (1u << PadLayout::kL3);
    } else if (g.r3Pad.w > 0 && g.r3Pad.contains(px, py)) {
        pressedButtons |= (1u << PadLayout::kR3);
    } else if (g.stickPad.w > 0 && g.stickPad.contains(px, py)) {
        stickTouched = true;
        stickDrivesRight = (deck == TouchDeck::Aim) || (deck == TouchDeck::Standard && standardRightStick);
        const int cx = g.stickPad.x + g.stickPad.w / 2;
        const int cy = g.stickPad.y + g.stickPad.h / 2;
        const int half = std::max(1, std::min(g.stickPad.w, g.stickPad.h) / 2 - 6);
        stickX = scaleAxis(px, cx, half);
        stickY = scaleAxis(py, cy, half);
    }

    return TouchAction::None;
}

void TouchDeckState::applyTo(MappedPad& pad) const {
    pad.buttons |= pressedButtons | lockedButtons;
    if (stickTouched) {
        if (stickDrivesRight) {
            pad.axes.rx = stickX;
            pad.axes.ry = stickY;
        } else {
            pad.axes.lx = stickX;
            pad.axes.ly = stickY;
        }
    }
}

} // namespace rommdsi::stream
