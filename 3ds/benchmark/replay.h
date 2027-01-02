#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "vdec.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { FRAME_COUNT = 300 };

typedef struct {
    const uint8_t *data;
    uint32_t size;
} ReplayAu;

bool replay_open(const char *path, int width, int height);
bool replay_next(VdecPicture *picture);
bool replay_decode_au(uint8_t *au, size_t size, VdecPicture *picture);
bool replay_verify(const VdecPicture *picture);
bool replay_verify_expected(const VdecPicture *picture, uint32_t expected_checksum);
bool replay_index_aus(ReplayAu *aus, int max_count, uint32_t *out_checksum);
void replay_close(void);

#ifdef __cplusplus
}
#endif
