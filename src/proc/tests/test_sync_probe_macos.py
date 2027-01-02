#!/usr/bin/env python3
# license:BSD-3-Clause
"""Measure synthetic audio/video startup, without actual game assets or a sound device."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

if len(sys.argv) != 3:
    raise SystemExit("usage: test_sync_probe_macos.py <probe> <ffmpeg>")
probe, ffmpeg = (str(Path(value).resolve()) for value in sys.argv[1:])
with tempfile.TemporaryDirectory(prefix="vpmu-sync-probe-", dir=os.environ.get("VPMU_TEST_ROOT")) as scratch:
    assets = Path(scratch) / "assets"
    (assets / "screen").mkdir(parents=True)
    (assets / "sounds").mkdir()
    (assets / "ROOT").write_text("JSON scene.json\n", encoding="utf-8")
    scene = [
        {"SCREENS": [{"main": {"width": 1920, "height": 1080}}]},
        {"Rectangle": {"id": "background", "container": "main", "width": 1920, "height": 1080, "fillColor": [0, 0, 255]}},
        {"Video": {"id": "video", "container": "main", "width": 1920, "height": 1080, "pathname": "red.mp4", "enableSync": "beep", "z": 1, "enabled": False}},
        {"Channel": {"id": "test-channel"}},
        {"ChannelGroup": {"id": "test-group", "channels": ["test-channel"]}},
        {"Sound": {"id": "beep", "pathname": "tone.wav", "channelGroup": "test-group"}},
    ]
    (assets / "scene.json").write_text(json.dumps(scene), encoding="utf-8")
    with wave.open(str(assets / "sounds/tone.wav"), "wb") as audio:
        audio.setnchannels(2)
        audio.setsampwidth(2)
        audio.setframerate(44100)
        audio.writeframes(struct.pack("<hh", 10000, -10000) * 44100)
    subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-f", "lavfi", "-i",
                    "color=c=red:size=1920x1080:rate=30", "-frames:v", "60", "-c:v", "libx264",
                    "-preset", "ultrafast", "-pix_fmt", "yuv420p", str(assets / "screen/red.mp4")],
                   check=True, timeout=60)
    subprocess.run([probe, str(assets)], check=True, timeout=90)
