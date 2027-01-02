#pragma once

#include "gu_graphics.hpp"
#include "rommpsp/controls.hpp"
#include "rommpsp/emulator_registry.hpp"

namespace rommpsp {

PadInput padInput(uint32_t buttons, int x, int y);

class ControlsMenu {
public:
    void openPicker(const std::string& dataDir, bool legacySwap);
    void load(const std::string& dataDir, const std::string& coreId, bool legacySwap = false);
    void open();
    void close() { screen_ = Screen::Closed; }
    bool active() const { return screen_ != Screen::Closed; }
    const PadLayout& layout() const { return layout_; }
    bool loadFailed() const { return loadFailed_; }
    void update(uint32_t down, PadInput input);
    void draw(GuGraphics& gfx, const RommPalette& pal) const;

private:
    enum class Screen { Closed, Picker, Actions, Capture, Review, Conflict, Clear, Reset };
    void listen();
    void save(const PadLayout& next);
    Screen screen_ = Screen::Closed;
    std::vector<const EmulatorDescriptor*> cores_;
    std::string dataDir_, path_, title_, notice_;
    bool legacySwap_ = false;
    bool loadFailed_ = false;
    int profile_ = 0, action_ = 0;
    PadLayout layout_;
    BindingCapture capture_;
    BindingCapture::State state_ = BindingCapture::State::Release;
    uint64_t deadline_ = 0;
    int conflict_ = -1;
};

} // namespace rommpsp
