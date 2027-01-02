#!/usr/bin/env python3
# license:BSD-3-Clause
"""Exercise the experimental macOS Python module against a simulated board."""

import os
import subprocess
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: test_pinproc_macos.py <module-directory> <board-harness>")

sys.path.insert(0, sys.argv[1])
import pinproc

assert hasattr(pinproc, "PinPROC")
assert hasattr(pinproc, "DMDBuffer")

# The stand-in must not open real hardware without the VPMU board link.
os.environ.pop("VPMU_PROC_LINK", None)
try:
    pinproc.PinPROC("pdb")
except OSError:
    pass
else:
    raise AssertionError("a P-ROC was found without a VPMU link")

board = subprocess.Popen(
    [sys.argv[2]], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
    stderr=subprocess.PIPE, text=True,
)
try:
    address = board.stdout.readline().strip()
    if not address.startswith("tcp:127.0.0.1:"):
        raise AssertionError("the synthetic board did not start")
    os.environ["VPMU_PROC_LINK"] = address
    proc = pinproc.PinPROC("pdb")
    states = proc.switch_get_states()
    assert len(states) == 256, f"unexpected switch count: {len(states)}"
    # A PDB machine supplies its own driver setup rather than using defaults.
    proc.driver_update_state({
        "driverNum": 5, "outputDriveTime": 0, "polarity": 0, "state": 0,
        "waitForFirstTimeSlot": 0, "timeslots": 0, "patterOnTime": 0,
        "patterOffTime": 0, "patterEnable": 0, "futureEnable": 0,
    })
    proc.driver_pulse(5, 20)
    proc.flush()
    # A subsequent read is a round trip, so the board has processed the pulse.
    assert len(proc.switch_get_states()) == 256
    del proc
finally:
    os.environ.pop("VPMU_PROC_LINK", None)
    output, errors = board.communicate(input="q", timeout=35)
    if board.returncode:
        raise AssertionError(f"synthetic board failed: {output} {errors}")

print("Python 3.14 module connected to the simulated P3-ROC board:", output.strip())
