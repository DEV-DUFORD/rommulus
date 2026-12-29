#include "touch_keyboard.hpp"

#include <algorithm>
#include <nds.h>

namespace rommdsi {

namespace {

static const char* kRowsLower[3] = {
    "qwertyuiop",
    "asdfghjkl-",
    "zxcvbnm./_"
};

static const char* kRowsUpper[3] = {
    "QWERTYUIOP",
    "ASDFGHJKL:",
    "ZXCVBNM!?@"
};

static const char* kRowsSym[3] = {
    "1234567890",
    ":/-_.@!#$%",
    "&*()+=?~[]"
};

constexpr int kKeyW = 24;
constexpr int kKeyH = 22;
constexpr int kGridX = 8;
constexpr int kGridY = 58;

} // namespace

void TouchKeyboard::open(
    const std::string& prompt,
    const std::string& initialValue,
    bool isPassword,
    bool isUrl
) {
    active_ = true;
    prompt_ = prompt;
    text_ = initialValue;
    isPassword_ = isPassword;
    isUrl_ = isUrl;
    shift_ = false;
    symbols_ = false;
    focusRow_ = 0;
    focusCol_ = 0;
}

KeyboardResult TouchKeyboard::update(uint32_t kDown, int tx, int ty, bool tap) {
    if (!active_) return KeyboardResult::Cancelled;

    const char* const* rows = symbols_ ? kRowsSym : (shift_ ? kRowsUpper : kRowsLower);

    if (kDown & KEY_B) {
        if (!text_.empty()) {
            text_.pop_back();
            return KeyboardResult::Active;
        }
        active_ = false;
        return KeyboardResult::Cancelled;
    }
    if (kDown & KEY_START) {
        active_ = false;
        return KeyboardResult::Confirmed;
    }
    if (kDown & KEY_X) {
        shift_ = !shift_;
        symbols_ = false;
    }
    if (kDown & KEY_Y) {
        symbols_ = !symbols_;
        shift_ = false;
    }

    // D-Pad navigation across 3x10 character grid + row 3 action bar
    if (kDown & KEY_UP)    focusRow_ = (focusRow_ + 3) % 4;
    if (kDown & KEY_DOWN)  focusRow_ = (focusRow_ + 1) % 4;
    if (kDown & KEY_LEFT)  focusCol_ = (focusCol_ + (focusRow_ == 3 ? 4 : 9)) % (focusRow_ == 3 ? 5 : 10);
    if (kDown & KEY_RIGHT) focusCol_ = (focusCol_ + 1) % (focusRow_ == 3 ? 5 : 10);
    if (focusRow_ == 3 && focusCol_ >= 5) focusCol_ = 4;

    auto pressChar = [&](char c) {
        if (text_.size() < 160) {
            text_.push_back(c);
            if (shift_) shift_ = false;
        }
    };

    if (kDown & KEY_A) {
        if (focusRow_ < 3) {
            pressChar(rows[focusRow_][focusCol_]);
        } else {
            if (focusCol_ == 0) { shift_ = !shift_; symbols_ = false; }
            else if (focusCol_ == 1) { symbols_ = !symbols_; shift_ = false; }
            else if (focusCol_ == 2) { pressChar(' '); }
            else if (focusCol_ == 3) { if (!text_.empty()) text_.pop_back(); }
            else if (focusCol_ == 4) { active_ = false; return KeyboardResult::Confirmed; }
        }
    }

    if (tap) {
        // URL quick shortcuts row (y = 36..54) when editing a server URL
        if (isUrl_ && ty >= 36 && ty < 54) {
            auto applyScheme = [&](const std::string& want, const std::string& other) {
                if (text_.rfind(want, 0) == 0) return;
                if (text_.rfind(other, 0) == 0) {
                    text_.replace(0, other.size(), want);
                } else if (text_.size() + want.size() <= 160) {
                    text_ = want + text_;
                }
            };
            if (tx >= 8 && tx < 74) {
                applyScheme("https://", "http://");
            } else if (tx >= 78 && tx < 138) {
                applyScheme("http://", "https://");
            } else if (tx >= 142 && tx < 194) {
                if (text_.size() + 4 <= 160) text_ += ".net";
            } else if (tx >= 198 && tx < 248) {
                if (text_.size() + 4 <= 160) text_ += ".com";
            }
            return KeyboardResult::Active;
        }

        // 3x10 character keys (require tx >= kGridX so left margin doesn't truncate negative division to col 0!)
        for (int r = 0; r < 3; ++r) {
            int ky = kGridY + r * (kKeyH + 2);
            if (ty >= ky && ty < ky + kKeyH && tx >= kGridX) {
                int c = (tx - kGridX) / kKeyW;
                if (c >= 0 && c < 10) {
                    focusRow_ = r;
                    focusCol_ = c;
                    pressChar(rows[r][c]);
                    return KeyboardResult::Active;
                }
            }
        }

        // Bottom control row (y = 132..156)
        int actY = kGridY + 3 * (kKeyH + 2) + 2;
        if (ty >= actY && ty < actY + 24) {
            if (tx >= 8 && tx < 48) { shift_ = !shift_; symbols_ = false; }
            else if (tx >= 52 && tx < 92) { symbols_ = !symbols_; shift_ = false; }
            else if (tx >= 96 && tx < 158) { pressChar(' '); }
            else if (tx >= 162 && tx < 204) { if (!text_.empty()) text_.pop_back(); }
            else if (tx >= 208 && tx < 248) { active_ = false; return KeyboardResult::Confirmed; }
        }

        // Cancel / Clear bar (y = 162..184)
        if (ty >= 162 && ty < 186) {
            if (tx >= 8 && tx < 124) {
                active_ = false;
                return KeyboardResult::Cancelled;
            }
            if (tx >= 132 && tx < 248) {
                text_.clear();
            }
        }
    }

    return KeyboardResult::Active;
}

void TouchKeyboard::render(FbCanvas& fb, const RommPalette& pal) const {
    if (!active_) return;

    fb.fillRect(0, 0, FbCanvas::kWidth, FbCanvas::kHeight, pal.nightHi);

    // Header prompt
    fb.fillRect(0, 0, FbCanvas::kWidth, 16, pal.ink);
    fb.drawText(6, 4, pal.romm200, prompt_, 1, 180);
    fb.drawText(190, 4, pal.textSecondary, "START:OK", 1);

    // Input box
    fb.fillRoundedRect(6, 18, 244, 16, pal.cardSurface());
    fb.drawRectBorder(6, 18, 244, 16, pal.romm400);

    std::string shown = isPassword_ ? std::string(text_.size(), '*') : text_;
    if (shown.size() > 36) shown = shown.substr(shown.size() - 36);
    shown.push_back('_');
    fb.drawText(10, 23, pal.textPrimary, shown, 1, 236);

    // URL quick pills
    if (isUrl_) {
        const char* pills[4] = {"https://", "http://", ".net", ".com"};
        int xs[4] = {8, 78, 142, 198};
        int ws[4] = {66, 60, 52, 50};
        for (int i = 0; i < 4; ++i) {
            fb.fillRoundedRect(xs[i], 38, ws[i], 15, pal.stageLo);
            fb.drawRectBorder(xs[i], 38, ws[i], 15, pal.cardBorder());
            fb.drawTextCentered(xs[i] + ws[i] / 2, 42, pal.romm200, pills[i], 1);
        }
    } else {
        fb.drawText(8, 42, pal.textSecondary, "Tap keys or D-Pad+A  |  X:Shift  Y:Sym", 1);
    }

    const char* const* rows = symbols_ ? kRowsSym : (shift_ ? kRowsUpper : kRowsLower);
    for (int r = 0; r < 3; ++r) {
        int ky = kGridY + r * (kKeyH + 2);
        for (int c = 0; c < 10; ++c) {
            int kx = kGridX + c * kKeyW;
            bool foc = (focusRow_ == r && focusCol_ == c);
            fb.fillRoundedRect(kx, ky, kKeyW - 2, kKeyH, foc ? pal.romm500 : pal.cardSurface());
            fb.drawRectBorder(kx, ky, kKeyW - 2, kKeyH, foc ? pal.romm200 : pal.cardBorder());
            std::string s(1, rows[r][c]);
            fb.drawTextCentered(kx + (kKeyW - 2) / 2, ky + 7, foc ? ColorRGBA(255, 255, 255) : pal.textPrimary, s, 1);
        }
    }

    // Bottom action row
    int actY = kGridY + 3 * (kKeyH + 2) + 2;
    struct ActKey { int x, w; const char* lbl; bool active; };
    ActKey acts[5] = {
        {8,   40, "SHFT", shift_},
        {52,  40, "123!", symbols_},
        {96,  62, "SPACE", false},
        {162, 42, "BKSP", false},
        {208, 40, "OK",   true}
    };
    for (int i = 0; i < 5; ++i) {
        bool foc = (focusRow_ == 3 && focusCol_ == i);
        ColorRGBA bg = (i == 4) ? pal.badgeSuccess() : (acts[i].active ? pal.romm500 : pal.stageLo);
        if (foc) bg = pal.romm400;
        fb.fillRoundedRect(acts[i].x, actY, acts[i].w, 22, bg);
        fb.drawRectBorder(acts[i].x, actY, acts[i].w, 22, foc ? pal.romm200 : pal.cardBorder());
        fb.drawTextCentered(acts[i].x + acts[i].w / 2, actY + 7, ColorRGBA(255, 255, 255), acts[i].lbl, 1);
    }

    // Cancel & Clear row
    fb.fillRoundedRect(8, 162, 116, 22, pal.stageLo);
    fb.drawRectBorder(8, 162, 116, 22, pal.cardBorder());
    fb.drawTextCentered(66, 169, pal.textPrimary, "Cancel", 1);

    fb.fillRoundedRect(132, 162, 116, 22, pal.stageLo);
    fb.drawRectBorder(132, 162, 116, 22, pal.cardBorder());
    fb.drawTextCentered(190, 169, pal.textSecondary, "Clear Text", 1);
}

} // namespace rommdsi
