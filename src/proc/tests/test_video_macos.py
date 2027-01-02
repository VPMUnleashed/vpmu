#!/usr/bin/env python3
# license:BSD-3-Clause
"""Create tiny synthetic VP9 videos and test them without game assets."""
import os
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
import zipfile
import zlib

if len(sys.argv) not in (3, 4, 10):
    raise SystemExit("usage: test_video_macos.py <test-executable> <ffmpeg> [display-test [game-script game-test board python host module]]")
executable, ffmpeg = (str(Path(value).resolve()) for value in sys.argv[1:3])
display_test = str(Path(sys.argv[3]).resolve()) if len(sys.argv) >= 4 else None

def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)

with tempfile.TemporaryDirectory(prefix="vpmu-video-test-", dir=os.environ.get("VPMU_TEST_ROOT")) as scratch:
    (Path(scratch) / "ROOT").write_text("# synthetic fixture\n", encoding="utf-8")
    (Path(scratch) / "invalid.webm").write_bytes(b"not a WebM fixture")
    video = Path(scratch) / "synthetic.webm"
    subprocess.run([
        ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-f", "lavfi",
        "-i", "color=c=red:size=16x16:rate=5", "-frames:v", "3", "-c:v", "libvpx-vp9",
        "-pix_fmt", "yuv420p", "-auto-alt-ref", "0", str(video),
    ], check=True, timeout=30)
    raw = b"".join(
        b"\0" + b"".join(bytes((255, 0, 0, 0 if x < 4 else 128 if x < 12 else 255)) for x in range(16))
        for _ in range(16)
    )
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")
    (Path(scratch) / "alpha.png").write_bytes(png)
    subprocess.run([
        ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-loop", "1", "-framerate", "5",
        "-i", str(Path(scratch) / "alpha.png"), "-frames:v", "3", "-c:v", "libvpx-vp9",
        "-pix_fmt", "yuva420p", "-auto-alt-ref", "0", str(Path(scratch) / "alpha.webm"),
    ], check=True, timeout=30)
    subprocess.run([executable, scratch], check=True, timeout=30)
    if display_test:
        assets = Path(scratch) / "assets"
        (assets / "screen").mkdir(parents=True)
        (assets / "sounds").mkdir()
        (assets / "ROOT").write_text("JSON scene.json\n", encoding="utf-8")
        scene = [
            {"SCREENS": [{"main": {"width": 16, "height": 16}}]},
            {"Rectangle": {"id": "background", "container": "main", "width": 16, "height": 16, "fillColor": [0, 0, 255]}},
            {"Video": {"id": "video", "container": "main", "width": 16, "height": 16, "pathname": "alpha.webm", "z": 1, "loop": True, "transparent": True}},
            {"Channel": {"id": "test-channel"}},
            {"ChannelGroup": {"id": "test-group", "channels": ["test-channel"]}},
            {"Sound": {"id": "beep", "pathname": "tone.wav", "channelGroup": "test-group"}},
        ]
        (assets / "scene.json").write_text(json.dumps(scene), encoding="utf-8")
        shutil.copyfile(Path(scratch) / "alpha.webm", assets / "screen" / "alpha.webm")
        with wave.open(str(assets / "sounds" / "tone.wav"), "wb") as audio:
            audio.setnchannels(2)
            audio.setsampwidth(2)
            audio.setframerate(44100)
            audio.writeframes(struct.pack("<hh", 10000, -10000) * 4410)
        archive = Path(scratch) / "assets.zip"
        with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_STORED) as out:
            for path in sorted(assets.rglob("*")):
                if path.is_file():
                    out.write(path, "game/tank/assets/" + path.relative_to(assets).as_posix())
        subprocess.run([display_test, str(assets), str(archive)], check=True, timeout=60)
        if len(sys.argv) == 10:
            subprocess.run([sys.executable, *sys.argv[4:10], str(assets)], check=True, timeout=60)
