#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace rommpsp {

// Stable physical input IDs. A binding is a single bit, optionally with Select.
enum class PadKey : uint16_t {
    Cross = 1, Circle = 2, Square = 4, Triangle = 8, L = 16, R = 32,
    Start = 64, Select = 128, Up = 256, Down = 512, Left = 1024, Right = 2048, Nub = 4096
};

constexpr uint16_t bit(PadKey key) { return static_cast<uint16_t>(key); }
constexpr uint16_t chord(PadKey key) { return bit(PadKey::Select) | bit(key); }

struct PadLayout {
    // Standard gamepad button order, followed by the two stick pairs on streams.
    static constexpr int kButtons = 16;
    static constexpr int kLeftStick = 16;
    static constexpr int kRightStick = 17;
    std::array<uint16_t, 18> bindings{};
    bool stream;

    explicit PadLayout(bool streaming = false, bool swapFace = false);
    int count() const { return stream ? 18 : kButtons; }
    int conflict(int action, uint16_t binding) const;
    bool assign(int action, uint16_t binding, bool replace);
    bool load(const std::string& path);
    bool save(const std::string& path) const;
};

struct LocalVideoSettings {
    int scaleMode = 0;
    int frameSkipMode = 0;
    bool smooth = false;
    bool showFps = false;

    bool load(const std::string& path);
    bool save(const std::string& path) const;
};

struct PadInput {
    uint16_t keys = 0;
    int x = 0;
    int y = 0;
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

struct MappedPad {
    float buttons[16] = {};
    float axes[4] = {};
    uint16_t retroButtons() const;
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

} // namespace rommpsp
