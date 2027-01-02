#pragma once

#include <string>
#include <vector>

namespace rommpsp {

class PspLauncher {
public:
    // Launch a PSP .iso / .cso / .zso / .dax via CFW SystemControl (Inferno ISO driver).
    // Does not return on success.
    static bool launchPspIso(const std::string& isoPath, std::string& errorOut);

    // Launch a PS1 POPS EBOOT.PBP via official Sony hardware POPS (apitype 0x144 / 0x155).
    // Does not return on success.
    static bool launchPsxPops(const std::string& ebootPath, std::string& errorOut);

    // Launch a homebrew EBOOT.PBP or RetroArch *_libretro.PBP passing argv[] (argv[0]=eboot, argv[1]=rom).
    // Does not return on success.
    static bool launchHomebrewArgv(
        const std::string& ebootPath,
        const std::vector<std::string>& argv,
        std::string& errorOut
    );
};

} // namespace rommpsp
