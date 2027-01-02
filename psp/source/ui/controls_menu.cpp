#include "controls_menu.hpp"
#include "../stream/psp_sync.hpp"

#include <algorithm>
#include <pspctrl.h>

namespace rommpsp {
namespace {
struct KeyInfo {
    uint32_t mask;
    PadKey key;
    const char* name;
};
constexpr KeyInfo keys[] = {
    {PSP_CTRL_CROSS, PadKey::Cross, "Cross"}, {PSP_CTRL_CIRCLE, PadKey::Circle, "Circle"},
    {PSP_CTRL_SQUARE, PadKey::Square, "Square"}, {PSP_CTRL_TRIANGLE, PadKey::Triangle, "Triangle"},
    {PSP_CTRL_LTRIGGER, PadKey::L, "L"}, {PSP_CTRL_RTRIGGER, PadKey::R, "R"},
    {PSP_CTRL_START, PadKey::Start, "Start"}, {PSP_CTRL_SELECT, PadKey::Select, "Select"},
    {PSP_CTRL_UP, PadKey::Up, "D-pad Up"}, {PSP_CTRL_DOWN, PadKey::Down, "D-pad Down"},
    {PSP_CTRL_LEFT, PadKey::Left, "D-pad Left"}, {PSP_CTRL_RIGHT, PadKey::Right, "D-pad Right"},
    {0, PadKey::Nub, "Analog nub"}
};

std::string bindingName(uint16_t binding) {
    if (!binding) return "Unbound";
    for (const auto& key : keys) {
        if (binding == bit(key.key)) return key.name;
        if (key.key != PadKey::Select && binding == chord(key.key)) return std::string("SELECT + ") + key.name;
    }
    return "Invalid binding";
}

const char* actionName(bool stream, int action) {
    static const char* const xbox[] = {
        "A", "B", "X", "Y", "Left bumper (LB)", "Right bumper (RB)", "Left trigger (LT)", "Right trigger (RT)",
        "Back", "Start", "Left stick click (L3)", "Right stick click (R3)", "D-pad Up", "D-pad Down",
        "D-pad Left", "D-pad Right", "Left stick", "Right stick"
    };
    static const char* const retro[] = {
        "B", "A", "Y", "X", "L", "R", "L2", "R2", "Select", "Start", "L3", "R3",
        "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right"
    };
    return stream ? xbox[action] : retro[action];
}
} // namespace

PadInput padInput(uint32_t buttons, int x, int y) {
    PadInput input{0, x, y};
    for (const auto& key : keys) {
        if (buttons & key.mask) input.keys |= bit(key.key);
    }
    return input;
}

void ControlsMenu::openPicker(const std::string& dataDir, bool legacySwap) {
    dataDir_ = dataDir;
    legacySwap_ = legacySwap;
    cores_.clear();
    for (const auto& emu : EmulatorRegistry::allEmulators()) {
        if (emu.strategy == LaunchStrategy::BuiltinLibretro) cores_.push_back(&emu);
    }
    profile_ = 0;
    screen_ = Screen::Picker;
}

void ControlsMenu::load(const std::string& dataDir, const std::string& coreId, bool legacySwap) {
    const bool stream = coreId.empty();
    path_ = dataDir + "/controls_" + (stream ? "stream" : coreId) + ".json";
    title_ = stream ? "All streams" : coreId;
    layout_ = PadLayout(stream, legacySwap);
    loadFailed_ = !layout_.load(path_);
}

void ControlsMenu::open() {
    action_ = 0;
    screen_ = Screen::Actions;
    notice_.clear();
}

void ControlsMenu::listen() {
    capture_ = {};
    state_ = BindingCapture::State::Release;
    deadline_ = pspNowMs() + 10000;
    screen_ = Screen::Capture;
}

void ControlsMenu::save(const PadLayout& next) {
    if (next.save(path_)) {
        layout_ = next;
        loadFailed_ = false;
        notice_ = "Saved";
    } else {
        notice_ = "Save failed - previous layout kept";
    }
    screen_ = Screen::Actions;
}

void ControlsMenu::update(uint32_t down, PadInput input) {
    if (screen_ == Screen::Capture) {
        if (pspNowMs() >= deadline_) {
            notice_ = "Capture timed out - no changes";
            screen_ = Screen::Actions;
            return;
        }
        state_ = capture_.update(input, action_ >= PadLayout::kButtons);
        if (state_ == BindingCapture::State::Complete) {
            conflict_ = layout_.conflict(action_, capture_.binding());
            screen_ = conflict_ < 0 ? Screen::Review : Screen::Conflict;
        }
        return;
    }
    if (down & PSP_CTRL_CIRCLE) {
        if (screen_ == Screen::Picker || (screen_ == Screen::Actions && cores_.empty())) close();
        else if (screen_ == Screen::Actions) screen_ = Screen::Picker;
        else screen_ = Screen::Actions;
        return;
    }
    if (screen_ == Screen::Picker || screen_ == Screen::Actions) {
        const bool picker = screen_ == Screen::Picker;
        int& row = picker ? profile_ : action_;
        int count = picker ? static_cast<int>(cores_.size()) + 1 : layout_.count();
        if (down & PSP_CTRL_UP) row = (row + count - 1) % count;
        if (down & PSP_CTRL_DOWN) row = (row + 1) % count;
        if (down) notice_.clear();
        if (picker) {
            if (down & PSP_CTRL_CROSS) {
                load(dataDir_, profile_ ? cores_[profile_ - 1]->builtinCoreId : "", legacySwap_);
                if (profile_) title_ = cores_[profile_ - 1]->displayName;
                open();
            }
        } else if (down & PSP_CTRL_CROSS) {
            listen();
        } else if (down & PSP_CTRL_SQUARE) {
            screen_ = Screen::Clear;
        } else if (down & PSP_CTRL_TRIANGLE) {
            screen_ = Screen::Reset;
        }
        return;
    }
    if (screen_ == Screen::Review || screen_ == Screen::Conflict) {
        const bool replace = screen_ == Screen::Conflict;
        if (down & (replace ? PSP_CTRL_CROSS : PSP_CTRL_SQUARE)) {
            listen();
        } else if (down & (replace ? PSP_CTRL_TRIANGLE : PSP_CTRL_CROSS)) {
            PadLayout next = layout_;
            if (next.assign(action_, capture_.binding(), replace)) save(next);
            else {
                notice_ = "Invalid input - not saved";
                screen_ = Screen::Actions;
            }
        }
    } else if (down & PSP_CTRL_CROSS) {
        if (screen_ == Screen::Reset) save(PadLayout(layout_.stream));
        else if (screen_ == Screen::Clear) {
            PadLayout next = layout_;
            next.bindings[action_] = 0;
            save(next);
        }
    }
}

void ControlsMenu::draw(GuGraphics& gfx, const RommPalette& pal) const {
    const bool picker = screen_ == Screen::Picker;
    gfx.fillRect(10, 7, 460, 258, pal.nightLo);
    gfx.drawRectOutline(10, 7, 460, 258, pal.romm400, 1);
    gfx.fillRect(11, 8, 458, 21, pal.romm600);
    gfx.drawTextClipped(22, 15, 435, picker ? "Controls - Choose a layout" : "Controls - " + title_,
                        ColorRGBA(255, 255, 255, 255));
    std::string footer;
    if (picker || screen_ == Screen::Actions) {
        int count = picker ? static_cast<int>(cores_.size()) + 1 : layout_.count();
        int selected = picker ? profile_ : action_;
        int first = std::clamp(selected - 4, 0, std::max(0, count - 10));
        gfx.drawText(24, 36, picker ? "Layout" : (layout_.stream ? "Xbox action" : "RetroPad action"), pal.romm200);
        if (!picker) gfx.drawText(252, 36, "PSP input", pal.romm200);
        gfx.drawText(410, 36, std::to_string(selected + 1) + "/" + std::to_string(count), pal.textSecondary);
        for (int i = first; i < std::min(first + 10, count); ++i) {
            int y = 48 + (i - first) * 18;
            if (i == selected) gfx.fillRect(18, y, 444, 16, pal.romm500);
            auto color = i == selected ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary;
            if (picker) {
                gfx.drawTextClipped(24, y + 4, 424, i ? cores_[i - 1]->displayName : "All streams", color);
            } else {
                gfx.drawText(24, y + 4, actionName(layout_.stream, i), color);
                gfx.drawText(252, y + 4, bindingName(layout_.bindings[i]), color);
            }
        }
        std::string status = picker ? "External emulators have their own controls." : notice_;
        if (!picker && status.empty() && loadFailed_) status = "Layout unreadable - using defaults";
        if (status.empty()) status = layout_.stream ? "SELECT alone fires on release when shortcuts are set."
                                                  : "Analog nub also follows the D-pad.";
        gfx.drawTextClipped(24, 232, 432, status, pal.romm200);
        footer = picker ? "X: Open    O: Back" : "X: Assign    Square: Clear    Triangle: Reset layout    O: Back";
    } else {
        std::string heading = actionName(layout_.stream, action_);
        std::string message, detail;
        if (screen_ == Screen::Capture) {
            if (state_ == BindingCapture::State::Release) message = "Release all buttons and center the nub";
            else if (state_ == BindingCapture::State::Invalid) message = "Invalid input - release and try again";
            else message = action_ >= PadLayout::kButtons ? "Move the nub, alone or with SELECT" : "Press a button, alone or with SELECT";
            detail = "For a shortcut, hold SELECT first. Release to finish.";
            auto now = pspNowMs();
            footer = "Waiting cancels in " + std::to_string(now < deadline_ ? (deadline_ - now + 999) / 1000 : 0) + "s";
        } else if (screen_ == Screen::Reset) {
            heading = "Reset entire layout?";
            message = "Restore all default bindings for " + title_ + "?";
            footer = "X: Reset and save    O: Cancel";
        } else if (screen_ == Screen::Clear) {
            message = "Clear " + bindingName(layout_.bindings[action_]) + " from this action?";
            footer = "X: Clear and save    O: Cancel";
        } else {
            message = "New input: " + bindingName(capture_.binding());
            if (screen_ == Screen::Conflict) {
                detail = std::string("Replace will unbind: ") + actionName(layout_.stream, conflict_);
                footer = "X: Retry    Triangle: Replace and save    O: Cancel";
            } else {
                detail = "Previous input: " + bindingName(layout_.bindings[action_]);
                footer = "X: Save    Square: Retry    O: Cancel";
            }
        }
        gfx.drawText(28, 68, heading, pal.romm200, 1.4f);
        gfx.drawTextClipped(28, 112, 420, message, pal.textPrimary);
        gfx.drawTextClipped(28, 146, 420, detail, pal.textSecondary);
    }
    gfx.drawTextClipped(24, 249, 432, footer, pal.textPrimary);
}

} // namespace rommpsp
