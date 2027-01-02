#include "psp_launcher.hpp"
#include "rommpsp/storage.hpp"

#include <cstring>

#ifdef __PSP__
#include <pspkernel.h>
#include <psploadexec.h>
#include <psploadexec_kernel.h>

extern "C" {
void sctrlSESetDiscType(int type);
int sctrlSESetBootConfFileIndex(int index);
void sctrlSESetUmdFile(char* file);
int sctrlKernelLoadExecVSHWithApitype(int apitype, const char* file, struct SceKernelLoadExecVSHParam* param);
}
#endif

namespace rommpsp {

namespace {

constexpr int kIsoDriverInferno = 3;      // MODE_INFERNO
constexpr int kHomebrewRunlevelMs = 0x141;
constexpr int kHomebrewRunlevelGo = 0x152;
constexpr int kIsoRunlevelMs = 0x123;
constexpr int kIsoRunlevelGo = 0x125;
constexpr int kIsoPbootRunlevelMs = 0x124;
constexpr int kIsoPbootRunlevelGo = 0x126;
constexpr int kPopsRunlevelMs = 0x144;
constexpr int kPopsRunlevelGo = 0x155;

bool isEf0Path(const std::string& path) {
    return path.size() >= 4 &&
           (path[0] == 'e' || path[0] == 'E') &&
           (path[1] == 'f' || path[1] == 'F') &&
           path[2] == '0' && path[3] == ':';
}

} // namespace

bool PspLauncher::launchPspIso(const std::string& isoPath, std::string& errorOut) {
    if (!StorageManager::fileExists(isoPath)) {
        errorOut = "PSP ISO not found: " + isoPath;
        return false;
    }

#ifdef __PSP__
    static char sIsoBuf[512];
    static char sArgBuf[256];
    std::strncpy(sIsoBuf, isoPath.c_str(), sizeof(sIsoBuf) - 1);
    sIsoBuf[sizeof(sIsoBuf) - 1] = '\0';

    const char* ebootTarget = "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN";
    std::strncpy(sArgBuf, ebootTarget, sizeof(sArgBuf) - 1);
    sArgBuf[sizeof(sArgBuf) - 1] = '\0';

    int apitype = isEf0Path(isoPath) ? kIsoRunlevelGo : kIsoRunlevelMs;
    (void)kIsoPbootRunlevelMs;
    (void)kIsoPbootRunlevelGo;

    struct SceKernelLoadExecVSHParam param;
    std::memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    param.key = "umdemu";
    param.argp = sArgBuf;
    param.args = static_cast<SceSize>(std::strlen(sArgBuf) + 1);

    sctrlSESetDiscType(0x10 /* PSP_UMD_TYPE_GAME */);
    sctrlSESetBootConfFileIndex(kIsoDriverInferno);
    sctrlSESetUmdFile(sIsoBuf);

    int rc = sctrlKernelLoadExecVSHWithApitype(apitype, sIsoBuf, &param);
    errorOut = "CFW ISO boot failed (err=" + std::to_string(rc) + ")";
    return false;
#else
    errorOut = "PSP ISO launch is only supported on PSP hardware";
    return false;
#endif
}

bool PspLauncher::launchPsxPops(const std::string& ebootPath, std::string& errorOut) {
    if (!StorageManager::fileExists(ebootPath)) {
        errorOut = "PS1 EBOOT.PBP not found: " + ebootPath;
        return false;
    }

#ifdef __PSP__
    static char sEbootBuf[512];
    std::strncpy(sEbootBuf, ebootPath.c_str(), sizeof(sEbootBuf) - 1);
    sEbootBuf[sizeof(sEbootBuf) - 1] = '\0';

    int apitype = isEf0Path(ebootPath) ? kPopsRunlevelGo : kPopsRunlevelMs;

    struct SceKernelLoadExecVSHParam param;
    std::memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    param.key = "pops";
    param.argp = sEbootBuf;
    param.args = static_cast<SceSize>(std::strlen(sEbootBuf) + 1);

    int rc = sctrlKernelLoadExecVSHWithApitype(apitype, sEbootBuf, &param);
    errorOut = "POPS boot failed (err=" + std::to_string(rc) + ")";
    return false;
#else
    errorOut = "PS1 POPS launch is only supported on PSP hardware";
    return false;
#endif
}

bool PspLauncher::launchHomebrewArgv(
    const std::string& ebootPath,
    const std::vector<std::string>& argv,
    std::string& errorOut
) {
    if (!StorageManager::fileExists(ebootPath)) {
        errorOut = "Emulator binary not found: " + ebootPath;
        return false;
    }

#ifdef __PSP__
    static char sExecBuf[512];
    static char sArgpBuf[1024];
    std::strncpy(sExecBuf, ebootPath.c_str(), sizeof(sExecBuf) - 1);
    sExecBuf[sizeof(sExecBuf) - 1] = '\0';

    // Pack NUL-delimited argv[] buffer expected by PSP kernel & RetroArch/TempGBA/PicoDrive/DaedalusX64
    size_t pos = 0;
    if (argv.empty()) {
        size_t len = std::strlen(sExecBuf) + 1;
        if (len <= sizeof(sArgpBuf)) {
            std::memcpy(sArgpBuf, sExecBuf, len);
            pos = len;
        }
    } else {
        for (const auto& a : argv) {
            size_t len = a.size() + 1;
            if (pos + len > sizeof(sArgpBuf)) break;
            std::memcpy(sArgpBuf + pos, a.c_str(), len);
            pos += len;
        }
    }

    int apitype = isEf0Path(ebootPath) ? kHomebrewRunlevelGo : kHomebrewRunlevelMs;

    struct SceKernelLoadExecVSHParam param;
    std::memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    param.key = "game";
    param.argp = sArgpBuf;
    param.args = static_cast<SceSize>(pos);

    int rc = sctrlKernelLoadExecVSHWithApitype(apitype, sExecBuf, &param);
    errorOut = "Emulator launch failed (err=" + std::to_string(rc) + ")";
    return false;
#else
    (void)argv;
    errorOut = "Homebrew launch is only supported on PSP hardware";
    return false;
#endif
}

} // namespace rommpsp
