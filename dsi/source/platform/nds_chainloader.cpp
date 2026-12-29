#include "nds_chainloader.hpp"
#include "platform_dsi.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <nds.h>
#include <nds/arm9/dldi.h>
#include <sys/stat.h>

extern "C" {
#include "bootstub_bin.h"
#include "load_bin.h"
}

namespace rommdsi {

namespace {

// Matches load_crt0.s word offsets in dsi/bootloader/source/load_crt0.s
struct LoaderHeader {
    u32 branch;
    u32 storedFileCluster;
    u32 initDisc;
    u32 wantToPatchDLDI;
    u32 argStart;
    u32 argSize;
    u32 dldiOffset;
    u32 dsiSD;
    u32 dsiMode;
    u32 clearMasterBright;
    u32 dsMode;
    u32 loadFromRam;
    u32 language;
    u32 tscTgds;
    u32 commonCache;
};

// Matches dsi/bootloader/bootstub/bootstub.s header layout
struct DsiBootStub {
    u64 bootsig;
    u32 arm9reboot;
    u32 arm7reboot;
    u32 bootsize;
};

// Per dsi/bootloader/source/boot.c:395-408, boot.c expects the raw, unrelocated DLDI driver
// copied to physical 0x02FF8000 (accessed on ARM9 via 0x0CFF8000 in DSi mode / 0x027F8000 in DS mode),
// which boot.c copies into 0x06020000 and relocates itself via dldiRelocateBinary().
std::string normalizeFatPath(const std::string& p) {
    if (p.rfind("sd:/sdmc:/", 0) == 0) return "sd:/" + p.substr(10);
    if (p.rfind("sdmc:/", 0) == 0) return "sd:/" + p.substr(6);
    return p;
}

bool stageRawDldiForBootloader(bool useDsiMirror) {
    const DLDI_INTERFACE* driver = io_dldi_data;
    if (!driver || !dldiIsValid(driver)) return false;
    if (driver->ioInterface.ioType == 0x49444C44u) return false; // "DLDI" unpatched placeholder
    if (driver->driverSize < 7 || driver->driverSize > 14) return false; // <= 16 KB (0x4000)

    size_t driverBytes = static_cast<size_t>(1u) << driver->driverSize;
    const u32 dldiDst = useDsiMirror ? 0x0CFF8000u : 0x027F8000u;
    std::memcpy(reinterpret_cast<void*>(dldiDst), driver, driverBytes);
    DC_FlushRange(reinterpret_cast<const void*>(dldiDst), driverBytes);
    return true;
}

void installReturnBootStub(const std::string& returnNdsPath, bool isSd, bool targetDsMode) {
    // When switching from 16 MB DSi mode down to 4 MB DS mode, 0x027F4000 lies inside our
    // live DSi EWRAM heap (and DSi SDMMC is locked out in DS mode anyway), so skip installing
    // a return bootstub and clear any stale signature cleanly.
    if (isDSiMode() && targetDsMode) {
        auto* stub = reinterpret_cast<DsiBootStub*>(0x0CFF4000u);
        stub->bootsig = 0;
        DC_FlushRange(stub, sizeof(DsiBootStub));
        return;
    }

    // On ARM9 in BlocksDS, 0x02FF4000..0x02FF8000 is overlapped by DTCM (stack + cothreads).
    // Per <nds/system.h> (__system_bootstub), ARM9 MUST write through the unmasked main-RAM mirror
    // (0x0CFF4000 in DSi mode, 0x027F4000 in DS mode), while BOTH arm9reboot and arm7reboot
    // function pointers MUST use arm7PhysBase (0x02FF4000 / 0x023F4000) so exiting devkitPro and
    // BlocksDS emulators jump inside their executable main-RAM MPU region!
    const bool useDsiAddr = isDSiMode();
    const u32 arm9MirrorBase = useDsiAddr ? 0x0CFF4000u : 0x027F4000u;
    const u32 arm7PhysBase   = useDsiAddr ? 0x02FF4000u : 0x023F4000u;

    auto* stub = reinterpret_cast<DsiBootStub*>(arm9MirrorBase);
    if (bootstub_bin_size + load_bin_size > 0x4000u) {
        stub->bootsig = 0;
        DC_FlushRange(stub, sizeof(DsiBootStub));
        return;
    }

    std::string normReturnPath = normalizeFatPath(returnNdsPath);
    bool returnIsSd = isSd;
    if (normReturnPath.rfind("sd:/", 0) == 0) {
        returnIsSd = true;
    } else if (normReturnPath.rfind("fat:/", 0) == 0) {
        returnIsSd = false;
    }

    auto* loaderDst = reinterpret_cast<unsigned char*>(arm9MirrorBase + bootstub_bin_size);

    std::memcpy(stub, bootstub_bin, bootstub_bin_size);
    std::memcpy(loaderDst, load_bin, load_bin_size);

    auto* hdr = reinterpret_cast<LoaderHeader*>(loaderDst);
    hdr->storedFileCluster = 0x0FFFFFFFu; // Default fallback: BOOT.NDS
    if (!normReturnPath.empty()) {
        struct stat st{};
        if (stat(normReturnPath.c_str(), &st) == 0 && st.st_ino >= 2 && st.st_ino < 0x0FFFFFF0u) {
            hdr->storedFileCluster = static_cast<u32>(st.st_ino);
        }
    }
    hdr->initDisc = 1;
    hdr->wantToPatchDLDI = returnIsSd ? 0 : 1;
    hdr->dsiSD = returnIsSd ? 1 : 0;
    hdr->dsiMode = useDsiAddr ? 1 : 0;
    hdr->clearMasterBright = 1;
    hdr->dsMode = 0;
    hdr->loadFromRam = 0;
    hdr->language = static_cast<u32>(-1);

    if (!returnIsSd && !stageRawDldiForBootloader(useDsiAddr)) {
        stub->bootsig = 0;
        DC_FlushRange(stub, sizeof(DsiBootStub));
        return;
    }

    stub->arm9reboot += arm7PhysBase;
    stub->arm7reboot += arm7PhysBase;
    stub->bootsize = static_cast<u32>(load_bin_size);
    DC_FlushRange(reinterpret_cast<const void*>(arm9MirrorBase), bootstub_bin_size + load_bin_size);
}

} // namespace

bool chainloadNdsFile(const ChainloadRequest& req, std::string& errorOut) {
    if (req.ndsPath.empty()) {
        errorOut = "Empty NDS binary path";
        return false;
    }

    std::string normNdsPath = normalizeFatPath(req.ndsPath);
    struct stat st{};
    if (stat(normNdsPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        errorOut = "NDS binary not found: " + normNdsPath;
        return false;
    }
    if (st.st_size < 512 || st.st_ino < 2 || st.st_ino >= 0x0FFFFFF0u) {
        errorOut = "Invalid FAT cluster for: " + normNdsPath;
        return false;
    }

    const bool isSd = (normNdsPath.rfind("sd:/", 0) == 0);
    if (isSd && !isDSiMode()) {
        errorOut = "sd:/ launch requires DSi mode";
        return false;
    }

    // Build null-separated argv wire block
    std::string argBlock;
    if (req.argv.empty()) {
        argBlock.append(normNdsPath);
        argBlock.push_back('\0');
    } else {
        for (const auto& a : req.argv) {
            argBlock.append(a);
            argBlock.push_back('\0');
        }
    }

    if (load_bin_size < sizeof(LoaderHeader)) {
        errorOut = "Embedded bootloader is invalid";
        return false;
    }

    const auto* baseHdr = reinterpret_cast<const LoaderHeader*>(load_bin);
    u32 argOffset = (baseHdr->argStart + 3u) & ~3u;
    size_t imageSize = (argOffset + argBlock.size() + 3u) & ~3u;
    if (argOffset < load_bin_size || imageSize > 0x17000u) {
        errorOut = "Loader image + argv exceeds 96 KB VRAM_D window";
        return false;
    }

    if (!isSd && !stageRawDldiForBootloader(isDSiMode())) {
        errorOut = "No valid DLDI driver available for fat:/ launch";
        return false;
    }

    auto* image = static_cast<unsigned char*>(std::calloc(1, imageSize));
    if (!image) {
        errorOut = "Out of memory preparing chainloader";
        return false;
    }

    std::memcpy(image, load_bin, load_bin_size);
    auto* hdr = reinterpret_cast<LoaderHeader*>(image);

    hdr->storedFileCluster = static_cast<u32>(st.st_ino);
    hdr->initDisc = 1;
    hdr->wantToPatchDLDI = isSd ? 0 : 1;
    hdr->argStart = argOffset;
    hdr->argSize = static_cast<u32>(argBlock.size());
    hdr->dsiSD = isSd ? 1 : 0;
    // Keep dsiMode = 1 whenever reading from DSi SD (boot.c requires dsiSD && dsiMode to enable
    // sdRead, and already gates TWL loading and NTR down-switch on !dsMode / dsMode!).
    hdr->dsiMode = (isDSiMode() && (isSd || (req.dsiMode && !req.dsModeSwitch))) ? 1 : 0;
    hdr->clearMasterBright = req.clearMasterBright ? 1 : 0;
    hdr->dsMode = req.dsModeSwitch ? 1 : 0;
    hdr->loadFromRam = 0;
    hdr->language = static_cast<u32>(-1);
    hdr->tscTgds = 0;
    hdr->commonCache = 0;

    if (!argBlock.empty()) {
        std::memcpy(image + argOffset, argBlock.data(), argBlock.size());
    }

    // Install return-to-RomMulus bootstub so calling exit(0) in an emulator reboots back here!
    installReturnBootStub(req.returnNdsPath, isSd, req.dsModeSwitch);

    // Gracefully shut down Wi-Fi ONLY if initialized (avoids NULL WifiData Data Abort when offline!)
    PlatformDSi::disconnectWifi();

    // Stage into VRAM_D at 0x06868000 (matches load.ld ORIGIN = 0x06028000 when VRAM_D is mapped to ARM7 0x06020000!)
    VRAM_D_CR = VRAM_ENABLE | VRAM_D_LCD;
    volatile u32* vramD = reinterpret_cast<volatile u32*>(0x06868000);
    const u32* src32 = reinterpret_cast<const u32*>(image);
    for (size_t i = 0; i < imageSize / 4; ++i) {
        vramD[i] = src32[i];
    }
    std::free(image);

    // Point of no return: quiet IRQs & DSi NDMA, hand VRAM_D to ARM7, reset ARM7 + ARM9
    irqDisable(IRQ_ALL);
    if (isDSiMode()) {
        for (unsigned i = 0; i < 4; ++i) {
            *reinterpret_cast<volatile u32*>(0x0400411Cu + i * 0x1Cu) = 0;
        }
    }

    VRAM_D_CR = VRAM_ENABLE | VRAM_D_ARM7_0x06020000;
    REG_EXMEMCNT |= ARM7_OWNS_ROM | ARM7_OWNS_CARD;

    *reinterpret_cast<volatile u32*>(0x02FFFFFC) = 0;
    *reinterpret_cast<volatile u32*>(0x02FFFE04) = 0xE59FF018u; // ldr pc, [pc, #0x18]
    *reinterpret_cast<volatile u32*>(0x02FFFE24) = 0x02FFFE04u;

    DC_FlushAll();
    resetARM7(0x06028000u);
    swiSoftReset();

    errorOut = "Unexpected return after swiSoftReset";
    return false;
}

} // namespace rommdsi
