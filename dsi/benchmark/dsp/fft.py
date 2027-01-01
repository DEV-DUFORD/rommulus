"""Specialize the pinned Opus fixed-point butterflies for 10 ms CELT on Teak."""

from pathlib import Path
import sys


def section(source, start, end):
    pos = source.index(start)
    return source[pos:source.index(end, pos)]


celt = Path(sys.argv[1])
fft = (celt / "kiss_fft.c").read_text()
tables = (celt / "static_modes_fixed.h").read_text()
macros = (celt / "_kiss_fft_guts.h").read_text()
print(fft[:fft.index("*/") + 2])
print(macros[:macros.index("*/") + 2])
print(section(tables, "static const kiss_twiddle_cpx fft_twiddles48000_960", "};") + "};")
print(section(macros, "#   define C_MUL(", "#if defined(OPUS_ARM_INLINE_ASM)"))
# The Teak backend has four argument registers and no stack argument support.
# Specialize the fixed strides at compile time instead of passing six arguments.
body = section(fft, "static void kf_bfly4(", "#endif /* OVERRIDE_kf_bfly5 */")
print(body.replace("static void kf_bfly", "static inline __attribute__((always_inline)) void kf_bfly"))
print("#endif")  # OVERRIDE_kf_bfly5
print("#endif")  # RADIX_TWO_ONLY
