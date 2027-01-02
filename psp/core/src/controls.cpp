#include "rommpsp/controls.hpp"
#include "rommpsp/storage.hpp"

#include <algorithm>
#include <cstdlib>
#include <libretro/libretro.h>
#include <nlohmann/json.hpp>

namespace rommpsp {
namespace {
using json = nlohmann::json;
constexpr uint16_t kSelect = bit(PadKey::Select);
constexpr uint16_t kNub = bit(PadKey::Nub);

bool validBinding(uint16_t binding, bool stick) {
    if (!binding) return true;
    if (stick) return (binding & ~kSelect) == kNub;
    uint16_t key = binding == kSelect ? kSelect : binding & ~kSelect;
    return key < kNub && (key & (key - 1)) == 0;
}

int tilt(PadInput input) {
    return std::max(std::abs(input.x), std::abs(input.y));
}

bool validNumber(const json& value, int max) {
    return value.is_number_integer() && value >= 0 && value <= max;
}
} // namespace

PadLayout::PadLayout(bool streaming, bool swapFace) : stream(streaming) {
    bindings = {
        bit(PadKey::Cross), bit(PadKey::Circle), bit(PadKey::Square), bit(PadKey::Triangle),
        bit(PadKey::L), bit(PadKey::R), 0, 0, kSelect, bit(PadKey::Start), 0, 0,
        bit(PadKey::Up), bit(PadKey::Down), bit(PadKey::Left), bit(PadKey::Right)
    };
    if (stream) {
        if (swapFace) std::swap(bindings[0], bindings[1]);
        bindings[6] = chord(PadKey::L);
        bindings[7] = chord(PadKey::R);
        bindings[10] = chord(PadKey::Square);
        bindings[11] = chord(PadKey::Triangle);
        bindings[kLeftStick] = kNub;
        bindings[kRightStick] = chord(PadKey::Nub);
    }
}

int PadLayout::conflict(int action, uint16_t binding) const {
    if (!binding) return -1;
    for (int i = 0; i < count(); ++i) {
        if (i != action && bindings[i] == binding) return i;
    }
    return -1;
}

bool PadLayout::assign(int action, uint16_t binding, bool replace) {
    if (action < 0 || action >= count() || !validBinding(binding, action >= kButtons)) return false;
    int other = conflict(action, binding);
    if (other >= 0) {
        if (!replace) return false;
        bindings[other] = 0;
    }
    bindings[action] = binding;
    return true;
}

bool PadLayout::load(const std::string& path) {
    if (!StorageManager::fileExists(path)) return true;
    std::string text;
    if (!StorageManager::readFileText(path, text)) return false;
    const auto doc = json::parse(text, nullptr, false);
    if (!doc.is_array() || doc.size() != static_cast<size_t>(count())) return false;
    PadLayout loaded(stream);
    loaded.bindings.fill(0);
    for (int i = 0; i < count(); ++i) {
        if (!validNumber(doc[i], kNub | kSelect) || !loaded.assign(i, doc[i].get<uint16_t>(), false)) return false;
    }
    *this = loaded;
    return true;
}

bool PadLayout::save(const std::string& path) const {
    auto doc = json::array();
    for (int i = 0; i < count(); ++i) doc.push_back(bindings[i]);
    return StorageManager::writeFileAtomic(path, doc.dump());
}

bool LocalVideoSettings::load(const std::string& path) {
    if (!StorageManager::fileExists(path)) return true;
    std::string text;
    if (!StorageManager::readFileText(path, text)) return false;
    const auto doc = json::parse(text, nullptr, false);
    if (!doc.is_object() ||
        !doc.contains("scale") || !validNumber(doc["scale"], 2) ||
        !doc.contains("frame_skip") || !validNumber(doc["frame_skip"], 3) ||
        !doc.contains("smooth") || !doc["smooth"].is_boolean() ||
        !doc.contains("fps") || !doc["fps"].is_boolean()) return false;
    scaleMode = doc["scale"].get<int>();
    frameSkipMode = doc["frame_skip"].get<int>();
    smooth = doc["smooth"].get<bool>();
    showFps = doc["fps"].get<bool>();
    return true;
}

bool LocalVideoSettings::save(const std::string& path) const {
    const json doc = {{"scale", scaleMode}, {"frame_skip", frameSkipMode}, {"smooth", smooth}, {"fps", showFps}};
    return StorageManager::writeFileAtomic(path, doc.dump());
}

BindingCapture::State BindingCapture::update(PadInput input, bool stick) {
    // Wait for the menu's Cross press to be released. Finish only after the entire gesture is up.
    if (!input.keys && tilt(input) < 40) {
        if (state_ == State::Listening && held_ && validBinding(held_, stick)) return state_ = State::Complete;
        held_ = 0;
        return state_ = State::Listening;
    }
    if (state_ != State::Listening) return state_;
    uint16_t keys = input.keys;
    if (tilt(input) >= 72) keys |= kNub;
    if (!keys) return state_;
    if (held_ && !(held_ & kSelect) && (keys & kSelect)) return state_ = State::Invalid;
    held_ |= keys;
    if (held_ != kSelect && !validBinding(held_, stick)) return state_ = State::Invalid;
    return state_;
}

uint16_t MappedPad::retroButtons() const {
    static constexpr unsigned ids[] = {
        RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_X,
        RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_R, RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R2,
        RETRO_DEVICE_ID_JOYPAD_SELECT, RETRO_DEVICE_ID_JOYPAD_START, RETRO_DEVICE_ID_JOYPAD_L3, RETRO_DEVICE_ID_JOYPAD_R3,
        RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT
    };
    uint16_t bits = 0;
    for (int i = 0; i < 16; ++i) {
        if (buttons[i]) bits |= 1u << ids[i];
    }
    return bits;
}

void PadMapper::pause(PadInput input) {
    *this = {};
    blocked_ = input.keys;
    if (tilt(input) >= 16) blocked_ |= kNub;
}

MappedPad PadMapper::sample(const PadLayout& layout, PadInput input, uint64_t nowMs) {
    MappedPad out;
    uint16_t keys = input.keys;
    if (tilt(input) >= 16) keys |= kNub;
    if (!layout.stream && !(blocked_ & kNub)) {
        if (input.x < -48) keys |= bit(PadKey::Left);
        if (input.x > 48) keys |= bit(PadKey::Right);
        if (input.y < -48) keys |= bit(PadKey::Up);
        if (input.y > 48) keys |= bit(PadKey::Down);
    }
    blocked_ &= keys;
    uint16_t modifiers = 0;
    for (auto binding : layout.bindings) {
        if (binding & kSelect) modifiers |= binding & ~kSelect;
    }
    const bool sel = (keys & ~blocked_ & kSelect) != 0;
    // Releasing SELECT first must not turn a held RT into RB, or aim into movement.
    if (!sel) blocked_ |= shifted_ & keys;
    keys &= ~blocked_;
    shifted_ = sel ? keys & modifiers : 0;
    if (shifted_) chordUsed_ = true;
    if (selectHeld_ && !sel && !chordUsed_ && modifiers) tapUntil_ = nowMs + 70;
    if (!sel) chordUsed_ = false;
    selectHeld_ = sel;
    for (int i = 0; i < layout.count(); ++i) {
        const uint16_t binding = layout.bindings[i];
        if (!binding) continue;
        bool active;
        if (binding == kSelect) active = modifiers ? nowMs < tapUntil_ : sel;
        else if (binding & kSelect) active = (shifted_ & binding) != 0;
        else active = (keys & ~shifted_ & binding) != 0;
        if (!active) continue;
        if (i < PadLayout::kButtons) {
            out.buttons[i] = 1.0f;
        } else {
            auto axis = [](int v) { return std::abs(v) < 16 ? 0.0f : std::max(-1.0f, v / 127.0f); };
            int offset = i == PadLayout::kRightStick ? 2 : 0;
            out.axes[offset] = axis(input.x);
            out.axes[offset + 1] = axis(input.y);
        }
    }
    return out;
}

} // namespace rommpsp
