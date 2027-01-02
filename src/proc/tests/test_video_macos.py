#!/usr/bin/env python3
# license:BSD-3-Clause
"""Test tiny synthetic VP9 videos without game assets."""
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
from macos_video_fixtures import video

if len(sys.argv) not in (2, 3, 9):
    raise SystemExit("usage: test_video_macos.py <test-executable> [display-test [game-script game-test board python host module]]")
executable = str(Path(sys.argv[1]).resolve())
display_test = str(Path(sys.argv[2]).resolve()) if len(sys.argv) >= 3 else None

with tempfile.TemporaryDirectory(prefix="vpmu-video-test-", dir=os.environ.get("VPMU_TEST_ROOT")) as scratch:
    (Path(scratch) / "ROOT").write_text("# synthetic fixture\n", encoding="utf-8")
    (Path(scratch) / "invalid.webm").write_bytes(b"not a WebM fixture")
    for name in ("synthetic.webm", "alpha.webm", "changing.webm"):
        (Path(scratch) / name).write_bytes(video(name))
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
        if len(sys.argv) == 9:
            subprocess.run([sys.executable, *sys.argv[3:9], str(assets)], check=True, timeout=60)
