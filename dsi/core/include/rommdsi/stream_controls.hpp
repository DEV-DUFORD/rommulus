#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace rommdsi::stream {

// Stable physical input IDs for Nintendo DSi. A binding is a single bit, optionally with Select.
enum class PadKey : uint16_t {
    B = 1,
    A = 2,
    Y = 4,
    X = 8,
    L = 16,
    R = 32,
    Start = 64,
    Select = 128,
    Up = 256,
    Down = 512,
    Left = 1024,
    Right = 2048,
    Dpad = 4096
};

constexpr uint16_t keyBit(PadKey key) { return static_cast<uint16_t>(key); }
constexpr uint16_t keyChord(PadKey key) { return keyBit(PadKey::Select) | keyBit(key); }

struct PadLayout {
    // Standard W3C / Xbox 360 gamepad order (0..15), followed by Left Stick (16) and Right Stick (17).
    static constexpr int kButtons = 16;
    static constexpr int kLeftStick = 16;
    static constexpr int kRightStick = 17;
    static constexpr int kCount = 18;

    static constexpr int kLB = 4;
    static constexpr int kRB = 5;
    static constexpr int kLT = 6;
    static constexpr int kRT = 7;
    static constexpr int kL3 = 10;
    static constexpr int kR3 = 11;

    std::array<uint16_t, kCount> bindings{};

    PadLayout();

    uint32_t conflicts(int action, uint16_t binding) const;
    int firstConflict(int action, uint16_t binding) const;
    bool assign(int action, uint16_t binding, bool replace);
    bool load(const std::string& path);
    bool save(const std::string& path) const;

    static bool isValidBinding(uint16_t binding, bool stick);
    static const char* actionName(int action);
    static std::string bindingName(uint16_t binding);
};

struct PadInput {
    uint16_t keys = 0; // Bitmask of PadKey::B .. PadKey::Right (excluding Dpad aggregate)
};

class BindingCapture {
public:
    enum class State { Release, Listening, Invalid, Complete };
    State update(PadInput input, bool stick);
    uint16_t binding() const { return held_; }

private:
    State state_ = State::Release;
    uint16_t held_ = 0;
};

struct StickAxes {
    int lx = 0, ly = 0; // [-10, +10]
    int rx = 0, ry = 0; // [-10, +10]
};

struct MappedPad {
    uint32_t buttons = 0; // W3C button bitmask (bits 0..15)
    StickAxes axes;
};

class PadMapper {
public:
    MappedPad sample(const PadLayout& layout, PadInput input, uint64_t nowMs);
    void pause(PadInput input);

private:
    uint16_t blocked_ = 0;
    uint16_t shifted_ = 0;
    bool selectHeld_ = false;
    bool chordUsed_ = false;
    uint64_t tapUntil_ = 0;
};

enum class HudMode : int {
    Off = 0,
    Mini = 1,
    Full = 2
};

enum class TouchDeck : int {
    Standard = 0,
    Aim = 1,
    Minimal = 2
};

const char* hudModeName(HudMode mode);
const char* touchDeckName(TouchDeck deck);
const char* touchDeckShortName(TouchDeck deck);

struct TouchRect {
    int x = 0, y = 0, w = 0, h = 0;
    constexpr bool contains(int px, int py) const {
        return px >= x && px < (x + w) && py >= y && py < (y + h);
    }
};

struct TouchShoulders {
    int leftButton = PadLayout::kLT;
    const char* leftLabel = "LT";
    int rightButton = PadLayout::kRT;
    const char* rightLabel = "RT";
};

// Swaps touch LT->LB (and/or RT->RB) iff LT (and/or RT) is remapped to a physical
// shoulder (L or R) and nothing is mapped to LB (and/or RB).
TouchShoulders resolveTouchShoulders(const PadLayout& layout);

enum class TouchAction {
    None,
    OpenMenu,
    CycleDeck,
    ToggleAudio,
    DimScreen,
    FlipStandardStick,
    UnlockAll,
    ToggleLockLeftShoulder,
    ToggleLockRightShoulder,
    ToggleLockL3,
    ToggleLockR3
};

struct DeckGeometry {
    int headerHeight = 24;
    TouchRect menuBtn;
    TouchRect deckBtn;

    // Active control pads (w == 0 when absent in the current deck)
    TouchRect leftShoulderPad;
    TouchRect leftShoulderLock;
    TouchRect rightShoulderPad;
    TouchRect rightShoulderLock;
    TouchRect l3Pad;
    TouchRect l3Lock;
    TouchRect r3Pad;
    TouchRect r3Lock;
    TouchRect stickPad;

    // Bottom utility bar
    TouchRect stickFlipBtn;
    TouchRect audioBtn;
    TouchRect unlockBtn;
    TouchRect dimBtn;
};

DeckGeometry computeDeckGeometry(TouchDeck deck, HudMode hud);

struct TouchDeckState {
    TouchDeck deck = TouchDeck::Standard;
    bool standardRightStick = true;  // In Standard deck: true = Right Stick (D-Pad defaults to Left Stick), false = Left Stick
    uint32_t lockedButtons = 0;      // Bitmask of latched W3C buttons (LT/RT/LB/RB/L3/R3)
    uint32_t pressedButtons = 0;     // Currently held touch W3C buttons
    bool stickTouched = false;
    bool stickDrivesRight = false;
    int stickX = 0, stickY = 0;      // [-10, +10]

    void clearLocks() { lockedButtons = 0; }
    void clearTransient() {
        pressedButtons = 0;
        stickTouched = false;
        stickX = 0;
        stickY = 0;
    }
    void clearAll() {
        clearLocks();
        clearTransient();
    }

    // Processes a touch sample on the active deck. Returns any discrete UI action triggered on tap.
    // Updates pressedButtons, lockedButtons, and stick values.
    TouchAction update(bool touchHeld, bool touchTap, int px, int py,
                       HudMode hud, const TouchShoulders& shoulders);

    // Merges touch buttons, latched locks, and touch stick into the physical MappedPad.
    void applyTo(MappedPad& pad) const;
};

} // namespace rommdsi::stream
