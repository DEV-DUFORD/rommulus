#include "video.h"
#include <nds.h>

enum { CLAMP_OFFSET = 320 };
static volatile int pending = -1;
static int page;
static uint8_t clamp5[1024] DTCM_BSS;

static void flip(void) {
    if (pending >= 0) {
        REG_BG2CNT = BG_BMP16_256x256 | BG_BMP_BASE(pending);
        pending = -1;
    }
}

void wait_for_flip(void) {
    while (pending >= 0)
        swiWaitForVBlank();
}

void present_picture(void) {
    wait_for_flip();
    pending = page;
    page = (page + 8) % 24;
}

void setup_video(int width, int height) {
    for (int i = 0; i < 1024; ++i)
        clamp5[i] = i < CLAMP_OFFSET ? 0 : i >= CLAMP_OFFSET + 256 ? 31 : (i - CLAMP_OFFSET) >> 3;
    lcdMainOnTop();
    videoSetMode(MODE_5_2D);
    vramSetBankA(VRAM_A_MAIN_BG_0x06000000);
    vramSetBankB(VRAM_B_MAIN_BG_0x06020000);
    vramSetBankD(VRAM_D_MAIN_BG_0x06040000);
    page = 8;
    irqSet(IRQ_VBLANK, flip);
    irqEnable(IRQ_VBLANK);
    dmaFillWords(0, BG_BMP_RAM(0), 3 * 128 * 1024);
    swiWaitForVBlank();
    REG_BG2CNT = BG_BMP16_256x256;
    REG_BG2PA = width;
    REG_BG2PB = REG_BG2PC = 0;
    REG_BG2PD = width;
    REG_BG2X = 0;
    REG_BG2Y = (height * 256 - width * 192) / 2;
    videoSetMode(MODE_5_2D | DISPLAY_BG2_ACTIVE);
}

void stop_video(void) {
    wait_for_flip();
    irqClear(IRQ_VBLANK);
    irqEnable(IRQ_VBLANK);
    REG_BG2CNT = BG_BMP16_256x256;
    REG_BG2PA = REG_BG2PD = 256;
    REG_BG2X = REG_BG2Y = 0;
    vramSetBankB(VRAM_B_LCD);
    vramSetBankD(VRAM_D_LCD);
}

// Limited-range BT.601 YUV420 to two opaque RGB555 pixels per VRAM write.
static inline uint32_t pixel(int y, int r, int g, int b) {
    int luma = 298 * (y - 16) + 128 + CLAMP_OFFSET * 256;
    return 0x8000 | clamp5[(luma + r) >> 8] |
           (clamp5[(luma + g) >> 8] << 5) | (clamp5[(luma + b) >> 8] << 10);
}

ITCM_CODE void render_picture(const VdecPicture *pic) {
    uint32_t *dest = (uint32_t *)BG_BMP_RAM(page);
    for (int y = 0; y < pic->height; y += 2) {
        const uint8_t *row = pic->y + y * pic->y_stride;
        const uint8_t *u = pic->u + y / 2 * pic->uv_stride;
        const uint8_t *v = pic->v + y / 2 * pic->uv_stride;
        for (int x = 0; x < pic->width; x += 2) {
            int cb = *u++ - 128, cr = *v++ - 128;
            int r = 409 * cr, g = -100 * cb - 208 * cr, b = 516 * cb;
            const uint8_t *p = row + x;
            dest[x / 2] = pixel(p[0], r, g, b) | (pixel(p[1], r, g, b) << 16);
            p += pic->y_stride;
            dest[128 + x / 2] = pixel(p[0], r, g, b) | (pixel(p[1], r, g, b) << 16);
        }
        dest += 256;
    }
}
