#!/usr/bin/env python3
# license:BSD-3-Clause
"""Exercise VPX's FFmpeg, with the decoder denied access to Homebrew."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

if len(sys.argv) != 3:
    raise SystemExit("usage: test_ffmpeg_vpx_macos.py <video-test> <vpx-frameworks>")
video_test, frameworks = (Path(arg).resolve(strict=True) for arg in sys.argv[1:])
script = Path(__file__).with_name("test_video_macos.py")
with tempfile.TemporaryDirectory(prefix="vpmu-vpx-ffmpeg-", dir=os.environ.get("VPMU_TEST_ROOT")) as scratch:
    root = Path(scratch)
    contents = root / "VPX.app" / "Contents"
    macos = contents / "MacOS"
    macos.mkdir(parents=True)
    (contents / "Frameworks").symlink_to(frameworks, target_is_directory=True)
    executable = macos / "video-test"
    shutil.copy2(video_test, executable)
    subprocess.run(["/usr/bin/install_name_tool", "-add_rpath", "@executable_path/../Frameworks", str(executable)], check=True)
    subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", str(executable)], check=True, capture_output=True)
    wrapper = root / "sandboxed-video-test"
    profile = '(version 1)(allow default)(deny file-read* (subpath "/opt/homebrew"))'
    wrapper.write_text("#!/bin/sh\nexec /usr/bin/sandbox-exec -p " + shlex.quote(profile) + " "
                       + shlex.quote(str(executable)) + ' "$@"\n', encoding="utf-8")
    wrapper.chmod(0o755)
    env = os.environ.copy()
    env.pop("VPMU_PROC_FFMPEG_LIBDIR", None)
    env.pop("DYLD_LIBRARY_PATH", None)
    env.pop("DYLD_FALLBACK_LIBRARY_PATH", None)
    subprocess.run([sys.executable, str(script), str(wrapper)], env=env, check=True, timeout=120)
    (contents / "Frameworks").unlink()
    (contents / "Frameworks").mkdir()
    missing = subprocess.run([sys.executable, str(script), str(wrapper)], env=env,
                             capture_output=True, text=True, timeout=120)
    if missing.returncode == 0:
        raise SystemExit("video unexpectedly decoded without VPX's FFmpeg")
    print("VPX's FFmpeg decoded synthetic VP9 and alpha without access to Homebrew")
