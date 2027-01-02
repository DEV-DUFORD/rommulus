/*
 * PacketVideo OpenCORE AVC (pvavc) backend wrapper for Nintendo 3DS & host verifier.
 * On 3DS, DPB YUV420 frames are allocated in physically contiguous linear FCRAM
 * (linearMemAlign) so y2r:u hardware DMA can read decoded planes with zero copy.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __3DS__
#include <3ds.h>
#endif

#include "avcdec_api.h"
#include "avcint_common.h"
#include "log.h"
#include "vdec.h"

#define MAX_FRAMES 17
#define MAX_ERROR_LOGS 5

typedef struct {
    AVCHandle handle;
    uint8_t *frames[MAX_FRAMES];
    unsigned frame_count;
    size_t frame_size;
    AVCDecSPSInfo sps;
    bool have_sps;
    bool have_pps;
    unsigned pictures;
    int error_logs;
} State;

static void note_error(State *s, const char *what, int status, int nal_type, int size) {
    if (s->error_logs++ < MAX_ERROR_LOGS) {
        log_printf("pvavc: %s failed (%d) at pic %u (nal %d, %d B)",
                   what, status, s->pictures, nal_type, size);
    }
}

static void free_frames(State *s) {
    for (unsigned i = 0; i < s->frame_count; i++) {
#ifdef __3DS__
        linearFree(s->frames[i]);
#else
        free(s->frames[i]);
#endif
        s->frames[i] = NULL;
    }
    s->frame_count = 0;
}

static int cb_dpb_alloc(void *user, uint size_in_mbs, uint num_buffers) {
    State *s = (State *)user;
    free_frames(s);
    if (num_buffers > MAX_FRAMES) return 0;
    s->frame_size = ((size_t)size_in_mbs << 7) * 3;
    for (unsigned i = 0; i < num_buffers; i++) {
#ifdef __3DS__
        s->frames[i] = (uint8_t *)linearMemAlign(s->frame_size + 256, 0x80);
#else
        s->frames[i] = (uint8_t *)malloc(s->frame_size + 256);
#endif
        if (!s->frames[i]) {
            free_frames(s);
            return 0;
        }
        s->frame_count = i + 1;
    }
    return 1;
}

static int cb_frame_bind(void *user, int index, uint8 **yuv) {
    State *s = (State *)user;
    if (index < 0 || (unsigned)index >= s->frame_count) return 0;
    *yuv = s->frames[index];
    return 1;
}

static void cb_frame_unbind(void *user, int index) {
    (void)user;
    (void)index;
}

static intptr_t cb_malloc(void *user, int32 size, int attribute) {
    (void)user;
    (void)attribute;
    return (intptr_t)malloc((size_t)size);
}

static void cb_free(void *user, intptr_t mem) {
    (void)user;
    free((void *)mem);
}

static void pvavc_close(void *state) {
    State *s = (State *)state;
    if (!s) return;
    PVAVCCleanUpDecoder(&s->handle);
    free_frames(s);
    free(s);
}

static void *pvavc_open(const VdecOptions *o) {
    State *s = (State *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->handle.userData = s;
    s->handle.CBAVC_DPBAlloc = cb_dpb_alloc;
    s->handle.CBAVC_FrameBind = cb_frame_bind;
    s->handle.CBAVC_FrameUnbind = cb_frame_unbind;
    s->handle.CBAVC_Malloc = cb_malloc;
    s->handle.CBAVC_Free = cb_free;
    s->handle.skip_deblock = o ? o->skip_loop_filter : false;
    return s;
}

static int fetch_picture(State *s, VdecPicture *pic) {
    int index = 0, release = 0;
    AVCFrameIO out;
    memset(&out, 0, sizeof(out));
    if (PVAVCDecGetOutput(&s->handle, &index, &release, &out) != AVCDEC_SUCCESS) return 0;
    int left = s->sps.frame_crop_left, top = s->sps.frame_crop_top;
    pic->y_stride = out.pitch;
    pic->uv_stride = out.pitch / 2;
    pic->y = out.YCbCr[0] + top * out.pitch + left;
    pic->u = out.YCbCr[1] + (top / 2) * (out.pitch / 2) + left / 2;
    pic->v = out.YCbCr[2] + (top / 2) * (out.pitch / 2) + left / 2;
    pic->width = s->sps.frame_crop_right - left + 1;
    pic->height = s->sps.frame_crop_bottom - top + 1;
    return 1;
}

static size_t next_nal(const uint8_t *au, size_t len, size_t pos) {
    for (size_t i = pos; i + 4 <= len; i++) {
        if (au[i] == 0 && au[i + 1] == 0 && au[i + 2] == 0 && au[i + 3] == 1) return i;
    }
    return len;
}

static int pvavc_decode(void *state, uint8_t *au, size_t len, int64_t pts, bool keyframe, VdecPicture *pic) {
    (void)pts;
    (void)keyframe;
    State *s = (State *)state;
    int got = 0;
    int error = 0;
    size_t pos = next_nal(au, len, 0);
    while (pos + 4 < len) {
        uint8_t *nal = au + pos + 4;
        size_t end = next_nal(au, len, pos + 4);
        int size = (int)(end - (pos + 4));
        pos = end;
        if (size <= 0) continue;
        int type = nal[0] & 0x1f;
        AVCDec_Status r;
        switch (type) {
        case AVC_NALTYPE_SPS:
            r = PVAVCDecSeqParamSet(&s->handle, nal, size);
            if (r != AVCDEC_SUCCESS) {
                note_error(s, "SPS", r, type, size);
                error = -1;
                break;
            }
            s->have_sps = PVAVCDecGetSeqInfo(&s->handle, &s->sps) == AVCDEC_SUCCESS;
            break;
        case AVC_NALTYPE_PPS:
            if (!s->have_sps) break;
            r = PVAVCDecPicParamSet(&s->handle, nal, size);
            if (r != AVCDEC_SUCCESS) {
                note_error(s, "PPS", r, type, size);
                error = -1;
            } else {
                s->have_pps = true;
            }
            break;
        case AVC_NALTYPE_SLICE:
        case AVC_NALTYPE_IDR:
            if (!s->have_sps || !s->have_pps) break;
            s->pictures++;
            r = PVAVCDecodeSlice(&s->handle, nal, size);
            for (int retry = 0; r == AVCDEC_PICTURE_OUTPUT_READY && retry < 4; retry++) {
                if (fetch_picture(s, pic)) got = 1;
                r = PVAVCDecodeSlice(&s->handle, nal, size);
            }
            if (r == AVCDEC_PICTURE_READY) {
                if (fetch_picture(s, pic)) got = 1;
            } else if (r != AVCDEC_SUCCESS) {
                note_error(s, "slice", r, type, size);
                error = -1;
            }
            break;
        default:
            break;
        }
    }
    return got ? 1 : error;
}

static void pvavc_set_skip_loop_filter(void *state, bool skip) {
    State *s = (State *)state;
    s->handle.skip_deblock = skip;
}

const VdecBackend vdec_backend_pvavc = {
    "pvavc",
    pvavc_open,
    pvavc_decode,
    pvavc_close,
    pvavc_set_skip_loop_filter
};
