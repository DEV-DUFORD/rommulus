"""Encode and check a deterministic 10-second mono low-delay Opus workload."""

from ctypes import CDLL, POINTER, byref, c_int, c_int16, c_ubyte, c_void_p
from ctypes.util import find_library
from math import pi, sin
from pathlib import Path
import sys


rate, samples, packet_bytes = 24000, 240, 60
lib = find_library("opus")
if not lib:
    raise SystemExit("Host libopus is required to create the benchmark packets")
opus = CDLL(lib)
opus.opus_encoder_create.restype = opus.opus_decoder_create.restype = c_void_p
opus.opus_encoder_ctl.argtypes = [c_void_p, c_int]
opus.opus_encode.argtypes = [c_void_p, POINTER(c_int16), c_int, POINTER(c_ubyte), c_int]
opus.opus_decode.argtypes = [c_void_p, POINTER(c_ubyte), c_int, POINTER(c_int16), c_int, c_int]
opus.opus_encoder_destroy.argtypes = opus.opus_decoder_destroy.argtypes = [c_void_p]
error = c_int()
enc = opus.opus_encoder_create(rate, 1, 2051, byref(error))  # OPUS_APPLICATION_RESTRICTED_LOWDELAY
if not enc or error.value:
    raise SystemExit(f"Opus encoder init: {error.value}")
dec = opus.opus_decoder_create(rate, 1, byref(error))
if not dec or error.value:
    raise SystemExit(f"Opus decoder init: {error.value}")
if opus.opus_encoder_ctl(enc, 4002, 48000) or opus.opus_encoder_ctl(enc, 4006, 0):
    raise SystemExit("Cannot set 48 kbps CBR")

packet = (c_ubyte * packet_bytes)()
pcm = (c_int16 * samples)()
stream = bytearray()
for i in range(1000):
    # Include attacks as well as sustained tones to exercise CELT short blocks.
    note = (220, 330, 440, 550, 660, 440, 330, 275)[(i // 25) % 8]
    for j in range(samples):
        t = (i % 25 * samples + j) / rate
        phase = 2 * pi * t
        pcm[j] = int((1 - 4 * t) * (8400 * sin(note * phase) +
                     2600 * sin(3 * note * phase) + 900 * sin(8300 * phase)))
    length = opus.opus_encode(enc, pcm, samples, packet, packet_bytes)
    if length != packet_bytes or packet[0] < 128 or packet[0] & 7:
        raise SystemExit(f"Unexpected Opus packet {i}: {length} bytes, TOC {packet[0]}")
    if opus.opus_decode(dec, packet, length, pcm, samples, 0) != samples:
        raise SystemExit(f"Failed to decode packet {i}")
    stream.extend(packet)
opus.opus_encoder_destroy(enc)
opus.opus_decoder_destroy(dec)
Path(sys.argv[1]).write_bytes(stream)
print("Verified 1000 mono Opus packets, 24 kHz, 48 kbps, 10 ms each")
