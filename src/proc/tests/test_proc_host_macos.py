#!/usr/bin/env python3
# license:BSD-3-Clause
"""Run VPMU's existing Python host with a synthetic game and P3-ROC board.

This checks compatibility only. Running a real game also needs an OS-level
sandbox; the Python host's path and subprocess wrappers are not a boundary.
"""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

if len(sys.argv) != 4:
    raise SystemExit("usage: test_proc_host_macos.py <proc_host.py> <module-dir> <board-harness>")

host, module_dir, harness = (str(Path(value).resolve()) for value in sys.argv[1:])
fixture = '''\
import os
import pinproc
import yaml
import oscpy

def run():
    if os.environ.get("VPMU_SANDBOX_PROBE") == "1":
        # Test the OS boundary directly, not the host's Python path wrappers.
        import ctypes
        import errno
        import socket
        libc = ctypes.CDLL(None, use_errno=True)
        fd = libc.open(os.fsencode(os.environ["VPMU_TEST_OUTSIDE"]), os.O_CREAT | os.O_WRONLY, 0o600)
        if fd >= 0:
            libc.close(fd)
            raise AssertionError("sandbox allowed a write outside state")
        assert ctypes.get_errno() in (errno.EACCES, errno.EPERM)
        if os.environ.get("VPMU_SANDBOX_STRICT") == "1":
            for name in ("VPMU_TEST_PRIVATE", "VPMU_TEST_PRIVATE_LINK"):
                fd = libc.open(os.fsencode(os.environ[name]), os.O_RDONLY)
                if fd >= 0:
                    libc.close(fd)
                    raise AssertionError("sandbox allowed reading the private fixture")
                assert ctypes.get_errno() in (errno.EACCES, errno.EPERM)
            for name in ("VPMU_TEST_CODE_READONLY", "VPMU_TEST_WRITE_LINK"):
                fd = libc.open(os.fsencode(os.environ[name]), os.O_WRONLY | os.O_CREAT, 0o600)
                if fd >= 0:
                    libc.close(fd)
                    raise AssertionError("sandbox allowed an out-of-scope write")
                assert ctypes.get_errno() in (errno.EACCES, errno.EPERM)
            # Call libc directly: the host's Python subprocess wrappers are not a boundary.
            pid = ctypes.c_int()
            argv = (ctypes.c_char_p * 2)(b"/bin/echo", None)
            envp = (ctypes.c_char_p * 1)(None)
            rc = libc.posix_spawn(ctypes.byref(pid), b"/bin/echo", None, None, argv, envp)
            if rc == 0:
                os.waitpid(pid.value, 0)
                raise AssertionError("sandbox allowed an unrelated executable")
            assert rc in (errno.EACCES, errno.EPERM), rc
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock.settimeout(2)
        try:
            blocked = sock.connect_ex(("203.0.113.1", 443))
            assert blocked in (errno.EACCES, errno.EPERM), blocked
        finally:
            sock.close()
        if os.environ.get("VPMU_SANDBOX_STRICT") == "1":
            sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            sock.settimeout(2)
            try:
                blocked = sock.connect_ex(("127.0.0.1", 1))
                assert blocked in (errno.EACCES, errno.EPERM), blocked
            finally:
                sock.close()
    proc = pinproc.PinPROC("pdb")
    assert len(proc.switch_get_states()) == 256
    proc.driver_update_state({
        "driverNum": 5, "outputDriveTime": 0, "polarity": 0, "state": 0,
        "waitForFirstTimeSlot": 0, "timeslots": 0, "patterOnTime": 0,
        "patterOffTime": 0, "patterEnable": 0, "futureEnable": 0,
    })
    proc.driver_pulse(5, 20)
    proc.flush()
    assert len(proc.switch_get_states()) == 256
    assert yaml.safe_load("value: 42")["value"] == 42
    with open(os.path.join(os.environ["VPMU_PROC_STATE"], "fixture-result.txt"), "w") as result:
        result.write("synthetic game completed")
'''

with tempfile.TemporaryDirectory(prefix="vpmu-host-test-", dir=os.environ.get("VPMU_TEST_ROOT")) as scratch:
    # macOS commonly exposes the temporary directory through /var -> /private/var.
    # Sandbox path rules must name the resolved path used by the kernel.
    root = Path(scratch).resolve()
    code = root / "game" / "code"
    state = root / "state"
    code.mkdir(parents=True)
    state.mkdir()
    (code / "synthetic_game.py").write_text(fixture, encoding="utf-8")
    strict = os.environ.get("VPMU_PROC_SANDBOX_STRICT_TEST") == "1"
    sandboxed = strict or os.environ.get("VPMU_PROC_SANDBOX_TEST") == "1"
    profile = root / "test.sb"
    if sandboxed and not strict:
        # This is a focused write/network restriction test, not a complete
        # production policy. System and user-file reads are still permitted.
        profile.write_text(
            '(version 1)\n(allow default)\n(deny file-write*)\n'
            f'(allow file-write* (subpath {json.dumps(str(state))}))\n'
            '(deny network*)\n(allow network-outbound (remote ip "localhost:*"))\n',
            encoding="utf-8",
        )

    board = subprocess.Popen(
        [harness], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, text=True,
    )
    try:
        address = board.stdout.readline().strip()
        if not address.startswith("tcp:127.0.0.1:"):
            raise AssertionError("the synthetic board did not start")
        if strict:
            # This remains a test, not a supported or complete production profile.
            # Read access is scoped to the synthetic code, Python and system runtime.
            private = root / "private-fixture.txt"
            private.write_text("synthetic private data", encoding="utf-8")
            (code / "private-link").symlink_to(private)
            (code / "read-only-probe.txt").write_text("synthetic code data", encoding="utf-8")
            (state / "write-link").symlink_to(root / "outside-link-target.txt")
            port = int(address.rsplit(":", 1)[1].split("#", 1)[0])
            if not 2 <= port <= 65535:
                raise AssertionError("invalid synthetic board port")
            paths = [
                "/System/Library", "/usr/lib", "/private/var/db/dyld", "/dev",
                str(Path(sys.base_prefix).resolve()), str(Path(sys.prefix).resolve()),
                module_dir, str(code), str(state),
            ]
            read_rules = "".join(f'(allow file-read* (subpath {json.dumps(path)}))\n' for path in paths)
            executables = {str(Path(sys.executable).resolve())}
            # The Homebrew framework launcher execs this second Python binary.
            framework_python = Path(sys.base_prefix).resolve() / "Resources/Python.app/Contents/MacOS/Python"
            if framework_python.is_file():
                executables.add(str(framework_python.resolve()))
            exec_rules = "".join(f'(allow process-exec (literal {json.dumps(path)}))\n' for path in executables)
            profile.write_text(
                '(version 1)\n(allow default)\n'
                '(deny file-read*)\n(deny file-write*)\n(deny network*)\n(deny process-exec)\n'
                '(allow file-read-metadata)\n'
                '(allow file-read* (literal "/"))\n'
                + read_rules
                + f'(allow file-read* (literal {json.dumps(host)}))\n'
                + f'(allow file-write* (subpath {json.dumps(str(state))}))\n'
                + exec_rules
                + f'(allow network-outbound (remote ip "localhost:{port}"))\n',
                encoding="utf-8",
            )
        env = {
            "HOME": str(root),
            "PATH": os.defpath,
            "VPMU_PROC_CODE": str(code),
            "VPMU_PROC_GAME": str(code.parent),
            "VPMU_PROC_STATE": str(state),
            "VPMU_PROC_START": "synthetic_game:run",
            "VPMU_PROC_PATH": module_dir,
            "VPMU_PROC_LINK": address,
            "PYTHONDONTWRITEBYTECODE": "1",
        }
        command = [sys.executable, host]
        if sandboxed:
            env["VPMU_SANDBOX_PROBE"] = "1"
            env["VPMU_TEST_OUTSIDE"] = str(root / "outside-state.txt")
            if strict:
                env["VPMU_SANDBOX_STRICT"] = "1"
                env["VPMU_TEST_PRIVATE"] = str(root / "private-fixture.txt")
                env["VPMU_TEST_PRIVATE_LINK"] = str(code / "private-link")
                env["VPMU_TEST_CODE_READONLY"] = str(code / "read-only-probe.txt")
                env["VPMU_TEST_WRITE_LINK"] = str(state / "write-link")
            command = ["/usr/bin/sandbox-exec", "-f", str(profile)] + command
        result = subprocess.run(
            command, env=env, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30,
        )
        if result.returncode:
            raise AssertionError(f"synthetic host failed ({result.returncode}): {result.stdout} {result.stderr}")
        assert (state / "fixture-result.txt").read_text(encoding="utf-8") == "synthetic game completed"
        assert not (root / "outside-state.txt").exists()
        assert not (root / "outside-link-target.txt").exists()
    finally:
        already_failed = sys.exc_info()[0] is not None
        output, errors = board.communicate(input="q", timeout=35)
        if board.returncode and not already_failed:
            raise AssertionError(f"synthetic board failed: {output} {errors}")

print("VPMU Python host ran a synthetic game against the simulated board:", output.strip())
