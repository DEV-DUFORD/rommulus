#include <pspkernel.h>
#include <pspinit.h>
#include <psploadexec_kernel.h>
#include <pspsdk.h>
#include <string.h>

PSP_MODULE_INFO("RomMulusReturn", PSP_MODULE_KERNEL, 1, 0);

extern unsigned int sctrlHENFindFunction(const char* modname, const char* libname, unsigned int nid);
extern void sctrlHENPatchSyscall(void* addr, void* newaddr);
extern void sctrlSESetUmdFile(char* file);
extern int sctrlSESetBootConfFileIndex(int index);
extern int sctrlKernelLoadExecVSHWithApitype(int apitype, const char* file, struct SceKernelLoadExecVSHParam* param);

#define FLAG_PATH_MS0 "ms0:/PSP/GAME/RomMulus/data/return_flag.bin"
#define FLAG_PATH_EF0 "ef0:/PSP/GAME/RomMulus/data/return_flag.bin"
#define DEFAULT_EBOOT_MS0 "ms0:/PSP/GAME/RomMulus/EBOOT.PBP"
#define DEFAULT_EBOOT_EF0 "ef0:/PSP/GAME/RomMulus/EBOOT.PBP"

static char gReturnEboot[256];
static char gFlagPath[128];
static int gReturnArmed = 0;

static void (*gOrigExitGame)(void) = NULL;
static void (*gOrigExitGameWithStatus)(int) = NULL;
static int gReturnLaunched = 0;

static int isRunningRomMulusItself(void) {
    const char* initFile = sceKernelInitFileName();
    if (!initFile) return 0;
    if (strstr(initFile, "/RomMulus/EBOOT.PBP") != NULL ||
        strstr(initFile, "/rommulus/EBOOT.PBP") != NULL) {
        return 1;
    }
    return 0;
}

static int readReturnFlag(void) {
    const char* candidates[2] = {FLAG_PATH_MS0, FLAG_PATH_EF0};
    for (int i = 0; i < 2; ++i) {
        SceUID fd = sceIoOpen(candidates[i], PSP_O_RDONLY, 0);
        if (fd >= 0) {
            memset(gReturnEboot, 0, sizeof(gReturnEboot));
            int n = sceIoRead(fd, gReturnEboot, sizeof(gReturnEboot) - 1);
            sceIoClose(fd);
            if (n > 0) {
                while (n > 0 && (gReturnEboot[n - 1] == '\r' || gReturnEboot[n - 1] == '\n' || gReturnEboot[n - 1] == ' ')) {
                    gReturnEboot[--n] = '\0';
                }
            }
            if (gReturnEboot[0] == '\0') {
                strcpy(gReturnEboot, (i == 1) ? DEFAULT_EBOOT_EF0 : DEFAULT_EBOOT_MS0);
            }
            strcpy(gFlagPath, candidates[i]);
            return 1;
        }
    }
    return 0;
}

static int returnThreadEntry(SceSize args, void* argp) {
    (void)args;
    (void)argp;
    unsigned int k1 = pspSdkSetK1(0);

    // Clear display hold mode if set (matches ARK-4 exitgame.c)
    int (*setHoldMode)(int) = (int (*)(int))sctrlHENFindFunction("sceDisplay_Service", "sceDisplay", 0x7ED59BC4);
    if (setHoldMode) setHoldMode(0);

    sceKernelDelayThread(80 * 1000); // Let emulator finish flushing saves

    sctrlSESetUmdFile("");
    sctrlSESetBootConfFileIndex(0 /* MODE_UMD */);

    int isEf0 = (gReturnEboot[0] == 'e' || gReturnEboot[0] == 'E') &&
                (gReturnEboot[1] == 'f' || gReturnEboot[1] == 'F') &&
                gReturnEboot[2] == '0' && gReturnEboot[3] == ':';
    int apitype = isEf0 ? 0x152 : 0x141;

    struct SceKernelLoadExecVSHParam param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    param.args = strlen(gReturnEboot) + 1;
    param.argp = gReturnEboot;
    param.key = "game";

    sctrlKernelLoadExecVSHWithApitype(apitype, gReturnEboot, &param);
    pspSdkSetK1(k1);
    return 0;
}

static int triggerReturnToRomMulus(void) {
    unsigned int k1 = pspSdkSetK1(0);

    if (!gReturnArmed || gReturnEboot[0] == '\0') {
        pspSdkSetK1(k1);
        return -1;
    }
    if (gReturnLaunched) {
        pspSdkSetK1(k1);
        return 0;
    }

    gReturnArmed = 0;
    gReturnLaunched = 1;
    if (gFlagPath[0] != '\0') {
        sceIoRemove(gFlagPath);
    }

    SceIoStat st;
    if (sceIoGetstat(gReturnEboot, &st) < 0) {
        pspSdkSetK1(k1);
        return -1;
    }

    SceUID th = sceKernelCreateThread("RomMulusRetTh", returnThreadEntry, 0x18, 0x2000, 0, NULL);
    if (th >= 0) {
        sceKernelStartThread(th, 0, NULL);
        pspSdkSetK1(k1);
        return 0;
    }

    pspSdkSetK1(k1);
    return -1;
}

static void hookedExitGame(void) {
    if (triggerReturnToRomMulus() >= 0) {
        sceKernelSleepThread();
        return;
    }
    if (gOrigExitGame) {
        gOrigExitGame();
    }
}

static void hookedExitGameWithStatus(int status) {
    if (triggerReturnToRomMulus() >= 0) {
        sceKernelSleepThread();
        return;
    }
    if (gOrigExitGameWithStatus) {
        gOrigExitGameWithStatus(status);
    }
}

int module_start(SceSize args, void* argp) {
    (void)args;
    (void)argp;

    // Never interfere with Sony POPS mode (PS1 Classics use scePopsManExitVSHKernel, not sceKernelExitGame)
    if (sceKernelInitKeyConfig() == PSP_INIT_KEYCONFIG_POPS) {
        return 0;
    }

    if (isRunningRomMulusItself()) {
        return 0;
    }

    if (!readReturnFlag()) {
        return 0;
    }

    unsigned int exitGameAddr = sctrlHENFindFunction("sceLoadExec", "LoadExecForUser", 0x05572A5F);
    if (exitGameAddr) {
        gOrigExitGame = (void (*)(void))exitGameAddr;
        sctrlHENPatchSyscall((void*)exitGameAddr, (void*)hookedExitGame);
        gReturnArmed = 1;
    }

    unsigned int exitStatusAddr = sctrlHENFindFunction("sceLoadExec", "LoadExecForUser", 0x2AC9954B);
    if (exitStatusAddr) {
        gOrigExitGameWithStatus = (void (*)(int))exitStatusAddr;
        sctrlHENPatchSyscall((void*)exitStatusAddr, (void*)hookedExitGameWithStatus);
        gReturnArmed = 1;
    }

    return 0;
}

int module_stop(SceSize args, void* argp) {
    (void)args;
    (void)argp;
    return 0;
}
