#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>

namespace romm::player {

inline std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

inline bool containsAny(std::string_view haystack, std::initializer_list<std::string_view> needles) {
    for (std::string_view needle : needles) {
        if (haystack.find(needle) != std::string_view::npos) return true;
    }
    return false;
}

inline std::optional<int> steamVirtualControllerIndex(std::string_view name) {
    constexpr std::string_view prefix = "Microsoft X-Box 360 pad ";
    if (name.size() <= prefix.size() || name.substr(0, prefix.size()) != prefix) {
        return std::nullopt;
    }
    int index = -1;
    const char* begin = name.data() + prefix.size();
    const char* end = name.data() + name.size();
    const auto parsed = std::from_chars(begin, end, index);
    if (parsed.ec != std::errc{} || parsed.ptr != end || index < 0) {
        return std::nullopt;
    }
    return index;
}

inline bool controllerSlotNameMatches(
    std::string_view requested,
    std::string_view sdlGamepadName,
    std::string_view sdlJoystickName,
    int sdlGamepadOrdinal
) {
    if (requested == sdlGamepadName || requested == sdlJoystickName) return true;

    // Linux JInput uses the evdev name while SDL's HIDAPI gives Sony pads a
    // product-family name for the same physical controller.
    if (requested == "Wireless Controller" &&
        (sdlGamepadName == "PS4 Controller" || sdlJoystickName == "PS4 Controller")) {
        return true;
    }

    // Under Steam Input, JInput sees numbered virtual Xbox pads while SDL
    // suppresses those duplicates and exposes the underlying physical pads.
    const auto steamIndex = steamVirtualControllerIndex(requested);
    if (steamIndex.has_value()) {
        return *steamIndex == sdlGamepadOrdinal;
    }

    // macOS GameController.framework exposes product-family names (e.g.
    // "Xbox One Controller", "DualSense Controller", "DualShock 4 Controller",
    // "Nintendo Switch Pro Controller") while SDL3 HIDAPI uses model-specific
    // names (e.g. "Xbox Series X Controller", "PS5 Controller", "PS4 Controller").
    const std::string reqLower = toLowerAscii(requested);
    const std::string padLower = toLowerAscii(sdlGamepadName);
    const std::string joyLower = toLowerAscii(sdlJoystickName);
    auto bothInFamily = [&](std::initializer_list<std::string_view> tokens) {
        return containsAny(reqLower, tokens) &&
               (containsAny(padLower, tokens) || containsAny(joyLower, tokens));
    };
    if (bothInFamily({"xbox", "x-box"})) return true;
    if (bothInFamily({"dualsense", "ps5"})) return true;
    if (bothInFamily({"dualshock 4", "ps4"})) return true;
    if (bothInFamily({"switch pro", "joy-con", "nintendo switch"})) return true;

    return false;
}

}  // namespace romm::player
