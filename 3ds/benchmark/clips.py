"""Generate length-prefixed Constrained Baseline Annex B clips and verify replay."""

from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

CLIPS = (
    ("256x144", 300),
    ("320x240", 450),
    ("384x216", 500),
    ("400x240", 550),
    ("480x272", 650),
)


def pack(stream: bytes) -> bytes:
    frames = []
    for nal in re.split(b"\x00\x00\x00?\x01", stream):
        if not nal:
            continue
        kind = nal[0] & 31
        if kind == 9:  # Access unit delimiter
            frames.append(bytearray())
        elif kind in (1, 5, 7, 8):
            if not frames:
                frames.append(bytearray())
            if kind == 7 and (nal[1] != 66 or not (nal[2] & 0x40)):
                raise ValueError("Expected Constrained Baseline SPS")
            frames[-1].extend(b"\0\0\0\1" + nal)
    if len(frames) != 300 or not all(frames):
        raise ValueError(f"Expected 300 complete access units, got {len(frames)}")
    return b"".join(struct.pack("<I", len(frame)) + frame for frame in frames)


def encode_and_decode_ffmpeg(ffmpeg: str, size: str, kbps: int) -> tuple[bytes, bytes]:
    cmd = [ffmpeg, "-v", "error", "-xerror"]
    stream = subprocess.check_output(cmd + [
        "-f", "lavfi", "-i", f"testsrc2=size={size}:rate=30:duration=10",
        "-c:v", "libx264", "-threads", "1", "-profile:v", "baseline",
        "-preset", "veryfast", "-tune", "zerolatency", "-pix_fmt", "yuv420p",
        "-b:v", f"{kbps}k", "-maxrate", f"{kbps}k", "-bufsize", f"{kbps}k",
        "-x264-params", "aud=1:keyint=60:scenecut=0:ref=1:slices=1",
        "-f", "h264", "pipe:1",
    ])
    expected = subprocess.check_output(cmd + [
        "-f", "h264", "-i", "pipe:0", "-f", "rawvideo", "-pix_fmt", "yuv420p", "pipe:1",
    ], input=stream)
    return stream, expected


def encode_and_decode_gst(gst: str, size: str, kbps: int) -> tuple[bytes, bytes]:
    width, height = size.split("x")
    # Scrolling SMPTE + gradient + animated noise bar exercises full-frame motion & deblocking.
    stream = subprocess.check_output([
        gst, "-q",
        "videotestsrc", "num-buffers=300", "pattern=smpte", "horizontal-speed=2",
        "!", f"video/x-raw,format=I420,width={width},height={height},framerate=30/1",
        "!", "x264enc", "threads=1", "sliced-threads=false",
        "speed-preset=veryfast", "tune=zerolatency", "aud=true",
        "key-int-max=60", "bframes=0", "ref=1", "pass=cbr", f"bitrate={kbps}",
        f"option-string=scenecut=0:slices=1:vbv-maxrate={kbps}:vbv-bufsize={kbps}",
        "!", "video/x-h264,profile=constrained-baseline,stream-format=byte-stream,alignment=au",
        "!", "fdsink", "fd=1",
    ])
    expected = subprocess.check_output([
        gst, "-q",
        "fdsrc", "fd=0",
        "!", "h264parse",
        "!", "avdec_h264",
        "!", f"video/x-raw,format=I420,width={width},height={height}",
        "!", "fdsink", "fd=1",
    ], input=stream)
    return stream, expected


def main(ffmpeg_arg: str, verifier: str, directory: str) -> None:
    ffmpeg = shutil.which(ffmpeg_arg) if ffmpeg_arg else None
    gst = shutil.which("gst-launch-1.0")
    if not ffmpeg and not gst:
        raise SystemExit("Need either ffmpeg (with libx264) or gst-launch-1.0 (with x264enc + avdec_h264)")
    backend = f"ffmpeg ({ffmpeg})" if ffmpeg else f"gstreamer ({gst})"
    print(f"Generating 3DS H.264 benchmark clips via {backend}...")

    out_dir = Path(directory)
    out_dir.mkdir(parents=True, exist_ok=True)
    for size, kbps in CLIPS:
        stream, expected = (
            encode_and_decode_ffmpeg(ffmpeg, size, kbps)
            if ffmpeg
            else encode_and_decode_gst(gst, size, kbps)
        )
        width, height = map(int, size.split("x"))
        frame_bytes = width * height * 3 // 2
        if len(expected) != frame_bytes * 300:
            raise ValueError(f"{size}: expected {frame_bytes * 300} raw YUV bytes, got {len(expected)}")
        checksum = 2166136261
        for byte in expected[-frame_bytes:]:
            checksum = ((checksum ^ byte) * 16777619) & 0xFFFFFFFF
        clip = out_dir / f"{size}.bin"
        clip.write_bytes(pack(stream) + struct.pack("<I", checksum))
        actual = subprocess.check_output([verifier, str(clip), str(width), str(height)])
        if expected != actual:
            raise ValueError(f"{size}: pvavc decoded YUV does not match reference decoder")
        print(f"  {size}: 300 frames verified, {len(stream) * 8 // 10000} kbps ({clip.stat().st_size // 1024} KiB)")


if __name__ == "__main__":
    main(*sys.argv[1:])
