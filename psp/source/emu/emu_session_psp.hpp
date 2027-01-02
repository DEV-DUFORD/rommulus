#pragma once

#include "../ui/gu_graphics.hpp"
#include "rommpsp/romm_theme.hpp"
#include "rommpsp/romm_types.hpp"

#include <cstdint>
#include <string>

namespace rommpsp {

struct EmuSessionResult {
    bool ran = false;
    bool saveModified = false;
    int64_t durationMs = 0;
    std::string errorMessage;
};

// Lightweight, 32 MB PSP-1000 safe native Libretro session runner:
// - Hardware GU (GU_PSM_5650) bilinear/sharp scaling
// - Dedicated sceAudio 44.1 kHz stereo thread with linear resampling
// - Automatic .srm SRAM load/save + Save States (Slots 0..3)
// - Native RomMulus Pause Menu (L + R + SELECT or L + R + START)
class EmuSessionPSP {
public:
    static EmuSessionResult run(
        GuGraphics& gfx,
        const RommPalette& pal,
        const std::string& romTitle,
        const std::string& romPath,
        const std::string& savePath,
        const std::string& systemDir
    );
};

} // namespace rommpsp
