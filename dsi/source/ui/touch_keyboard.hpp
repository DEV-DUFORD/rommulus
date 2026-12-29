#pragma once

#include "fb_graphics.hpp"
#include "rommdsi/romm_theme.hpp"
#include <string>

namespace rommdsi {

enum class KeyboardResult {
    Active,
    Confirmed,
    Cancelled
};

// Full resistive-touchscreen + D-Pad QWERTY On-Screen Keyboard for DSi Bottom Screen (256x192)
class TouchKeyboard {
public:
    void open(
        const std::string& prompt,
        const std::string& initialValue,
        bool isPassword = false,
        bool isUrl = false
    );

    bool isActive() const { return active_; }
    const std::string& value() const { return text_; }

    KeyboardResult update(uint32_t kDown, int touchX, int touchY, bool tap);
    void render(FbCanvas& fb, const RommPalette& pal) const;

private:
    bool active_ = false;
    bool isPassword_ = false;
    bool isUrl_ = false;
    bool shift_ = false;
    bool symbols_ = false;
    std::string prompt_;
    std::string text_;
    int focusRow_ = 0;
    int focusCol_ = 0;
};

} // namespace rommdsi
