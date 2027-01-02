/*
 * RomMulus minimal open-source DATA.PSP launcher for Sony POPS (PS1 Classics on CFW).
 * Requests scePopsMan to load POPS for the enclosing EBOOT.PBP (argv[0]), and redirects
 * POPS's raw 0x9300 block read (sceMeAudio 0x3771229c, which returns 0 on SDK > 3.02 / ARK-4 6.61)
 * to sceMeAudio 0x30be34e4(h, dst, off, 0x9300) so uncompressed PSISOIMG0000 blocks boot cleanly.
 */
#include <pspkernel.h>
#include <pspiofilemgr.h>

PSP_MODULE_INFO("complex", 0, 1, 0);

int scePopsManLoadModule(const char *path, int flags);
void scePopsManExitVSHKernel(int error);

#define W_LW_A0  0x8f843e40u /* lw a0,0x3e40(gp) */
#define W_MOVE   0x02003021u /* move a2,s0 */
#define W_ORI    0x340b9300u /* ori t3,zero,0x9300 */

typedef int (*pops_rd_fn)(u32 h, void *dst, u32 off, u32 len);
static pops_rd_fn g_pops_rd = NULL;

static int raw_block_read(u32 h, void *dst, u32 off)
{
    return g_pops_rd(h, dst, off, 0x9300u);
}

static int str_eq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return (*a == 0 && *b == 0);
}

static char g_log[512];
static int g_log_len = 0;

static void log_puts(const char *s)
{
    while (*s && g_log_len < (int)sizeof(g_log) - 1) {
        g_log[g_log_len++] = *s++;
    }
}

static void log_hex(const char *k, u32 v)
{
    static const char hex[] = "0123456789abcdef";
    char b[12];
    log_puts(k);
    log_puts("=0x");
    for (int i = 0; i < 8; i++) b[i] = hex[(v >> (28 - 4 * i)) & 0xf];
    b[8] = '\n';
    b[9] = 0;
    log_puts(b);
}

static void log_flush(const char *eboot_path)
{
    char p[300];
    int i = 0, last_slash = -1;
    while (eboot_path[i] && i < 270) {
        p[i] = eboot_path[i];
        if (p[i] == '/') last_slash = i;
        i++;
    }
    int base = (last_slash >= 0) ? (last_slash + 1) : 0;
    const char *fn = "POPS_LOG.TXT";
    for (int j = 0; fn[j]; j++) p[base++] = fn[j];
    p[base] = 0;
    SceUID fd = sceIoOpen(p, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, g_log, g_log_len);
        sceIoClose(fd);
    }
}

#define MAX_MODS 256
static SceUID g_mod_ids[MAX_MODS];

static int find_pops_module(SceKernelModuleInfo *out)
{
    int count = 0;
    if (sceKernelGetModuleIdList(g_mod_ids, sizeof(g_mod_ids), &count) < 0) {
        return -1;
    }
    for (int i = 0; i < count && i < MAX_MODS; i++) {
        out->size = sizeof(*out);
        if (sceKernelQueryModuleInfo(g_mod_ids[i], out) >= 0 && str_eq(out->name, "pops")) {
            return 0;
        }
    }
    return -1;
}

static int install_raw_block_fix(void)
{
    SceKernelModuleInfo mi;
    if (find_pops_module(&mi) < 0) {
        return -1;
    }
    u32 text = mi.text_addr;
    u32 size = mi.text_size;
    u32 site = 0;
    int hits = 0;

    for (u32 a = text + 4; a + 12 <= text + size; a += 4) {
        if ((_lw(a) >> 26) == 3u &&
            _lw(a - 4) == W_LW_A0 &&
            _lw(a + 4) == W_MOVE &&
            _lw(a + 8) == W_ORI) {
            if (!site) site = a;
            hits++;
        }
    }
    if (hits != 1) {
        return (hits == 0) ? -2 : -3;
    }

    u32 target = ((_lw(site) & 0x03ffffffu) << 2) | (site & 0xf0000000u);
    u32 rd = target - 8u;
    int rd_refs = 0;
    u32 expected_jal = 0x0c000000u | ((rd >> 2) & 0x03ffffffu);
    for (u32 a = text; a + 4 <= text + size; a += 4) {
        if (_lw(a) == expected_jal) {
            rd_refs++;
        }
    }
    if (rd_refs == 0) {
        return -4;
    }

    g_pops_rd = (pops_rd_fn)rd;
    _sw(0x0c000000u | (((u32)raw_block_read >> 2) & 0x03ffffffu), site);
    sceKernelDcacheWritebackRange((void *)site, 4);
    sceKernelIcacheInvalidateRange((void *)site, 4);
    return (int)(site - text);
}

static int pops_main_thread(SceSize args, void *argp)
{
    const char *eboot_path = (args > 0 && argp != NULL) ? (const char *)argp : "";
    log_puts("rommulus pops_launcher v2\nargv0=");
    log_puts(eboot_path);
    log_puts("\n");
    log_flush(eboot_path);

    // Outrank popsmain (prio 0x20) across LoadModule + raw_block_fix so POPS never reads before patching
    sceKernelChangeThreadPriority(0, 0x10);
    int ret = scePopsManLoadModule(eboot_path, 1);
    int raw_rc = -99;
    if (ret < 0) {
        sceKernelChangeThreadPriority(0, 0x20);
        log_hex("popsman_ret", (u32)ret);
        log_flush(eboot_path);
        scePopsManExitVSHKernel(0x80000004);
    } else {
        raw_rc = install_raw_block_fix();
        sceKernelChangeThreadPriority(0, 0x20);
        log_hex("popsman_ret", (u32)ret);
        log_hex("raw_fix", (u32)raw_rc);
        log_flush(eboot_path);
    }
    sceKernelExitDeleteThread(0);
    return 0;
}

int module_start(SceSize args, void *argp)
{
    SceUID th = sceKernelCreateThread("user_main", pops_main_thread, 0x20, 0x4000,
                                      PSP_THREAD_ATTR_USER, NULL);
    if (th >= 0) {
        sceKernelStartThread(th, args, argp);
    }
    return 0;
}

int module_stop(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    return 0;
}
