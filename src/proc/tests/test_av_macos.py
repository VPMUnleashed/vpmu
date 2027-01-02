#!/usr/bin/env python3
# license:BSD-3-Clause
"""Generate synthetic assets, then exercise the macOS AV test executable."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave
import zipfile
import zlib

if len(sys.argv) != 2:
    raise SystemExit("usage: test_av_macos.py <test-executable>")
executable = str(Path(sys.argv[1]).resolve())

def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)

with tempfile.TemporaryDirectory(prefix="vpmu-av-test-", dir=os.environ.get("VPMU_TEST_ROOT")) as scratch:
    root = Path(scratch)
    assets = root / "assets"
    (assets / "screen").mkdir(parents=True)
    (assets / "sounds").mkdir()
    (assets / "ROOT").write_text("JSON scene.json\n", encoding="utf-8")
    scene = [
        {"SCREENS": [{"main": {"width": 8, "height": 8}}]},
        {"Rectangle": {"id": "background", "container": "main", "width": 8, "height": 8, "fillColor": [0, 0, 0]}},
        {"Rectangle": {"id": "tile", "container": "main", "width": 4, "height": 4, "fillColor": [255, 0, 0], "z": 1}},
        {"Image": {"id": "image", "container": "main", "x": 4, "y": 0, "width": 2, "height": 2, "pathname": "green.png", "z": 2}},
        {"Channel": {"id": "test-channel"}},
        {"ChannelGroup": {"id": "test-group", "channels": ["test-channel"]}},
        {"Sound": {"id": "beep", "pathname": "synthetic.wav", "channelGroup": "test-group"}},
    ]
    (assets / "scene.json").write_text(json.dumps(scene), encoding="utf-8")
    # 2x2 opaque green RGBA, generated here instead of using game imagery.
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 2, 2, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress((b"\0" + b"\0\xff\0\xff" * 2) * 2)) + chunk(b"IEND", b"")
    (assets / "screen" / "green.png").write_bytes(png)
    with wave.open(str(assets / "sounds" / "synthetic.wav"), "wb") as audio:
        audio.setnchannels(2)
        audio.setsampwidth(2)
        audio.setframerate(44100)
        audio.writeframes(struct.pack("<hh", 10000, -10000) * 16)
    archive = root / "assets.zip"
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_STORED) as out:
        for path in sorted(assets.rglob("*")):
            if path.is_file():
                out.write(path, "game/tank/assets/" + path.relative_to(assets).as_posix())
    subprocess.run([executable, str(assets), str(archive)], check=True, timeout=30)
