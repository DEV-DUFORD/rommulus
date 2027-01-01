#pragma once

enum {
    DSP_HELLO = 0x524d,
    GET_BUFFER = 0,
    CHECK_WORDS = 1,
    LOCAL_FFT = 0x1000,
    BUFFER_WORDS = 240 * 4,
    PATTERN_IN = 0x5a00,
    PATTERN_OUT = 0xa500,
    IMPULSE_REAL = 0x12345,
    IMPULSE_IMAG = -0x23456
};
