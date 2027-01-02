#!/usr/bin/env python3
# license:BSD-3-Clause
"""Run the test-only game starter with generated code and the simulated board."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

if len(sys.argv) != 7:
    raise SystemExit("usage: test_game_macos.py <test> <board> <python> <host> <module-dir> <assets>")
test = str(Path(sys.argv[1]).resolve())
board = str(Path(sys.argv[2]).resolve())
# Keep the virtualenv executable's symlink; resolving it loses its site-packages.
python = os.path.abspath(sys.argv[3])
host, module, assets = (str(Path(value).resolve()) for value in sys.argv[4:7])

fixture = '''\
import os
import socket
import time
import pinproc
import yaml
import oscpy

def run():
    proc = pinproc.PinPROC("pdb")
    assert len(proc.switch_get_states()) == 256
    proc.driver_update_state({"driverNum": 5, "outputDriveTime": 0, "polarity": 0, "state": 0,
                              "waitForFirstTimeSlot": 0, "timeslots": 0, "patterOnTime": 0,
                              "patterOffTime": 0, "patterEnable": 0, "futureEnable": 0})
    proc.driver_pulse(5, 20)
    proc.flush()
    assert len(proc.switch_get_states()) == 256
    assert yaml.safe_load("value: 42")["value"] == 42
    sock = socket.create_connection(("127.0.0.1", int(os.environ["VPMU_SYNTH_TEST_DISPLAY_PORT"])), timeout=5)
    assert b"1.7.1" in sock.recv(256)
    sock.sendall(b'{"setAttribute":{"id":"background","fillColor":[0,255,0]}}\\r\\n')
    sock.sendall(b'{"setAttribute":{"id":"beep","play":true}}\\r\\n')
    i = 0
    while True:
        i += 1
        with open(os.path.join(os.environ["VPMU_PROC_STATE"], "heartbeat"), "w") as f:
            f.write(str(i))
        time.sleep(0.05)
'''

with tempfile.TemporaryDirectory(prefix="vpmu-game-test-", dir=os.environ.get("VPMU_TEST_ROOT")) as scratch:
    root = Path(scratch).resolve()
    code = root / "set" / "game" / "code"
    state = root / "state"
    code.mkdir(parents=True)
    state.mkdir()
    (code / "synthetic_game.py").write_text(fixture, encoding="utf-8")
    shutil.copytree(assets, code / "assets")
    profile = root / "synthetic.sb"
    # Focused test profile, not a production sandbox: localhost and broad reads remain allowed.
    profile.write_text(
        '(version 1)\n(allow default)\n(deny file-write*)\n'
        f'(allow file-write* (subpath {json.dumps(str(state))}))\n'
        '(deny network*)\n(allow network-outbound (remote ip "localhost:*"))\n', encoding="utf-8")
    simulator = subprocess.Popen([board], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        address = simulator.stdout.readline().strip()
        if not address.startswith("tcp:127.0.0.1:"):
            raise AssertionError("synthetic board failed to start")
        result = subprocess.run([test, str(root), address, str(profile), python, host, module], timeout=30)
        if result.returncode:
            raise AssertionError(f"synthetic game test exited with {result.returncode}")
    finally:
        already_failed = sys.exc_info()[0] is not None
        output, errors = simulator.communicate(input="q", timeout=35)
        if simulator.returncode and not already_failed:
            raise AssertionError(f"synthetic board failed: {output} {errors}")
    print("synthetic board:", output.strip())
