// sdl_input.cpp — SDL3 keyboard + gamepad → four-port RetroPad state.
//
// See sdl_input.h for the port-assignment and key-mapping contract. All
// SDL calls here run on the main thread only (event handling, per-frame
// polling, and updateSession), so no synchronization is needed inside this
// class; EmulationSession::updateInputState() is itself safe from any
// thread other than the emulation thread.
#include "native/player/sdl_input.h"

#include <libretro.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

#include "emulation_session.h"
#include "native/player/controller_slot_match.h"
#include "native/player/pause_chord.h"

namespace romm::player {
namespace {

// A small deadzone (~12% of full scale) so a resting stick does not drift
// into the first few RETRO_DEVICE_ID_ANALOG steps.
constexpr Sint16 kAxisDeadzone = 4096;

// Half-scale level an axis must reach (in the bound polarity's direction,
// after deadzone) to count as "pressed" for a slot bound to an axis half.
constexpr Sint16 kAxisBindLevel = 16384;

// The binding table names physical controls in platform-neutral terms
// (LINUX_X64.md section 11.9 — no SDL constants in the model); this file is
// the single translation point to SDL enums.
SDL_GamepadButton toSdlButton(PadButton button) {
    switch (button) {
        case PadButton::kSouth: return SDL_GAMEPAD_BUTTON_SOUTH;
        case PadButton::kEast: return SDL_GAMEPAD_BUTTON_EAST;
        case PadButton::kWest: return SDL_GAMEPAD_BUTTON_WEST;
        case PadButton::kNorth: return SDL_GAMEPAD_BUTTON_NORTH;
        case PadButton::kBack: return SDL_GAMEPAD_BUTTON_BACK;
        case PadButton::kStart: return SDL_GAMEPAD_BUTTON_START;
        case PadButton::kLeftShoulder: return SDL_GAMEPAD_BUTTON_LEFT_SHOULDER;
        case PadButton::kRightShoulder: return SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
        case PadButton::kDpadUp: return SDL_GAMEPAD_BUTTON_DPAD_UP;
        case PadButton::kDpadDown: return SDL_GAMEPAD_BUTTON_DPAD_DOWN;
        case PadButton::kDpadLeft: return SDL_GAMEPAD_BUTTON_DPAD_LEFT;
        case PadButton::kDpadRight: return SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
        case PadButton::kLeftStick: return SDL_GAMEPAD_BUTTON_LEFT_STICK;
        case PadButton::kRightStick: return SDL_GAMEPAD_BUTTON_RIGHT_STICK;
    }
    return SDL_GAMEPAD_BUTTON_SOUTH;  // unreachable
}

SDL_GamepadAxis toSdlAxis(PadAxis axis) {
    switch (axis) {
        case PadAxis::kLeftX: return SDL_GAMEPAD_AXIS_LEFTX;
        case PadAxis::kLeftY: return SDL_GAMEPAD_AXIS_LEFTY;
        case PadAxis::kRightX: return SDL_GAMEPAD_AXIS_RIGHTX;
        case PadAxis::kRightY: return SDL_GAMEPAD_AXIS_RIGHTY;
        case PadAxis::kLeftTrigger: return SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
        case PadAxis::kRightTrigger: return SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
    }
    return SDL_GAMEPAD_AXIS_LEFTX;  // unreachable
}

// The binding table's slot bit positions must match the libretro ABI exactly
// (poll() uses them to set the core's button mask).
static_assert(kJoypadBitB == RETRO_DEVICE_ID_JOYPAD_B, "slot bits drifted from libretro");
static_assert(kJoypadBitY == RETRO_DEVICE_ID_JOYPAD_Y, "slot bits drifted from libretro");
static_assert(kJoypadBitSelect == RETRO_DEVICE_ID_JOYPAD_SELECT, "slot bits drifted from libretro");
static_assert(kJoypadBitStart == RETRO_DEVICE_ID_JOYPAD_START, "slot bits drifted from libretro");
static_assert(kJoypadBitUp == RETRO_DEVICE_ID_JOYPAD_UP, "slot bits drifted from libretro");
static_assert(kJoypadBitDown == RETRO_DEVICE_ID_JOYPAD_DOWN, "slot bits drifted from libretro");
static_assert(kJoypadBitLeft == RETRO_DEVICE_ID_JOYPAD_LEFT, "slot bits drifted from libretro");
static_assert(kJoypadBitRight == RETRO_DEVICE_ID_JOYPAD_RIGHT, "slot bits drifted from libretro");
static_assert(kJoypadBitA == RETRO_DEVICE_ID_JOYPAD_A, "slot bits drifted from libretro");
static_assert(kJoypadBitX == RETRO_DEVICE_ID_JOYPAD_X, "slot bits drifted from libretro");
static_assert(kJoypadBitL == RETRO_DEVICE_ID_JOYPAD_L, "slot bits drifted from libretro");
static_assert(kJoypadBitR == RETRO_DEVICE_ID_JOYPAD_R, "slot bits drifted from libretro");
static_assert(kJoypadBitL2 == RETRO_DEVICE_ID_JOYPAD_L2, "slot bits drifted from libretro");
static_assert(kJoypadBitR2 == RETRO_DEVICE_ID_JOYPAD_R2, "slot bits drifted from libretro");
static_assert(kJoypadBitL3 == RETRO_DEVICE_ID_JOYPAD_L3, "slot bits drifted from libretro");
static_assert(kJoypadBitR3 == RETRO_DEVICE_ID_JOYPAD_R3, "slot bits drifted from libretro");

}  // namespace

SdlInput::SdlInput(
    const std::optional<std::array<std::optional<std::string>, kPorts>>& controllerSlots
) : controllerSlots_(controllerSlots) {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids != nullptr) {
        std::vector<bool> used(static_cast<std::size_t>(count), false);
        if (controllerSlots.has_value()) {
            for (int port = 0; port < kPorts; ++port) {
                const auto& requested = (*controllerSlots)[port];
                if (!requested.has_value()) continue;
                int gamepadOrdinal = -1;
                for (int i = 0; i < count; ++i) {
                    if (used[static_cast<std::size_t>(i)] || !SDL_IsGamepad(ids[i])) continue;
                    ++gamepadOrdinal;
                    const char* gamepadName = SDL_GetGamepadNameForID(ids[i]);
                    const char* joystickName = SDL_GetJoystickNameForID(ids[i]);
                    if (controllerSlotNameMatches(
                            *requested,
                            gamepadName != nullptr ? gamepadName : "",
                            joystickName != nullptr ? joystickName : "",
                            gamepadOrdinal)) {
                        openGamepad(port, ids[i]);
                        used[static_cast<std::size_t>(i)] = gamepads_[port].gamepad != nullptr;
                        break;
                    }
                }
            }
            // Fallback pass: if a requested slot still has no gamepad (e.g.
            // platform UI framework and SDL HIDAPI disagree on a third-party
            // controller's name), bind the first unused connected SDL gamepad
            // so the player is not left without input.
            for (int port = 0; port < kPorts; ++port) {
                const auto& requested = (*controllerSlots)[port];
                if (!requested.has_value() || gamepads_[port].gamepad != nullptr) continue;
                for (int i = 0; i < count; ++i) {
                    if (used[static_cast<std::size_t>(i)] || !SDL_IsGamepad(ids[i])) continue;
                    openGamepad(port, ids[i]);
                    used[static_cast<std::size_t>(i)] = gamepads_[port].gamepad != nullptr;
                    if (gamepads_[port].gamepad != nullptr) break;
                }
                if (gamepads_[port].gamepad == nullptr) {
                    std::fprintf(
                        stderr, "warning: requested controller '%s' did not match an SDL gamepad\n",
                        requested->c_str());
                }
            }
        } else {
            for (int i = 0; i < count; ++i) {
                const int port = findFreePort();
                if (port < 0) break;
                if (!SDL_IsGamepad(ids[i])) continue;
                openGamepad(port, ids[i]);
            }
        }
        SDL_free(ids);
    }
    refreshMenuGamepads();
}

SdlInput::~SdlInput() {
    for (int port = 0; port < kPorts; ++port) {
        if (gamepads_[port].gamepad != nullptr) {
            SDL_CloseGamepad(gamepads_[port].gamepad);
            gamepads_[port].gamepad = nullptr;
        }
    }
    for (const auto& [id, gamepad] : menuGamepads_) {
        (void)id;
        SDL_CloseGamepad(gamepad);
    }
    menuGamepads_.clear();
}

int SdlInput::findFreePort() const {
    for (int port = 0; port < kPorts; ++port) {
        if (gamepads_[port].gamepad == nullptr) return port;
    }
    return -1;
}

void SdlInput::openGamepad(int port, SDL_JoystickID instanceId) {
    if (port < 0 || port >= kPorts || gamepads_[port].gamepad != nullptr) return;
    SDL_Gamepad* gamepad = nullptr;
    const auto menuGamepad = menuGamepads_.find(instanceId);
    if (menuGamepad != menuGamepads_.end()) {
        gamepad = menuGamepad->second;
        menuGamepads_.erase(menuGamepad);
    } else {
        gamepad = SDL_OpenGamepad(instanceId);
    }
    if (gamepad == nullptr) {
        // The device vanished between enumeration and open — leave the
        // slot free and move on.
        std::fprintf(
            stderr, "warning: SDL_OpenGamepad failed for port %d: %s\n",
            port + 1, SDL_GetError());
        return;
    }
    gamepads_[port].gamepad = gamepad;
    std::fprintf(
        stderr, "info: assigned SDL gamepad '%s' to player %d\n",
        SDL_GetGamepadName(gamepad), port + 1);
}

void SdlInput::closeGamepad(int port) {
    if (port < 0 || port >= kPorts) return;
    if (gamepads_[port].gamepad != nullptr) {
        SDL_Gamepad* gamepad = gamepads_[port].gamepad;
        const SDL_JoystickID id = SDL_GetGamepadID(gamepad);
        gamepads_[port].gamepad = nullptr;
        if (SDL_GamepadConnected(gamepad)) {
            menuGamepads_[id] = gamepad;
        } else {
            SDL_CloseGamepad(gamepad);
            menuPrevButtons_.erase(id);
        }
    }
    // Neutralize the port so the core never sees a stuck button after the
    // pad goes away.
    ports_[port] = PortState{};
}

int16_t SdlInput::applyDeadzone(Sint16 value) {
    if (value > -kAxisDeadzone && value < kAxisDeadzone) return 0;
    return value;
}

void SdlInput::handleEvent(const SDL_Event& event) {
    switch (event.type) {
        case SDL_EVENT_GAMEPAD_ADDED: {
            if (controllerSlots_.has_value()) {
                refreshGamepads();
            } else {
                const int port = findFreePort();
                if (port >= 0) openGamepad(port, event.gdevice.which);
            }
            refreshMenuGamepads();
            break;
        }
        case SDL_EVENT_GAMEPAD_REMOVED: {
            for (int port = 0; port < kPorts; ++port) {
                if (gamepads_[port].gamepad != nullptr &&
                    SDL_GetGamepadID(gamepads_[port].gamepad) == event.gdevice.which) {
                    closeGamepad(port);
                    break;
                }
            }
            refreshMenuGamepads();
            break;
        }
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            const int scancode = static_cast<int>(event.key.scancode);
            if (validKeyboardScancode(scancode)) {
                heldScancodes_[static_cast<size_t>(scancode)] =
                    event.type == SDL_EVENT_KEY_DOWN;
            }
            break;
        }
        default:
            break;
    }
}

void SdlInput::refreshGamepads() {
    for (int port = 0; port < kPorts; ++port) {
        SDL_Gamepad* gamepad = gamepads_[port].gamepad;
        if (gamepad != nullptr && !SDL_GamepadConnected(gamepad)) {
            closeGamepad(port);
        }
    }

    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids == nullptr) return;
    if (controllerSlots_.has_value()) {
        for (int port = 0; port < kPorts; ++port) {
            if (gamepads_[port].gamepad != nullptr ||
                !(*controllerSlots_)[port].has_value()) {
                continue;
            }
            int gamepadOrdinal = -1;
            for (int i = 0; i < count; ++i) {
                if (!SDL_IsGamepad(ids[i])) continue;
                ++gamepadOrdinal;
                bool alreadyOpen = false;
                for (const auto& slot : gamepads_) {
                    if (slot.gamepad != nullptr &&
                        SDL_GetGamepadID(slot.gamepad) == ids[i]) {
                        alreadyOpen = true;
                        break;
                    }
                }
                const char* gamepadName = SDL_GetGamepadNameForID(ids[i]);
                const char* joystickName = SDL_GetJoystickNameForID(ids[i]);
                const bool nameMatches = controllerSlotNameMatches(
                    *(*controllerSlots_)[port],
                    gamepadName != nullptr ? gamepadName : "",
                    joystickName != nullptr ? joystickName : "",
                    gamepadOrdinal);
                if (!alreadyOpen && nameMatches) {
                    openGamepad(port, ids[i]);
                    break;
                }
            }
        }
        // Fallback pass for hot-plugged controllers whose SDL name differs from
        // the desktop UI framework's reported name.
        for (int port = 0; port < kPorts; ++port) {
            if (gamepads_[port].gamepad != nullptr ||
                !(*controllerSlots_)[port].has_value()) {
                continue;
            }
            for (int i = 0; i < count; ++i) {
                if (!SDL_IsGamepad(ids[i])) continue;
                bool alreadyOpen = false;
                for (const auto& slot : gamepads_) {
                    if (slot.gamepad != nullptr &&
                        SDL_GetGamepadID(slot.gamepad) == ids[i]) {
                        alreadyOpen = true;
                        break;
                    }
                }
                if (!alreadyOpen) {
                    openGamepad(port, ids[i]);
                    if (gamepads_[port].gamepad != nullptr) break;
                }
            }
        }
    } else {
        for (int i = 0; i < count; ++i) {
            if (!SDL_IsGamepad(ids[i])) continue;
            bool alreadyOpen = false;
            for (int port = 0; port < kPorts; ++port) {
                if (gamepads_[port].gamepad != nullptr &&
                    SDL_GetGamepadID(gamepads_[port].gamepad) == ids[i]) {
                    alreadyOpen = true;
                    break;
                }
            }
            if (alreadyOpen) continue;
            const int port = findFreePort();
            if (port < 0) break;
            openGamepad(port, ids[i]);
        }
    }
    SDL_free(ids);
    refreshMenuGamepads();
}

void SdlInput::refreshMenuGamepads() {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids == nullptr) return;
    std::vector<SDL_JoystickID> present(ids, ids + count);

    for (auto it = menuGamepads_.begin(); it != menuGamepads_.end();) {
        if (std::find(present.begin(), present.end(), it->first) == present.end()) {
            SDL_CloseGamepad(it->second);
            menuPrevButtons_.erase(it->first);
            it = menuGamepads_.erase(it);
        } else {
            ++it;
        }
    }
    for (SDL_JoystickID id : present) {
        bool assigned = false;
        for (const auto& slot : gamepads_) {
            if (slot.gamepad != nullptr && SDL_GetGamepadID(slot.gamepad) == id) {
                assigned = true;
                break;
            }
        }
        if (!assigned && menuGamepads_.find(id) == menuGamepads_.end()) {
            if (SDL_Gamepad* gamepad = SDL_OpenGamepad(id); gamepad != nullptr) {
                menuGamepads_[id] = gamepad;
            }
        }
    }
    SDL_free(ids);
}

int SdlInput::connectedGamepadCount() const {
    return static_cast<int>(std::count_if(
        gamepads_.begin(),
        gamepads_.end(),
        [](const GamepadSlot& slot) { return slot.gamepad != nullptr; }));
}

std::string SdlInput::gamepadDisplayName(int port) const {
    if (!hasGamepad(port)) return "No controller";
    SDL_Gamepad* gamepad = gamepads_[port].gamepad;
    const char* name = SDL_GetGamepadName(gamepad);
    const std::string base = name != nullptr && *name != '\0' ? name : "Game controller";

    int ordinal = 0;
    int matching = 0;
    for (const auto& slot : gamepads_) {
        if (slot.gamepad == nullptr) continue;
        const char* otherName = SDL_GetGamepadName(slot.gamepad);
        if (otherName != nullptr && base == otherName) {
            ++matching;
            if (slot.gamepad == gamepad) ordinal = matching;
        }
    }
    return matching > 1 ? base + " " + std::to_string(ordinal) : base;
}

void SdlInput::cycleGamepadForPort(int port, int direction) {
    if (port < 0 || port >= kPorts || direction == 0) return;

    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids == nullptr) return;

    const SDL_JoystickID currentId = hasGamepad(port)
        ? SDL_GetGamepadID(gamepads_[port].gamepad) : 0;
    int currentChoice = 0;  // Choice zero is intentionally "No controller".
    for (int i = 0; i < count; ++i) {
        if (ids[i] == currentId) {
            currentChoice = i + 1;
            break;
        }
    }
    const int choiceCount = count + 1;
    const int nextChoice =
        (currentChoice + (direction < 0 ? -1 : 1) + choiceCount) % choiceCount;
    const SDL_JoystickID nextId = nextChoice == 0 ? 0 : ids[nextChoice - 1];
    int sourcePort = -1;
    if (nextId != 0) {
        for (int candidate = 0; candidate < kPorts; ++candidate) {
            if (hasGamepad(candidate) &&
                SDL_GetGamepadID(gamepads_[candidate].gamepad) == nextId) {
                sourcePort = candidate;
                break;
            }
        }
    }

    if (sourcePort >= 0) {
        std::swap(gamepads_[port], gamepads_[sourcePort]);
    } else {
        closeGamepad(port);
        if (nextId != 0) openGamepad(port, nextId);
    }

    if (!controllerSlots_.has_value()) {
        controllerSlots_ =
            std::array<std::optional<std::string>, kPorts>{};
    }
    for (int assignedPort = 0; assignedPort < kPorts; ++assignedPort) {
        if (!hasGamepad(assignedPort)) {
            (*controllerSlots_)[assignedPort] = std::nullopt;
            continue;
        }
        const char* name = SDL_GetGamepadName(gamepads_[assignedPort].gamepad);
        (*controllerSlots_)[assignedPort] =
            name != nullptr ? std::optional<std::string>(name) : std::nullopt;
    }
    SDL_free(ids);
    refreshMenuGamepads();
    resetMenuEdges();
}

void SdlInput::poll() {
    const Uint64 now = SDL_GetTicks();
    if (now - lastGamepadRefreshMs_ >= 1000) {
        refreshGamepads();
        lastGamepadRefreshMs_ = now;
    }
    const KeyboardRuntimeState keyboard =
        synthesizeKeyboardState(keyboardBindings_, heldScancodes_);
    for (int port = 0; port < kPorts; ++port) {
        SDL_Gamepad* gamepad = gamepads_[port].gamepad;
        PortState& p = ports_[port];

        // Table-driven: each RetroPad slot consults the binding table (the
        // pause menu's Physical Controller Settings editor mutates it at
        // runtime). A slot bound to a button polls that button; a slot bound
        // to an axis half polls the axis in the bound polarity past
        // kAxisBindLevel (after deadzone); an unbound slot never fires. The
        // defaults reproduce the built-in mapping exactly.
        int32_t mask = 0;
        if (gamepad != nullptr) {
            for (int slot = 0; slot < kRetroPadSlotCount; ++slot) {
                const bool pressed =
                    sourcePressed(gamepad, bindings_[port].get(slot)) ||
                    sourcePressed(gamepad, secondaryBindings_[port].get(slot));
                if (pressed) {
                    mask |= (1 << retroPadSlotJoypadBit(slot));
                }
            }
        }

        // Port 0 carries both the gamepad and the keyboard overlay (see
        // header): merge in the event-accumulated keyboard state instead
        // of clobbering it, so keyboard buttons keep working while a pad
        // occupies port 0. Both halves are level truth — the gamepad mask
        // is re-polled fresh each frame and keyboard bits persist only
        // until their KEY_UP event — so a released button clears on the
        // very next poll instead of latching into the accumulator.
        p.buttonsMask = mask | (port == 0 ? keyboard.buttonsMask : 0);

        if (gamepad != nullptr) {
            if (gameCubeBindings_) {
                p.leftX = analogValue(gamepad, port, kSlotSelect);
                p.leftY = analogValue(gamepad, port, kSlotLeftShoulder);
                p.rightX = analogValue(gamepad, port, kSlotLeftStick);
                p.rightY = analogValue(gamepad, port, kSlotRightStick);
            } else {
                p.leftX = applyDeadzone(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX));
                p.leftY = applyDeadzone(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY));
                p.rightX = applyDeadzone(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTX));
                p.rightY = applyDeadzone(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTY));
            }
            p.leftTrigger = analogValue(gamepad, port, kSlotLeftTrigger);
            p.rightTrigger = analogValue(gamepad, port, kSlotRightTrigger);
        } else {
            // No pad on this port: keep the snapshot neutral (closeGamepad
            // already resets the port when a device is removed).
            p.leftX = p.leftY = p.rightX = p.rightY = 0;
            p.leftTrigger = p.rightTrigger = 0;
        }

        if (port == 0) {
            if (keyboard.leftX != 0) p.leftX = keyboard.leftX;
            if (keyboard.leftY != 0) p.leftY = keyboard.leftY;
            if (keyboard.rightX != 0) p.rightX = keyboard.rightX;
            if (keyboard.rightY != 0) p.rightY = keyboard.rightY;
        }
    }
}

void SdlInput::configureForCore(const std::string& coreId) {
    coreId_ = coreId;
    gameCubeBindings_ = coreId == "dolphin";
    playStationBindings_ = coreId == "pcsx_rearmed" || coreId == "lrps2";
    for (int port = 0; port < kPorts; ++port) applyCoreBindingDefaults(port);
    keyboardBindings_.resetForCore(coreId_);
}

void SdlInput::applyCoreBindingDefaults(int port) {
    if (gameCubeBindings_) {
        for (int slot : {kSlotSelect, kSlotLeftShoulder, kSlotLeftStick, kSlotRightStick}) {
            bindings_[port].set(slot, gameCubeAnalogSourceForSlot(slot));
        }
    }
    if (playStationBindings_) {
        for (int slot : {kSlotA, kSlotB, kSlotX, kSlotY}) {
            bindings_[port].set(slot, playStationSourceForSlot(slot));
        }
    }
}

int16_t SdlInput::analogValue(SDL_Gamepad* gamepad, int port, int slot) const {
    const auto read = [gamepad](const BindingSource& source) -> int16_t {
        if (source.kind == BindingSource::Kind::kButton) {
            return SDL_GetGamepadButton(gamepad, toSdlButton(source.button))
                ? std::numeric_limits<int16_t>::max() : 0;
        }
        if (source.kind != BindingSource::Kind::kAxis &&
            source.kind != BindingSource::Kind::kAxisDirection) {
            return 0;
        }
        const int16_t value = applyDeadzone(SDL_GetGamepadAxis(gamepad, toSdlAxis(source.axis)));
        if (source.kind == BindingSource::Kind::kAxis) return value;
        const int directed = static_cast<int>(value) * source.polarity;
        return directed > 0
            ? static_cast<int16_t>(std::min(directed, static_cast<int>(
                  std::numeric_limits<int16_t>::max())))
            : 0;
    };
    const int16_t primary = read(bindings_[port].get(slot));
    const int16_t secondary = read(secondaryBindings_[port].get(slot));
    return std::abs(static_cast<int>(secondary)) > std::abs(static_cast<int>(primary))
        ? secondary : primary;
}

std::optional<int> SdlInput::captureKeyboardScancode(const SDL_Event& event) {
    if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat ||
        event.key.scancode == SDL_SCANCODE_ESCAPE) {
        return std::nullopt;
    }
    const int scancode = static_cast<int>(event.key.scancode);
    return validKeyboardScancode(scancode) ? std::optional<int>(scancode)
                                           : std::nullopt;
}

void SdlInput::updateSession(romm::EmulationSession& session) {
    for (int port = 0; port < kPorts; ++port) {
        const PortState& p = ports_[port];
        session.updateInputState(
            port, p.buttonsMask, p.leftX, p.leftY, p.rightX, p.rightY,
            p.leftTrigger, p.rightTrigger);
    }
}

bool SdlInput::sourcePressed(
    SDL_Gamepad* gamepad,
    const BindingSource& source
) const {
    switch (source.kind) {
        case BindingSource::Kind::kButton:
            return SDL_GetGamepadButton(gamepad, toSdlButton(source.button));
        case BindingSource::Kind::kAxis:
            return false;
        case BindingSource::Kind::kAxisDirection: {
            const Sint16 raw = SDL_GetGamepadAxis(gamepad, toSdlAxis(source.axis));
            const int16_t value = applyDeadzone(raw);
            return source.polarity > 0 ? (value >= kAxisBindLevel)
                                       : (value <= -kAxisBindLevel);
        }
        case BindingSource::Kind::kUnbound:
            return false;
    }
    return false;
}

bool SdlInput::pollPauseTrigger() {
    bool trigger = false;
    const auto pollGamepad = [&](SDL_Gamepad* gamepad, PrevButtons& prev) {
        const bool primary = sourcePressed(gamepad, pauseMenuPrimary_);
        const bool secondary = sourcePressed(gamepad, pauseMenuSecondary_);
        if (pauseChordPressed(
                primary, secondary, prev.pausePrimary, prev.pauseSecondary)) {
            trigger = true;
        }
        prev.pausePrimary = primary;
        prev.pauseSecondary = secondary;
    };
    for (int port = 0; port < kPorts; ++port) {
        SDL_Gamepad* gamepad = gamepads_[port].gamepad;
        if (gamepad == nullptr) continue;
        pollGamepad(gamepad, prevButtons_[port]);
    }
    for (const auto& [id, gamepad] : menuGamepads_) {
        pollGamepad(gamepad, menuPrevButtons_[id]);
    }
    return trigger;
}

PauseMenuActions SdlInput::pollMenuActions() {
    PauseMenuActions actions{};
    const auto pollGamepad = [&](SDL_Gamepad* gamepad, PrevButtons& prev) {
        const bool up = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_UP);
        const bool down = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        const bool left = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        const bool right = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
        const bool south = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_SOUTH);
        const bool east = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_EAST);
        const bool back = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_BACK);
        const bool start = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_START);

        if (up && !prev.up) actions.up = true;
        if (down && !prev.down) actions.down = true;
        if (left && !prev.left) actions.left = true;
        if (right && !prev.right) actions.right = true;
        // A or Start confirms; B or Back cancels (Back is the menu's "back"
        // control, matching Android's quick-Back dismissal).
        if ((south && !prev.south) || (start && !prev.start)) actions.confirm = true;
        if ((east && !prev.east) || (back && !prev.back)) actions.cancel = true;

        prev.up = up;
        prev.down = down;
        prev.left = left;
        prev.right = right;
        prev.south = south;
        prev.east = east;
        prev.back = back;
        prev.start = start;
    };
    for (int port = 0; port < kPorts; ++port) {
        SDL_Gamepad* gamepad = gamepads_[port].gamepad;
        if (gamepad != nullptr) pollGamepad(gamepad, prevButtons_[port]);
    }
    for (const auto& [id, gamepad] : menuGamepads_) {
        pollGamepad(gamepad, menuPrevButtons_[id]);
    }
    return actions;
}

SdlInput::CaptureFrame SdlInput::captureFrame() {
    CaptureFrame frame{};
    for (int port = 0; port < kPorts; ++port) {
        SDL_Gamepad* gamepad = gamepads_[port].gamepad;
        if (gamepad == nullptr) continue;

        CapturePortSample& s = frame.ports[frame.count++];
        s.port = port;
        for (int b = 0; b < kPadButtonCount; ++b) {
            s.buttons[b] = SDL_GetGamepadButton(gamepad, toSdlButton(static_cast<PadButton>(b)));
        }
        // Back edges for the coordinator's quick-cancel / held-clear logic.
        const bool backNow = s.buttons[static_cast<int>(PadButton::kBack)];
        s.backDown = backNow && !prevBackHeld_[port];
        s.backUp = !backNow && prevBackHeld_[port];
        prevBackHeld_[port] = backNow;
        for (int a = 0; a < kPadAxisCount; ++a) {
            const PadAxis axis = static_cast<PadAxis>(a);
            const Sint16 raw = SDL_GetGamepadAxis(gamepad, toSdlAxis(axis));
            // Sticks: -32768..32767 -> ~-1..+1. Triggers: 0..32767 -> 0..+1
            // (unidirectional, like Android's trigger normalization).
            s.axes[a] = static_cast<float>(raw) / 32767.0f;
        }
    }
    return frame;
}

void SdlInput::resetMenuEdges() {
    prevButtons_ = {};
    menuPrevButtons_.clear();
    prevBackHeld_ = {};
    const auto seedGamepad = [&](SDL_Gamepad* gamepad, PrevButtons& prev) {
        prev.up = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_UP);
        prev.down = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        prev.left = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        prev.right = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
        prev.south = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_SOUTH);
        prev.east = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_EAST);
        prev.back = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_BACK);
        prev.start = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_START);
        prev.pausePrimary = sourcePressed(gamepad, pauseMenuPrimary_);
        prev.pauseSecondary = sourcePressed(gamepad, pauseMenuSecondary_);
    };
    for (int port = 0; port < kPorts; ++port) {
        SDL_Gamepad* gamepad = gamepads_[port].gamepad;
        if (gamepad == nullptr) continue;
        seedGamepad(gamepad, prevButtons_[port]);
        prevBackHeld_[port] = prevButtons_[port].back;
    }
    for (const auto& [id, gamepad] : menuGamepads_) {
        seedGamepad(gamepad, menuPrevButtons_[id]);
    }
}

std::string SdlInput::joystickGuidString(int port) const {
    if (!hasGamepad(port)) return "";
    SDL_Joystick* joystick = SDL_GetGamepadJoystick(gamepads_[port].gamepad);
    if (joystick == nullptr) return "";
    char buffer[64] = {};
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(SDL_GetJoystickID(joystick)), buffer,
                     sizeof(buffer));
    return buffer;
}

void SdlInput::reset() {
    heldScancodes_.fill(false);
    for (auto& port : ports_) {
        port = PortState{};
    }
    // Seed edge history too: a held button must not become a fresh press.
    resetMenuEdges();
}

}  // namespace romm::player
