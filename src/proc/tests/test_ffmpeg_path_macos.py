#!/usr/bin/env python3
# license:BSD-3-Clause
"""Check the macOS FFmpeg runtime override with generated video fixtures only."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

if len(sys.argv) != 4:
    raise SystemExit("usage: test_ffmpeg_path_macos.py <video-test> <ffmpeg> <lib-dir>")
video_test, ffmpeg, library_dir = map(lambda value: Path(value).resolve(), sys.argv[1:])
video_script = Path(__file__).with_name("test_video_macos.py")
libraries = ("libavutil.61.dylib", "libswscale.10.dylib", "libavcodec.63.dylib", "libavformat.63.dylib")

with tempfile.TemporaryDirectory(prefix="vpmu-ffmpeg-path-", dir=os.environ.get("VPMU_TEST_ROOT")) as scratch:
    alternate = Path(scratch) / "alternate"
    alternate.mkdir()
    for name in libraries:
        (alternate / name).symlink_to((library_dir / name).resolve(strict=True))
    env = os.environ.copy()
    command = [sys.executable, str(video_script), str(video_test), str(ffmpeg)]
    env["VPMU_PROC_FFMPEG_LIBDIR"] = str(alternate)
    ok = subprocess.run(command, env=env, text=True, capture_output=True, timeout=90)
    if ok.returncode:
        raise SystemExit("alternate FFmpeg path did not decode synthetic VP9:\n" + ok.stdout + ok.stderr)
    env["VPMU_PROC_FFMPEG_LIBDIR"] = "relative-not-allowed"
    bad = subprocess.run(command, env=env, text=True, capture_output=True, timeout=90)
    if bad.returncode == 0 or "must be an absolute directory" not in bad.stderr:
        raise SystemExit("relative FFmpeg path was not rejected as expected:\n" + bad.stdout + bad.stderr)
    print("macOS FFmpeg: alternate directory decoded VP9; relative directory rejected")
