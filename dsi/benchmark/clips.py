"""Generate one length-prefixed Annex B access unit per picture and verify replay."""

from pathlib import Path
import re
import struct
import subprocess
import sys


def pack(stream):
    frames = []
    for nal in re.split(b"\x00\x00\x00?\x01", stream):
        if not nal:
            continue
        kind = nal[0] & 31
        if kind == 9:  # Access unit delimiter
            frames.append(bytearray())
        elif kind in (1, 5, 7, 8):
            if kind == 7 and (nal[1] != 66 or not nal[2] & 0x40):
                raise ValueError("Expected Constrained Baseline SPS")
            frames[-1].extend(b"\0\0\0\1" + nal)
    if len(frames) != 300 or not all(frames):
        raise ValueError("Expected 300 complete access units")
    return b"".join(struct.pack("<I", len(frame)) + frame for frame in frames)


def main(ffmpeg, verifier, directory):
    for size in ("160x120", "192x144", "256x144", "256x192"):
        cmd = [ffmpeg, "-v", "error", "-xerror"]
        stream = subprocess.check_output(cmd + [
            "-f", "lavfi", "-i", f"testsrc2=size={size}:rate=30:duration=10",
            "-c:v", "libx264", "-threads", "1", "-profile:v", "baseline",
            "-preset", "veryfast", "-tune", "zerolatency", "-pix_fmt", "yuv420p",
            "-b:v", "300k", "-maxrate", "300k", "-bufsize", "300k",
            "-x264-params", "aud=1:keyint=60:scenecut=0:ref=1:slices=1",
            "-f", "h264", "pipe:1",
        ])
        expected = subprocess.check_output(cmd + [
            "-f", "h264", "-i", "pipe:0", "-f", "rawvideo", "-pix_fmt", "yuv420p", "pipe:1",
        ], input=stream)
        width, height = map(int, size.split("x"))
        checksum = 2166136261
        for byte in expected[-(width * height * 3 // 2):]:
            checksum = ((checksum ^ byte) * 16777619) & 0xffffffff
        clip = Path(directory) / f"{size}.bin"
        clip.write_bytes(pack(stream) + struct.pack("<I", checksum))
        actual = subprocess.check_output([verifier, clip, *size.split("x")])
        if expected != actual:
            raise ValueError(f"{size}: decoded YUV does not match FFmpeg")
        print(f"{size}: 300 frames verified, {len(stream) * 8 // 10000} kbps")


if __name__ == "__main__":
    main(*sys.argv[1:])
