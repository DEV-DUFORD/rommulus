#include "stream_controls_menu.hpp"

#include <algorithm>
#include <nds.h>

namespace rommdsi {
namespace {

using namespace stream;

constexpr int kVisibleRows = 6;
constexpr int kRowStartY = 40;
constexpr int kRowStep = 19;

struct NdsKeyMap {
    uint32_t ndsMask;
    PadKey key;
};

constexpr NdsKeyMap kNdsKeys[] = {
    {KEY_B, PadKey::B},
    {KEY_A, PadKey::A},
    {KEY_Y, PadKey::Y},
    {KEY_X, PadKey::X},
    {KEY_L, PadKey::L},
    {KEY_R, PadKey::R},
    {KEY_START, PadKey::Start},
    {KEY_SELECT, PadKey::Select},
    {KEY_UP, PadKey::Up},
    {KEY_DOWN, PadKey::Down},
    {KEY_LEFT, PadKey::Left},
    {KEY_RIGHT, PadKey::Right},
};

std::string conflictSummary(uint32_t mask) {
    int count = 0;
    int first = -1;
    for (int i = 0; i < PadLayout::kCount; ++i) {
        if (mask & (1u << i)) {
            if (first < 0) first = i;
            ++count;
        }
    }
    if (count == 0) return "";
    if (count == 1) return PadLayout::actionName(first);
    return std::string(PadLayout::actionName(first)) + " +" + std::to_string(count - 1) + " more";
}

} // namespace

PadInput dsiPadInput(uint32_t ndsKeys) {
    PadInput out{};
    for (const auto& m : kNdsKeys) {
        if (ndsKeys & m.ndsMask) out.keys |= keyBit(m.key);
    }
    return out;
}

void StreamControlsMenu::load(const std::string& dataDir) {
    path_ = dataDir + "/controls_stream.json";
    layout_ = PadLayout();
    loadFailed_ = !layout_.load(path_);
}

void StreamControlsMenu::open() {
    selected_ = 0;
    scroll_ = 0;
    notice_.clear();
    screen_ = Screen::Actions;
}

void StreamControlsMenu::startCapture(uint64_t nowMs) {
    capture_ = {};
    captureState_ = BindingCapture::State::Release;
    deadlineMs_ = nowMs + 10000;
    lastCountdownSec_ = 10;
    screen_ = Screen::Capture;
}

void StreamControlsMenu::save(const PadLayout& next) {
    if (next.save(path_)) {
        layout_ = next;
        loadFailed_ = false;
        notice_ = "Saved";
    } else {
        notice_ = "Save failed - kept old layout";
    }
    screen_ = Screen::Actions;
}

bool StreamControlsMenu::update(uint32_t kDown, uint32_t kHeld, int tx, int ty, bool tap, uint64_t nowMs) {
    if (screen_ == Screen::Closed) return false;

    if (screen_ == Screen::Capture) {
        if (nowMs >= deadlineMs_) {
            notice_ = "Timed out - no changes";
            screen_ = Screen::Actions;
            return true;
        }
        // Tapping bottom Cancel button aborts capture immediately.
        if (tap && RectI{16, 156, 224, 24}.contains(tx, ty)) {
            notice_ = "Cancelled";
            screen_ = Screen::Actions;
            return true;
        }
        auto prevState = captureState_;
        captureState_ = capture_.update(dsiPadInput(kHeld), selected_ >= PadLayout::kButtons);
        if (captureState_ == BindingCapture::State::Complete) {
            conflictMask_ = layout_.conflicts(selected_, capture_.binding());
            screen_ = conflictMask_ ? Screen::Conflict : Screen::Review;
            return true;
        }
        unsigned secs = static_cast<unsigned>((deadlineMs_ - nowMs + 999) / 1000);
        if (secs != lastCountdownSec_ || captureState_ != prevState) {
            lastCountdownSec_ = secs;
            return true;
        }
        return false;
    }

    if (kDown & KEY_B) {
        if (screen_ == Screen::Actions) close();
        else screen_ = Screen::Actions;
        return true;
    }

    if (screen_ == Screen::Actions) {
        bool changed = false;
        if (kDown & KEY_UP) {
            selected_ = (selected_ + PadLayout::kCount - 1) % PadLayout::kCount;
            notice_.clear();
            changed = true;
        } else if (kDown & KEY_DOWN) {
            selected_ = (selected_ + 1) % PadLayout::kCount;
            notice_.clear();
            changed = true;
        }
        if (selected_ < scroll_) scroll_ = selected_;
        if (selected_ >= scroll_ + kVisibleRows) scroll_ = selected_ - kVisibleRows + 1;

        if (kDown & KEY_A) {
            startCapture(nowMs);
            return true;
        }
        if (kDown & KEY_Y) {
            screen_ = Screen::Clear;
            return true;
        }
        if (kDown & KEY_X) {
            screen_ = Screen::Reset;
            return true;
        }
        if (tap) {
            // Header back button
            if (RectI{196, 7, 52, 18}.contains(tx, ty)) {
                close();
                return true;
            }
            // Action rows
            if (tx >= 12 && tx < 244 && ty >= kRowStartY && ty < kRowStartY + kVisibleRows * kRowStep) {
                int row = (ty - kRowStartY) / kRowStep;
                int idx = scroll_ + row;
                if (idx >= 0 && idx < PadLayout::kCount) {
                    if (idx == selected_) {
                        startCapture(nowMs);
                    } else {
                        selected_ = idx;
                        notice_.clear();
                    }
                    return true;
                }
            }
            // Footer touch buttons: Set | Clear | Reset
            if (RectI{12, 166, 72, 16}.contains(tx, ty)) {
                startCapture(nowMs);
                return true;
            }
            if (RectI{90, 166, 72, 16}.contains(tx, ty)) {
                screen_ = Screen::Clear;
                return true;
            }
            if (RectI{168, 166, 76, 16}.contains(tx, ty)) {
                screen_ = Screen::Reset;
                return true;
            }
        }
        return changed;
    }

    if (screen_ == Screen::Review || screen_ == Screen::Conflict) {
        const bool isConflict = (screen_ == Screen::Conflict);
        bool doRetry = (kDown & (isConflict ? KEY_A : KEY_Y)) != 0;
        bool doSave  = (kDown & (isConflict ? KEY_X : KEY_A)) != 0;
        if (tap) {
            if (RectI{14, 136, 110, 22}.contains(tx, ty)) doSave = true;
            else if (RectI{132, 136, 110, 22}.contains(tx, ty)) doRetry = true;
            else if (RectI{14, 162, 228, 18}.contains(tx, ty)) {
                screen_ = Screen::Actions;
                return true;
            }
        }
        if (doRetry) {
            startCapture(nowMs);
            return true;
        }
        if (doSave) {
            PadLayout next = layout_;
            if (next.assign(selected_, capture_.binding(), isConflict)) save(next);
            else {
                notice_ = "Invalid input - not saved";
                screen_ = Screen::Actions;
            }
            return true;
        }
        return false;
    }

    // Clear or Reset confirmation
    bool doConfirm = (kDown & KEY_A) != 0;
    bool doCancel = false;
    if (tap) {
        if (RectI{14, 138, 110, 24}.contains(tx, ty)) doConfirm = true;
        else if (RectI{132, 138, 110, 24}.contains(tx, ty)) doCancel = true;
    }
    if (doCancel) {
        screen_ = Screen::Actions;
        return true;
    }
    if (doConfirm) {
        if (screen_ == Screen::Reset) {
            save(PadLayout());
        } else {
            PadLayout next = layout_;
            next.bindings[selected_] = 0;
            save(next);
        }
        return true;
    }
    return false;
}

void StreamControlsMenu::draw(FbCanvas& fb, const RommPalette& pal, uint64_t nowMs) const {
    if (screen_ == Screen::Closed) return;

    fb.clear(pal.nightLo);
    fb.fillRoundedRect(6, 6, 244, 180, pal.nightHi);
    fb.drawRectBorder(6, 6, 244, 180, pal.romm400);
    fb.fillRect(7, 7, 242, 18, pal.romm600);
    fb.drawText(12, 12, ColorRGBA(255, 255, 255), "Stream Controls", 1, 140);

    if (screen_ == Screen::Actions) {
        std::string idxText = std::to_string(selected_ + 1) + "/" + std::to_string(PadLayout::kCount);
        fb.drawText(156, 12, pal.romm200, idxText, 1, 36);
        fb.drawText(202, 12, ColorRGBA(255, 255, 255), "B:Back", 1, 44);

        fb.drawText(16, 29, pal.romm200, "Xbox Action", 1, 124);
        fb.drawText(148, 29, pal.romm200, "DSi Input", 1, 92);

        for (int r = 0; r < kVisibleRows; ++r) {
            int i = scroll_ + r;
            if (i >= PadLayout::kCount) break;
            int y = kRowStartY + r * kRowStep;
            bool sel = (i == selected_);
            fb.fillRoundedRect(12, y, 232, 17, sel ? pal.romm500 : pal.cardSurface());
            if (sel) fb.drawRectBorder(12, y, 232, 17, pal.romm200);
            ColorRGBA fg = sel ? ColorRGBA(255, 255, 255) : pal.textPrimary;
            ColorRGBA bgTxt = sel ? ColorRGBA(255, 255, 255) : pal.romm200;
            fb.drawText(16, y + 5, fg, PadLayout::actionName(i), 1, 126);
            fb.drawText(148, y + 5, bgTxt, PadLayout::bindingName(layout_.bindings[i]), 1, 92);
        }

        std::string status = notice_;
        if (status.empty() && loadFailed_) status = "Load failed - using defaults";
        if (status.empty()) status = "SEL alone sends Back on release";
        fb.drawTextCentered(128, 155, pal.textSecondary, status, 1, 232);

        auto drawMiniBtn = [&](RectI r, const char* label, ColorRGBA bg) {
            fb.fillRoundedRect(r.x, r.y, r.w, r.h, bg);
            fb.drawRectBorder(r.x, r.y, r.w, r.h, pal.cardBorder());
            fb.drawTextCentered(r.x + r.w / 2, r.y + 4, ColorRGBA(255, 255, 255), label, 1, r.w - 4);
        };
        drawMiniBtn({12, 166, 72, 16}, "A:Set", pal.romm500);
        drawMiniBtn({90, 166, 72, 16}, "Y:Clear", pal.stageLo);
        drawMiniBtn({168, 166, 76, 16}, "X:Reset", pal.stageLo);
        return;
    }

    fb.drawText(198, 12, pal.romm200, "B:Back", 1, 48);

    std::string heading = (screen_ == Screen::Reset)
        ? "Reset all bindings?"
        : std::string(PadLayout::actionName(selected_));
    fb.drawText(16, 36, pal.romm200, heading, 1, 224);

    if (screen_ == Screen::Capture) {
        std::string msg;
        std::string hint;
        if (captureState_ == BindingCapture::State::Release) {
            msg = "Release all buttons...";
        } else if (captureState_ == BindingCapture::State::Invalid) {
            msg = "Invalid combo - release & retry";
        } else if (selected_ >= PadLayout::kButtons) {
            msg = "Press any D-Pad direction, alone or with SELECT.";
            hint = "Hold SELECT first for a chord. Release to finish.";
        } else {
            msg = "Press a button, alone or with SELECT.";
            hint = "Hold SELECT first for a chord. Release to finish.";
        }
        fb.drawTextWrapped(16, 58, 224, 3, 12, pal.textPrimary, msg);
        if (!hint.empty()) {
            fb.drawTextWrapped(16, 98, 224, 3, 11, pal.textSecondary, hint);
        }
        unsigned secs = nowMs < deadlineMs_ ? static_cast<unsigned>((deadlineMs_ - nowMs + 999) / 1000) : 0;
        std::string cancelLbl = "Tap to Cancel (" + std::to_string(secs) + "s)";
        fb.fillRoundedRect(16, 156, 224, 24, pal.stageLo);
        fb.drawRectBorder(16, 156, 224, 24, pal.cardBorder());
        fb.drawTextCentered(128, 164, pal.textPrimary, cancelLbl, 1, 216);
        return;
    }

    if (screen_ == Screen::Reset || screen_ == Screen::Clear) {
        std::string msg = (screen_ == Screen::Reset)
            ? "Restore all 18 Xbox stream bindings to DSi defaults?"
            : ("Clear " + PadLayout::bindingName(layout_.bindings[selected_]) + " from this action?");
        fb.drawTextWrapped(16, 62, 224, 4, 12, pal.textPrimary, msg);

        fb.fillRoundedRect(14, 138, 110, 24, screen_ == Screen::Reset ? pal.badgeWarning() : pal.romm500);
        fb.drawRectBorder(14, 138, 110, 24, pal.romm200);
        fb.drawTextCentered(69, 146, ColorRGBA(255, 255, 255),
                            screen_ == Screen::Reset ? "A: Reset" : "A: Clear", 1, 102);

        fb.fillRoundedRect(132, 138, 110, 24, pal.stageLo);
        fb.drawRectBorder(132, 138, 110, 24, pal.cardBorder());
        fb.drawTextCentered(187, 146, pal.textPrimary, "B: Cancel", 1, 102);
        return;
    }

    // Review or Conflict
    const bool isConflict = (screen_ == Screen::Conflict);
    fb.drawTextWrapped(16, 56, 224, 2, 12, pal.textPrimary,
                       "New input: " + PadLayout::bindingName(capture_.binding()));
    if (isConflict) {
        fb.drawTextWrapped(16, 86, 224, 3, 12, pal.badgeWarning(),
                           "Will unbind: " + conflictSummary(conflictMask_));
    } else {
        fb.drawTextWrapped(16, 86, 224, 2, 12, pal.textSecondary,
                           "Previous: " + PadLayout::bindingName(layout_.bindings[selected_]));
    }

    fb.fillRoundedRect(14, 136, 110, 22, isConflict ? pal.badgeWarning() : pal.badgeSuccess());
    fb.drawRectBorder(14, 136, 110, 22, pal.romm200);
    fb.drawTextCentered(69, 143, ColorRGBA(255, 255, 255),
                        isConflict ? "X: Replace" : "A: Save", 1, 102);

    fb.fillRoundedRect(132, 136, 110, 22, pal.romm500);
    fb.drawRectBorder(132, 136, 110, 22, pal.cardBorder());
    fb.drawTextCentered(187, 143, ColorRGBA(255, 255, 255),
                        isConflict ? "A: Retry" : "Y: Retry", 1, 102);

    fb.fillRoundedRect(14, 162, 228, 18, pal.stageLo);
    fb.drawRectBorder(14, 162, 228, 18, pal.cardBorder());
    fb.drawTextCentered(128, 167, pal.textSecondary, "B: Cancel", 1, 216);
}

} // namespace rommdsi
