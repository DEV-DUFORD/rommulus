#include "emu/emu_session_psp.hpp"
#include "emu/static_cores.hpp"
#include "platform/platform_psp.hpp"
#include "platform/psp_launcher.hpp"
#include "rommpsp/romm_theme.hpp"
#include "rommpsp/storage.hpp"
#include "ui/gu_graphics.hpp"

#include <atomic>
#include <cerrno>
#include <cstring>
#include <malloc.h>
#include <pspkernel.h>
#include <psppower.h>
#include <pspctrl.h>
#include <sys/types.h>

PSP_MODULE_INFO(RomMulusCore, 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(-2048);
PSP_MAIN_THREAD_STACK_SIZE_KB(256);

namespace {
std::atomic<bool> gCoreRunning{true};

int coreExitCallback(int /*arg1*/, int /*arg2*/, void* /*common*/) {
    gCoreRunning.store(false);
    return 0;
}

int coreCallbackThread(SceSize /*args*/, void* /*argp*/) {
    int cbid = sceKernelCreateCallback("RomMulusCoreExitCB", coreExitCallback, nullptr);
    sceKernelRegisterExitCallback(cbid);
    sceKernelSleepThreadCB();
    return 0;
}
} // namespace

namespace rommpsp {
bool isCoreSessionRunning() {
    return gCoreRunning.load(std::memory_order_relaxed);
}
} // namespace rommpsp

extern "C" int ftruncate(int /*fd*/, off_t /*length*/) {
    return 0;
}

extern "C" int posix_memalign(void** memptr, size_t alignment, size_t size) {
    if (!memptr || alignment == 0 || (alignment & (alignment - 1)) != 0) return EINVAL;
    void* p = memalign(alignment, size);
    if (!p) return ENOMEM;
    *memptr = p;
    return 0;
}

namespace rommpsp {

static const CoreApiVTable gBuiltinVTable = {
    ROMMPSP_CORE_NAME,
    retro_init,
    retro_deinit,
    retro_api_version,
    retro_get_system_info,
    retro_get_system_av_info,
    retro_set_environment,
    retro_set_video_refresh,
    retro_set_audio_sample,
    retro_set_audio_sample_batch,
    retro_set_input_poll,
    retro_set_input_state,
    retro_set_controller_port_device,
    retro_reset,
    retro_run,
    retro_serialize_size,
    retro_serialize,
    retro_unserialize,
    retro_cheat_reset,
    retro_cheat_set,
    retro_load_game,
    retro_load_game_special,
    retro_unload_game,
    retro_get_region,
    retro_get_memory_data,
    retro_get_memory_size
};

const CoreApiVTable* getLinkedCoreApi() {
    return &gBuiltinVTable;
}

} // namespace rommpsp

int main(int argc, char* argv[]) {
    scePowerSetClockFrequency(333, 333, 166);
    int cbTh = sceKernelCreateThread("RomMulusCoreCB", coreCallbackThread, 0x11, 0xFA0, 0, nullptr);
    if (cbTh >= 0) sceKernelStartThread(cbTh, 0, nullptr);

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    // argv[1] = romPath, argv[2] = savePath, argv[3] = romTitle, argv[4] = biosDir, argv[5] = returnEbootPath, argv[6] = themeKey
    std::string romPath      = (argc > 1 && argv[1]) ? argv[1] : "";
    std::string savePath     = (argc > 2 && argv[2]) ? argv[2] : "";
    std::string romTitle     = (argc > 3 && argv[3]) ? argv[3] : "RomMulus";
    std::string biosDir      = (argc > 4 && argv[4]) ? argv[4] : "ms0:/PSP/GAME/RomMulus/bios";
    std::string returnEboot  = (argc > 5 && argv[5]) ? argv[5] : "ms0:/PSP/GAME/RomMulus/EBOOT.PBP";
    std::string themeKey     = (argc > 6 && argv[6]) ? argv[6] : "RomMulus";

    rommpsp::GuGraphics gfx;
    if (gfx.init() && !romPath.empty()) {
        rommpsp::RommPalette pal = rommpsp::paletteForTheme(rommpsp::themeFromStorage(themeKey));
        rommpsp::EmuSessionPSP::run(gfx, pal, romTitle, romPath, savePath, biosDir);
        gfx.shutdown();
    }

    // Clear one-shot return flag and jump straight back into RomMulus!
    std::string err;
    if (rommpsp::StorageManager::fileExists(returnEboot)) {
        rommpsp::PspLauncher::launchHomebrewArgv(returnEboot, {returnEboot}, err);
    }

    sceKernelExitGame();
    return 0;
}
