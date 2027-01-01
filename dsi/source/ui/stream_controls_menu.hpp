#pragma once

#include "fb_graphics.hpp"
#include "rommdsi/stream_controls.hpp"

#include <cstdint>
#include <string>

namespace rommdsi {

stream::PadInput dsiPadInput(uint32_t ndsKeys);

class StreamControlsMenu {
public:
    void load(const std::string& dataDir);
    void open();
    void close() { screen_ = Screen::Closed; }
    bool active() const { return screen_ != Screen::Closed; }
    const stream::PadLayout& layout() const { return layout_; }
    bool loadFailed() const { return loadFailed_; }

    // Returns true if visual state changed and the bottom screen should be redrawn.
    bool update(uint32_t kDown, uint32_t kHeld, int tx, int ty, bool tap, uint64_t nowMs);
    void draw(FbCanvas& fb, const RommPalette& pal, uint64_t nowMs) const;

private:
    enum class Screen { Closed, Actions, Capture, Review, Conflict, Clear, Reset };
    void startCapture(uint64_t nowMs);
    void save(const stream::PadLayout& next);

    Screen screen_ = Screen::Closed;
    std::string path_;
    std::string notice_;
    bool loadFailed_ = false;
    int selected_ = 0;
    int scroll_ = 0;
    stream::PadLayout layout_;
    stream::BindingCapture capture_;
    stream::BindingCapture::State captureState_ = stream::BindingCapture::State::Release;
    uint64_t deadlineMs_ = 0;
    uint32_t conflictMask_ = 0;
    unsigned lastCountdownSec_ = 0;
};

} // namespace rommdsi
