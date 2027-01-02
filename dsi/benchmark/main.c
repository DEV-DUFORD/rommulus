#include <fat.h>
#include <filesystem.h>
#include <nds.h>
#include <nds/system_counter.h>
#include <stdio.h>
#include <stdlib.h>
#include "fastmem.h"
#include "log.h"
#include "replay.h"
#include "../source/stream/video.h"

#define RESULTS "sd:/RomMulusBench.csv"
enum { HZ = BUS_CLOCK / 64, TARGET = 30 };
static const struct { int width, height; } sizes[] = {
    {160, 120}, {192, 144}, {256, 144}, {256, 192}
};
static uint32_t costs[FRAME_COUNT];
static char diagnostic[128];

void log_printf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(diagnostic, sizeof(diagnostic), fmt, args);
    va_end(args);
}

static int compare_ticks(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static bool run(int width, int height) {
    char path[40];
    snprintf(path, sizeof(path), "nitro:/%dx%d.bin", width, height);
    if (!replay_open(path, width, height))
        return false;
    setup_video(width, height);
    printf("%dx%d ... ", width, height);
    uint32_t decode = 0, convert = 0;
    int over = 0;
    VdecPicture pic;
    swiWaitForVBlank();
    uint32_t start = systemCounterGetTicks();
    for (int i = 0; i < FRAME_COUNT; ++i) {
        uint32_t before = systemCounterGetTicks();
        if (!replay_next(&pic)) {
            replay_close();
            return false;
        }
        uint32_t decoded = systemCounterGetTicks();
        // Three pages: one visible, one waiting for VBlank, one being drawn.
        render_picture(&pic);
        uint32_t after = systemCounterGetTicks();
        decode += decoded - before;
        convert += after - decoded;
        costs[i] = after - before;
        if (costs[i] > HZ / TARGET)
            ++over;
        present_picture();
    }
    wait_for_flip();
    uint32_t elapsed = (uint32_t)systemCounterGetTicks() - start;
    bool verified = replay_verify(&pic);
    replay_close();
    if (!verified)
        return false;
    if (!elapsed || !decode || !convert) {
        log_printf("Hardware timer failed");
        return false;
    }
    qsort(costs, FRAME_COUNT, sizeof(costs[0]), compare_ticks);
    unsigned fps100 = (uint64_t)FRAME_COUNT * HZ * 100 / elapsed;
    printf("%u.%02u fps\n", fps100 / 100, fps100 % 100);
    printf("  >33.33ms: %d/%d\n", over, FRAME_COUNT);

    FILE *file = fopen(RESULTS, "a");
    if (!file) {
        log_printf("Cannot open results on SD");
        return false;
    }
    bool ok = fseek(file, 0, SEEK_END) == 0;
    long size = ftell(file);
    if (size == 0)
        ok = ok && fprintf(file, "width,height,frames,nwram_kib,wall_us,display_fps,"
                           "decode_avg_us,rgb_avg_us,work_p95_us,work_max_us,over_budget,"
                           "avg_30fps\n") > 0;
    ok = ok && size >= 0 && fprintf(file, "%d,%d,%d,%u,%lu,%u.%02u,%lu,%lu,%lu,%lu,%d,%s\n",
        width, height, FRAME_COUNT, (unsigned)(fastmem_size() / 1024),
        (unsigned long)systemCounterTicksToUsec(elapsed), fps100 / 100, fps100 % 100,
        (unsigned long)systemCounterTicksToUsec(decode) / FRAME_COUNT,
        (unsigned long)systemCounterTicksToUsec(convert) / FRAME_COUNT,
        (unsigned long)systemCounterTicksToUsec(costs[FRAME_COUNT * 95 / 100 - 1]),
        (unsigned long)systemCounterTicksToUsec(costs[FRAME_COUNT - 1]), over,
        fps100 >= TARGET * 100 ? "yes" : "no") > 0;
    if (fclose(file) != 0 || !ok) {
        log_printf("SD write failed");
        return false;
    }
    return true;
}

static void benchmark(void) {
    if (!isDSiMode()) {
        puts("Boot in DSi mode, not DS mode.");
        return;
    }
    setCpuClock(true);
    if (!(REG_SCFG_CLK & SCFG_CLK_ARM9_TWL)) {
        puts("Enable 133 MHz in your loader.");
        return;
    }
    if (!fatInitDefault()) {
        puts("Could not mount SD card.");
        return;
    }
    if (!nitroFSInit(NULL)) {
        puts("Cannot open embedded clips.\nLaunch via TWiLight Menu++.");
        return;
    }
    if (!fastmem_init())
        puts("NWRAM unavailable: using RAM.");
    printf("ARM9 134 MHz | NWRAM %u KiB\n", (unsigned)(fastmem_size() / 1024));
    puts("Video only | 30 fps target\nKeep lid open. Do not power off.\n");
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        if (!run(sizes[i].width, sizes[i].height)) {
            printf("\nFAILED: %s\n", diagnostic);
            return;
        }
    }
    puts("\nDone. Saved to:\n" RESULTS);
}

int main(void) {
    defaultExceptionHandler();
    consoleDemoInit();
    puts("RomMulus | DSi AVC Bench\n");
    benchmark();
    puts("\nSafe to power off.");
    for (;;)
        swiWaitForVBlank();
}
