#pragma once

#include "vdec.h"

enum { FRAME_COUNT = 300 };

bool replay_open(const char *path, int width, int height);
bool replay_next(VdecPicture *picture);
bool replay_verify(const VdecPicture *picture);
void replay_close(void);
