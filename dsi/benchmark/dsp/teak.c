#include <teak/teak.h>
#include <stddef.h>
#include "protocol.h"

typedef struct { int32_t r, i; } kiss_fft_cpx;
typedef struct { int16_t r, i; } kiss_twiddle_cpx;
typedef struct { const kiss_twiddle_cpx *twiddles; } kiss_fft_state;
extern int32_t mul_q15(int32_t sample, int16_t coefficient);
#define FIXED_POINT 1
#define S_MUL(x,y) mul_q15(x,y)
#define ADD32_ovflw(x,y) ((x) + (y))
#define SUB32_ovflw(x,y) ((x) - (y))
#define NEG32_ovflw(x) (-(x))
#define HALF_OF(x) ((x) >> 1)
#include "fft.inc"

// The ARM9 writes this buffer through the DSP data port between commands.
ALIGN(4096) kiss_fft_cpx values[240];
static const kiss_fft_state state = { fft_twiddles48000_960 };

static __attribute__((noinline)) void transform(uint16_t length) {
    // Same factorization and bit-reversed input as Opus's 48 kHz CELT mode.
    if (length == 240) {
        kf_bfly4(values, 120, &state, 1, 60, 4);
        kf_bfly4(values, 30, &state, 4, 15, 16);
        kf_bfly3(values, 10, &state, 16, 5, 48);
        kf_bfly5(values, 2, &state, 48, 1, 1);
    } else {
        kf_bfly4(values, 120, &state, 1, 15, 4);
        kf_bfly3(values, 40, &state, 4, 5, 12);
        kf_bfly5(values, 8, &state, 12, 1, 1);
    }
}

// Return the first failing index plus one, reserving zero for success.
static uint16_t check_words(void) {
    volatile uint16_t *buffer = (volatile uint16_t *)values;
    uint16_t bad = 0;
    for (uint16_t i = 0; i < BUFFER_WORDS; i++) {
        if (buffer[i] != (PATTERN_IN ^ i) && !bad) bad = i + 1;
        buffer[i] = PATTERN_OUT ^ i;
    }
    return bad;
}

static uint16_t local_fft(uint16_t n) {
    volatile kiss_fft_cpx *buffer = values;
    for (uint16_t i = 0; i < n; i++) {
        buffer[i].r = i ? 0 : IMPULSE_REAL;
        buffer[i].i = i ? 0 : IMPULSE_IMAG;
    }
    transform(n);
    for (uint16_t i = 0; i < n; i++)
        if (buffer[i].r != IMPULSE_REAL || buffer[i].i != IMPULSE_IMAG) return i + 1;
    return 0;
}

int main(void) {
    teakInit();
    // ARM9 reset clears replies, not unread commands. Drain before
    // announcing readiness, while the host is still waiting for our hello.
    (void)REG_APBP_CMD0;
    apbpSendData(0, DSP_HELLO);
    for (;;) {
        uint16_t n = apbpReceiveData(0);
        if (n == GET_BUFFER) {
            apbpSendData(0, (uint16_t)(uintptr_t)values);
            continue;
        }
        if (n == CHECK_WORDS) {
            apbpSendData(0, check_words());
            continue;
        }
        if (n == (LOCAL_FFT | 60) || n == (LOCAL_FFT | 240)) {
            apbpSendData(0, local_fft(n & ~LOCAL_FFT));
            continue;
        }
        if (n != 60 && n != 240) {
            apbpSendData(0, 1);
            continue;
        }
        transform(n);
        apbpSendData(0, n);
    }
}
