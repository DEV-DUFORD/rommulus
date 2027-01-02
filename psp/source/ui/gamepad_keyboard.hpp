#pragma once

#include "gu_graphics.hpp"
#include "rommpsp/romm_theme.hpp"

#include <cstdint>
#include <string>

namespace rommpsp {

enum class KeyboardEvent {
    None,
    Confirmed,
    Cancelled
};

// Full-screen 480x272 D-pad QWERTY keyboard with URL quick pills (zero Sony OSK RAM overhead!)
class GamepadKeyboard {
public:
    void open(const std::string& prompt, const std::string& initial, bool maskPassword = false, bool showUrlPills = false);
    void close();
    bool isOpen() const { return open_; }
    const std::string& value() const { return buffer_; }

    KeyboardEvent handleInput(uint32_t kDown);
    void render(GuGraphics& g, const RommPalette& pal) const;

private:
    const char* rowString(int row) const;
    int rowCount() const { return showUrlPills_ ? 5 : 4; }

    bool open_ = false;
    bool maskPassword_ = false;
    bool showUrlPills_ = false;
    bool shift_ = false;
    bool symbols_ = false;
    std::string prompt_;
    std::string buffer_;
    int row_ = 1;
    int col_ = 0;
};

} // namespace rommpsp
