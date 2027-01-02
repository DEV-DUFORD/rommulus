#include "gamepad_keyboard.hpp"

#include <algorithm>
#include <cstring>

#ifdef __PSP__
#include <pspctrl.h>
#else
#define PSP_CTRL_UP       0x000010
#define PSP_CTRL_RIGHT    0x000020
#define PSP_CTRL_DOWN     0x000040
#define PSP_CTRL_LEFT     0x000080
#define PSP_CTRL_LTRIGGER 0x000100
#define PSP_CTRL_RTRIGGER 0x000200
#define PSP_CTRL_TRIANGLE 0x001000
#define PSP_CTRL_CIRCLE   0x002000
#define PSP_CTRL_CROSS    0x004000
#define PSP_CTRL_SQUARE   0x008000
#define PSP_CTRL_SELECT   0x000001
#define PSP_CTRL_START    0x000008
#endif

namespace rommpsp {

namespace {

static const char* kUrlPills[5] = {"https://", "http://", ".net", ".com", ":8080"};

} // namespace

void GamepadKeyboard::open(const std::string& prompt, const std::string& initial, bool maskPassword, bool showUrlPills) {
    open_ = true;
    prompt_ = prompt;
    buffer_ = initial;
    maskPassword_ = maskPassword;
    showUrlPills_ = showUrlPills;
    shift_ = false;
    symbols_ = false;
    row_ = showUrlPills ? 1 : 0;
    col_ = 0;
}

void GamepadKeyboard::close() {
    open_ = false;
}

const char* GamepadKeyboard::rowString(int keyRow) const {
    if (symbols_) {
        static const char* kSym[4] = {
            "1234567890",
            "!@#$%^&*()",
            "-_=+[]{};:",
            ".,/?'\"~\\| "
        };
        return kSym[std::clamp(keyRow, 0, 3)];
    }
    if (shift_) {
        static const char* kUpper[4] = {
            "1234567890",
            "QWERTYUIOP",
            "ASDFGHJKL:",
            "ZXCVBNM.-/"
        };
        return kUpper[std::clamp(keyRow, 0, 3)];
    }
    static const char* kLower[4] = {
        "1234567890",
        "qwertyuiop",
        "asdfghjkl:",
        "zxcvbnm.-/"
    };
    return kLower[std::clamp(keyRow, 0, 3)];
}

KeyboardEvent GamepadKeyboard::handleInput(uint32_t kDown) {
    if (!open_) return KeyboardEvent::None;

    if (kDown & PSP_CTRL_START) {
        open_ = false;
        return KeyboardEvent::Confirmed;
    }
    if (kDown & PSP_CTRL_CIRCLE) {
        open_ = false;
        return KeyboardEvent::Cancelled;
    }
    if (kDown & PSP_CTRL_SQUARE) {
        if (!buffer_.empty()) buffer_.pop_back();
        return KeyboardEvent::None;
    }
    if (kDown & PSP_CTRL_TRIANGLE) {
        shift_ = !shift_;
        return KeyboardEvent::None;
    }
    if (kDown & PSP_CTRL_SELECT) {
        symbols_ = !symbols_;
        return KeyboardEvent::None;
    }
    if (kDown & PSP_CTRL_RTRIGGER) {
        buffer_.push_back(' ');
        return KeyboardEvent::None;
    }

    int rows = rowCount();
    if (kDown & PSP_CTRL_UP) row_ = (row_ + rows - 1) % rows;
    if (kDown & PSP_CTRL_DOWN) row_ = (row_ + 1) % rows;

    bool onPills = showUrlPills_ && (row_ == 0);
    int maxCols = onPills ? 5 : 10;
    if (col_ >= maxCols) col_ = maxCols - 1;

    if (kDown & PSP_CTRL_LEFT) col_ = (col_ + maxCols - 1) % maxCols;
    if (kDown & PSP_CTRL_RIGHT) col_ = (col_ + 1) % maxCols;

    if (kDown & PSP_CTRL_CROSS) {
        if (onPills) {
            buffer_ += kUrlPills[col_];
        } else {
            int krow = showUrlPills_ ? (row_ - 1) : row_;
            const char* rs = rowString(krow);
            if (col_ < static_cast<int>(std::strlen(rs))) {
                buffer_.push_back(rs[col_]);
            }
        }
    }
    return KeyboardEvent::None;
}

void GamepadKeyboard::render(GuGraphics& g, const RommPalette& pal) const {
    if (!open_) return;

    g.fillRect(0, 0, kScreenW, kScreenH, ColorRGBA(0, 0, 0, 195));
    g.fillRect(22, 16, 436, 240, pal.nightLo);
    g.drawRectOutline(22, 16, 436, 240, pal.romm400, 1);

    g.drawText(34, 24, prompt_, pal.romm300, 1.2f);
    std::string modeTag = symbols_ ? "[SYM]" : (shift_ ? "[ABC]" : "[abc]");
    g.drawText(405, 25, modeTag, pal.textSecondary, 1.0f);

    // Input box
    g.fillRect(34, 42, 412, 26, pal.ink);
    g.drawRectOutline(34, 42, 412, 26, pal.romm400, 1);
    std::string shown = maskPassword_ ? std::string(buffer_.size(), '*') : buffer_;
    if (shown.size() > 54) shown = "..." + shown.substr(shown.size() - 51);
    g.drawText(42, 51, shown + "_", pal.textPrimary, 1.2f);

    int y = 76;
    if (showUrlPills_) {
        int pillW = 78;
        for (int c = 0; c < 5; ++c) {
            int px = 34 + c * (pillW + 5);
            bool focused = (row_ == 0 && col_ == c);
            g.fillRect(px, y, pillW, 22, focused ? pal.romm500 : pal.cardSurface());
            g.drawRectOutline(px, y, pillW, 22, focused ? pal.romm200 : pal.cardBorder(), 1);
            int tw = g.measureTextWidth(kUrlPills[c], 1.0f);
            g.drawText(px + (pillW - tw) / 2, y + 7, kUrlPills[c],
                       focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 1.0f);
        }
        y += 28;
    }

    int keyW = 38;
    int keyH = 28;
    int gap = 3;
    for (int kr = 0; kr < 4; ++kr) {
        const char* rs = rowString(kr);
        int logicalRow = showUrlPills_ ? (kr + 1) : kr;
        for (int c = 0; c < 10; ++c) {
            int kx = 34 + c * (keyW + gap);
            int ky = y + kr * (keyH + 4);
            bool focused = (row_ == logicalRow && col_ == c);
            g.fillRect(kx, ky, keyW, keyH, focused ? pal.romm500 : pal.cardSurface());
            g.drawRectOutline(kx, ky, keyW, keyH, focused ? pal.romm200 : pal.cardBorder(), 1);
            std::string ch(1, rs[c] == ' ' ? '_' : rs[c]);
            int tw = g.measureTextWidth(ch, 2.0f);
            g.drawText(kx + (keyW - tw) / 2, ky + 7, ch,
                       focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 2.0f);
        }
    }

    g.drawText(34, 238, "X:Type  []:Bksp  /^:Shift  SEL:Sym  R:Space  START:OK  O:Cancel", pal.textSecondary, 1.0f);
}

} // namespace rommpsp
