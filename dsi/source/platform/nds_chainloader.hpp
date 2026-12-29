#pragma once

#include <string>
#include <vector>

namespace rommdsi {

struct ChainloadRequest {
    std::string ndsPath;             // e.g. "sd:/_nds/nds-bootstrap-release.nds" or "sd:/_nds/rommulus/emulators/gameyob.nds"
    std::vector<std::string> argv;   // argv[0] = ndsPath, argv[1...] = ROM path / flags
    std::string returnNdsPath;       // Path to RomMulus.nds for bootstub exit-to-loader return
    bool dsiMode = true;             // Run target binary in DSi/TWL mode
    bool dsModeSwitch = false;       // Force switch down to DS/NTR mode for legacy NTR-only homebrew
    bool clearMasterBright = true;
};

// Chainloads another .nds binary from DSi SD (or flashcard FAT) via our embedded ARM7/ARM9
// nds-bootloader stub + return-to-RomMulus bootstub. Does NOT return on success; returns false
// with an error message only if pre-flight checks fail before hardware reset.
bool chainloadNdsFile(const ChainloadRequest& req, std::string& errorOut);

} // namespace rommdsi
