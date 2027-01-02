#include "replay.h"
#include "fastmem.h"
#include "log.h"
#include <stdio.h>
#include <stdlib.h>

// Preload outside the timed region. PVAVC modifies the access units in place.
static uint8_t clip[1024 * 1024 + 64];
static size_t position, length;
static int width, height;
static void *decoder;

static uint32_t read_le32(const uint8_t *p) {
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

bool replay_open(const char *path, int w, int h) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        log_printf("Cannot open %s", path);
        return false;
    }
    length = fread(clip, 1, sizeof(clip) - 64, file);
    bool complete = feof(file) && !ferror(file) && length > 0;
    if (fclose(file) != 0 || !complete) {
        log_printf("Cannot read full clip: %s", path);
        return false;
    }
    position = 0;
    width = w;
    height = h;
    fastmem_reset();
    decoder = vdec_backend_pvavc.open(&(VdecOptions){.kind = VDEC_PVAVC});
    if (!decoder)
        log_printf("AVC allocation failed");
    return decoder != NULL;
}

bool replay_next(VdecPicture *picture) {
    if (length - position < 4) {
        log_printf("Missing access unit");
        return false;
    }
    uint32_t size = read_le32(clip + position);
    position += 4;
    if (!size || size > length - position) {
        log_printf("Invalid access unit size");
        return false;
    }
    int result = vdec_backend_pvavc.decode(decoder, clip + position, size, 0, false, picture);
    position += size;
    if (result != 1 || picture->width != width || picture->height != height) {
        log_printf("Missing or incorrect AVC picture");
        return false;
    }
    return true;
}

// Check the last decoded picture outside the timing window, including on ARM9.
bool replay_verify(const VdecPicture *pic) {
    uint32_t checksum = 2166136261u;
    for (int plane = 0; plane < 3; ++plane) {
        const uint8_t *row = plane == 0 ? pic->y : plane == 1 ? pic->u : pic->v;
        for (int y = 0; y < (plane ? height / 2 : height); ++y) {
            for (int x = 0; x < (plane ? width / 2 : width); ++x)
                checksum = (checksum ^ row[x]) * 16777619u;
            row += plane ? pic->uv_stride : pic->y_stride;
        }
    }
    if (length - position != 4 || checksum != read_le32(clip + position)) {
        log_printf("Final YUV checksum mismatch");
        return false;
    }
    return true;
}

void replay_close(void) {
    vdec_backend_pvavc.close(decoder);
}

#ifndef __NDS__
// Feed the same packed clips through the portable decoder for bytewise verification.
void log_printf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fputc('\n', stderr);
}

int main(int argc, char **argv) {
    if (argc != 4 || !replay_open(argv[1], atoi(argv[2]), atoi(argv[3])))
        return 1;
    VdecPicture pic;
    for (int i = 0; i < FRAME_COUNT; ++i) {
        if (!replay_next(&pic))
            return 1;
        for (int plane = 0; plane < 3; ++plane) {
            const uint8_t *row = plane == 0 ? pic.y : plane == 1 ? pic.u : pic.v;
            size_t bytes = plane ? width / 2 : width;
            for (int y = 0; y < (plane ? height / 2 : height); ++y) {
                if (fwrite(row, 1, bytes, stdout) != bytes)
                    return 1;
                row += plane ? pic.uv_stride : pic.y_stride;
            }
        }
    }
    bool ok = replay_verify(&pic);
    replay_close();
    return !ok;
}
#endif
