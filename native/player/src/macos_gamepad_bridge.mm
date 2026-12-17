// macos_gamepad_bridge.mm — Minimal C ABI bridge over Apple's GameController
// framework for the macOS Compose Desktop UI.
//
// Why this exists: JInput's 2010 OSXEnvironmentPlugin uses legacy IOHIDDevice
// interfaces that fail on modern macOS Xbox, PlayStation, Switch Pro, and MFi
// controllers (returning kIOReturnUnsupported or 0 components). Apple's
// GameController.framework natively handles all of these controllers and works
// cleanly inside an AWT/Compose JVM process without conflicting with
// NSApplication's delegate (unlike SDL_Init(SDL_INIT_VIDEO)).

#import <Foundation/Foundation.h>
#import <GameController/GameController.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

constexpr uint32_t kBitA = 1u << 0;
constexpr uint32_t kBitB = 1u << 1;
constexpr uint32_t kBitX = 1u << 2;
constexpr uint32_t kBitY = 1u << 3;
constexpr uint32_t kBitL1 = 1u << 4;
constexpr uint32_t kBitR1 = 1u << 5;
constexpr uint32_t kBitL2 = 1u << 6;
constexpr uint32_t kBitR2 = 1u << 7;
constexpr uint32_t kBitSelect = 1u << 8;
constexpr uint32_t kBitStart = 1u << 9;
constexpr uint32_t kBitThumbL = 1u << 10;
constexpr uint32_t kBitThumbR = 1u << 11;
constexpr uint32_t kBitDpadUp = 1u << 12;
constexpr uint32_t kBitDpadDown = 1u << 13;
constexpr uint32_t kBitDpadLeft = 1u << 14;
constexpr uint32_t kBitDpadRight = 1u << 15;

bool isSupportedGamepad(GCController* controller) {
    return controller != nil &&
           (controller.extendedGamepad != nil || controller.microGamepad != nil);
}

NSString* displayNameForController(GCController* controller) {
    NSString* vendor = controller.vendorName;
    NSString* category = controller.productCategory;
    const bool vendorGeneric =
        vendor == nil || vendor.length == 0 ||
        [vendor caseInsensitiveCompare:@"Controller"] == NSOrderedSame ||
        [vendor caseInsensitiveCompare:@"Gamepad"] == NSOrderedSame ||
        [vendor caseInsensitiveCompare:@"Generic Controller"] == NSOrderedSame;
    if (vendorGeneric && category != nil && category.length > 0) {
        if ([category rangeOfString:@"Controller" options:NSCaseInsensitiveSearch].location !=
            NSNotFound) {
            return category;
        }
        return [NSString stringWithFormat:@"%@ Controller", category];
    }
    if (vendor != nil && vendor.length > 0) {
        return vendor;
    }
    if (category != nil && category.length > 0) {
        return category;
    }
    return @"macOS Game Controller";
}

}  // namespace

extern "C" {

void romm_macos_gamepad_init(void) {
    @autoreleasepool {
        static dispatch_once_t onceToken;
        dispatch_once(&onceToken, ^{
            if (@available(macOS 11.3, *)) {
                // Keep monitoring even when a browser window is focused during
                // remote container streaming so the in-stream pause shortcut works.
                GCController.shouldMonitorBackgroundEvents = YES;
            }
            [GCController startWirelessControllerDiscoveryWithCompletionHandler:nil];
        });
    }
}

int romm_macos_gamepad_count(void) {
    @autoreleasepool {
        romm_macos_gamepad_init();
        NSArray<GCController*>* controllers = [GCController controllers];
        int count = 0;
        for (GCController* controller in controllers) {
            if (isSupportedGamepad(controller)) {
                ++count;
            }
        }
        return count;
    }
}

int romm_macos_gamepad_get_info(int index, uint64_t* idOut, char* nameBuf, int nameBufLen) {
    @autoreleasepool {
        if (index < 0) return 0;
        romm_macos_gamepad_init();
        NSArray<GCController*>* controllers = [GCController controllers];
        int current = 0;
        for (GCController* controller in controllers) {
            if (!isSupportedGamepad(controller)) continue;
            if (current == index) {
                if (idOut != nullptr) {
                    *idOut = static_cast<uint64_t>(
                        reinterpret_cast<uintptr_t>((__bridge void*)controller));
                }
                if (nameBuf != nullptr && nameBufLen > 0) {
                    NSString* name = displayNameForController(controller);
                    const char* utf8 = name.UTF8String ? name.UTF8String : "macOS Game Controller";
                    std::snprintf(nameBuf, static_cast<size_t>(nameBufLen), "%s", utf8);
                }
                return 1;
            }
            ++current;
        }
        return 0;
    }
}

// Polls one GCController identified by `controllerId`.
// axesOut must point to 6 floats: [X, Y, RX, RY, LTRIGGER, RTRIGGER], where
// Y/RY follow the RomMulus/W3C/Android convention (+1 = down, -1 = up).
int romm_macos_gamepad_poll(uint64_t controllerId, uint32_t* buttonsMaskOut, float* axesOut) {
    @autoreleasepool {
        if (buttonsMaskOut != nullptr) *buttonsMaskOut = 0;
        if (axesOut != nullptr) {
            for (int i = 0; i < 6; ++i) axesOut[i] = 0.0f;
        }
        NSArray<GCController*>* controllers = [GCController controllers];
        GCController* target = nil;
        for (GCController* controller in controllers) {
            const uint64_t id = static_cast<uint64_t>(
                reinterpret_cast<uintptr_t>((__bridge void*)controller));
            if (id == controllerId) {
                target = controller;
                break;
            }
        }
        if (target == nil) return 0;

        uint32_t mask = 0;
        if (target.extendedGamepad != nil) {
            GCExtendedGamepad* gp = target.extendedGamepad;
            if (gp.buttonA.pressed) mask |= kBitA;
            if (gp.buttonB.pressed) mask |= kBitB;
            if (gp.buttonX.pressed) mask |= kBitX;
            if (gp.buttonY.pressed) mask |= kBitY;
            if (gp.leftShoulder.pressed) mask |= kBitL1;
            if (gp.rightShoulder.pressed) mask |= kBitR1;
            if (gp.leftTrigger.pressed || gp.leftTrigger.value > 0.5f) mask |= kBitL2;
            if (gp.rightTrigger.pressed || gp.rightTrigger.value > 0.5f) mask |= kBitR2;
            if (@available(macOS 10.15, *)) {
                if (gp.buttonMenu.pressed) mask |= kBitStart;
                if (gp.buttonOptions != nil && gp.buttonOptions.pressed) mask |= kBitSelect;
            }
            if (@available(macOS 10.14.1, *)) {
                if (gp.leftThumbstickButton != nil && gp.leftThumbstickButton.pressed) {
                    mask |= kBitThumbL;
                }
                if (gp.rightThumbstickButton != nil && gp.rightThumbstickButton.pressed) {
                    mask |= kBitThumbR;
                }
            }
            if (gp.dpad.up.pressed) mask |= kBitDpadUp;
            if (gp.dpad.down.pressed) mask |= kBitDpadDown;
            if (gp.dpad.left.pressed) mask |= kBitDpadLeft;
            if (gp.dpad.right.pressed) mask |= kBitDpadRight;

            if (axesOut != nullptr) {
                axesOut[0] = gp.leftThumbstick.xAxis.value;
                // GameController uses +Y = up; RomMulus NeutralAxis.Y uses +Y = down.
                axesOut[1] = -gp.leftThumbstick.yAxis.value;
                axesOut[2] = gp.rightThumbstick.xAxis.value;
                axesOut[3] = -gp.rightThumbstick.yAxis.value;
                axesOut[4] = gp.leftTrigger.value;
                axesOut[5] = gp.rightTrigger.value;
            }
        } else if (target.microGamepad != nil) {
            GCMicroGamepad* mp = target.microGamepad;
            if (mp.buttonA.pressed) mask |= kBitA;
            if (mp.buttonX.pressed) mask |= kBitB;
            if (@available(macOS 10.15, *)) {
                if (mp.buttonMenu.pressed) mask |= kBitStart;
            }
            if (mp.dpad.up.pressed) mask |= kBitDpadUp;
            if (mp.dpad.down.pressed) mask |= kBitDpadDown;
            if (mp.dpad.left.pressed) mask |= kBitDpadLeft;
            if (mp.dpad.right.pressed) mask |= kBitDpadRight;
        }

        if (buttonsMaskOut != nullptr) *buttonsMaskOut = mask;
        return 1;
    }
}

}  // extern "C"
