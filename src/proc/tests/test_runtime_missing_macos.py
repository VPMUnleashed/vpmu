#!/usr/bin/env python3
# license:BSD-3-Clause
"""A synthetic game folder must fail cleanly if the macOS runtime is absent."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

if len(sys.argv) != 2:
    raise SystemExit("usage: test_runtime_missing_macos.py <tank-harness>")
harness = Path(sys.argv[1]).resolve(strict=True)
with tempfile.TemporaryDirectory(prefix="vpmu-runtime-missing-", dir=os.environ.get("VPMU_TEST_ROOT")) as scratch:
    root = Path(scratch)
    (root / "set/game/tank").mkdir(parents=True)
    (root / "state").mkdir()
    # A copy in an otherwise empty folder has no sibling host/module/venv.
    # The executable itself is not modified and no actual game files are used.
    copied = root / "tank-harness"
    shutil.copy2(harness, copied)
    result = subprocess.run([str(copied), str(root / "set"), str(root / "none.zip"), str(root / "state"), "1"],
                            capture_output=True, text=True, timeout=10)
    if result.returncode == 0 or "macOS runtime beside VPMU is incomplete" not in result.stderr:
        raise SystemExit("missing runtime was not reported cleanly:\n" + result.stderr)
    print("missing macOS runtime rejected before starting a game")
