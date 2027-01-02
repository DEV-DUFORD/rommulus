#include "ui/romm_app_psp.hpp"

#ifdef __PSP__
#include <pspkernel.h>

PSP_MODULE_INFO(RomMulus, 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
// Reserve 3 MiB in Partition 2 for network/AV modules and thread stacks.
PSP_HEAP_SIZE_KB(-3072);
PSP_MAIN_THREAD_STACK_SIZE_KB(256);
#endif

int main(int argc, char* argv[]) {
    rommpsp::RommAppPSP app;
    if (app.init(argc, argv)) {
        app.run();
    }
    app.shutdown();

#ifdef __PSP__
    sceKernelExitGame();
#endif
    return 0;
}
