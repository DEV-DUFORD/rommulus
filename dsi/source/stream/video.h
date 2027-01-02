#pragma once

#ifdef __cplusplus
extern "C" {
#endif
#include "vdec.h"
#include "fastmem.h"
#include "log.h"

void setup_video(int width, int height);
void render_picture(const VdecPicture *pic);
void present_picture(void);
void wait_for_flip(void);
void stop_video(void);

#ifdef __cplusplus
}
#endif
