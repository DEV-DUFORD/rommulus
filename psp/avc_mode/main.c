#include <pspkernel.h>

PSP_MODULE_INFO("RomMulusAvc", PSP_MODULE_KERNEL, 1, 0);

extern int sceMeBootStart661(int mode);

// On 01g the Baseline/CAVLC decoder is a separate firmware image. The
// application owns the decoder only between start and stop of this module.
int module_start(SceSize args, void *argp) {
    if (sceKernelDevkitVersion() != 0x06060110) return -1;
    return sceMeBootStart661(4);
}

int module_stop(SceSize args, void *argp) {
    return sceMeBootStart661(3);
}
