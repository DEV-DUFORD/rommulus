"""Encode and verify a deterministic 10-second 20ms mono Opus workload (Selkies style)."""

from ctypes import CDLL, POINTER, byref, c_int, c_int16, c_ubyte, c_void_p
from ctypes.util import find_library
from math import pi, sin
from pathlib import Path
import sys

RATE = 24000
SAMPLES = RATE * 20 // 1000  # 480 samples = 20 ms
PACKETS = 500                # 500 * 20 ms = 10 s (matches 300 frames @ 30 FPS)
BITRATE = 32000              # 32 kbps CBR -> 80 bytes per 20 ms packet
PACKET_BYTES = BITRATE * 20 // (8 * 1000)


def main(out_path: str) -> None:
    lib = find_library("opus")
    if not lib:
        raise SystemExit("Host libopus is required to generate benchmark Opus packets")
    opus = CDLL(lib)
    opus.opus_encoder_create.restype = opus.opus_decoder_create.restype = c_void_p
    opus.opus_encoder_ctl.argtypes = [c_void_p, c_int]
    opus.opus_encode.argtypes = [c_void_p, POINTER(c_int16), c_int, POINTER(c_ubyte), c_int]
    opus.opus_decode.argtypes = [c_void_p, POINTER(c_ubyte), c_int, POINTER(c_int16), c_int, c_int]
    opus.opus_encoder_destroy.argtypes = opus.opus_decoder_destroy.argtypes = [c_void_p]

    error = c_int()
    enc = opus.opus_encoder_create(RATE, 1, 2051, byref(error))  # OPUS_APPLICATION_RESTRICTED_LOWDELAY
    if not enc or error.value:
        raise SystemExit(f"Opus encoder init failed: {error.value}")
    dec = opus.opus_decoder_create(RATE, 1, byref(error))
    if not dec or error.value:
        raise SystemExit(f"Opus decoder init failed: {error.value}")

    # OPUS_SET_BITRATE (4002), OPUS_SET_VBR (4006 = 0 CBR)
    if opus.opus_encoder_ctl(enc, 4002, BITRATE) or opus.opus_encoder_ctl(enc, 4006, 0):
        raise SystemExit("Failed configuring 32 kbps CBR Opus")

    packet = (c_ubyte * PACKET_BYTES)()
    pcm = (c_int16 * SAMPLES)()
    stream = bytearray()
    for i in range(PACKETS):
        note = (220, 330, 440, 550, 660, 440, 330, 275)[(i // 12) % 8]
        for j in range(SAMPLES):
            t = ((i % 12) * SAMPLES + j) / RATE
            phase = 2 * pi * t
            env = max(0.15, 1.0 - 3.5 * t)
            pcm[j] = int(env * (8400 * sin(note * phase)
                                + 2600 * sin(3 * note * phase)
                                + 900 * sin(8300 * phase)))
        length = opus.opus_encode(enc, pcm, SAMPLES, packet, PACKET_BYTES)
        if length != PACKET_BYTES:
            raise SystemExit(f"Unexpected Opus packet {i}: {length} bytes (expected {PACKET_BYTES})")
        if opus.opus_decode(dec, packet, length, pcm, SAMPLES, 0) != SAMPLES:
            raise SystemExit(f"Host Opus decode verification failed on packet {i}")
        stream.extend(packet)

    opus.opus_encoder_destroy(enc)
    opus.opus_decoder_destroy(dec)
    Path(out_path).write_bytes(stream)
    print(f"  audio: verified {PACKETS} mono Opus packets ({RATE} Hz, {BITRATE // 1000} kbps, 20 ms each)")


if __name__ == "__main__":
    main(sys.argv[1])
