#!/usr/bin/env python3
"""Run a command under a private headless Weston and return its exit status.

Usage: with_weston.py COMMAND [ARGS...]

The Meson test setup `weston` runs the tests through this script. Weston starts with the
headless backend, the GL renderer, and a 50 Hz output, and its runtime directory and socket live
in a temporary directory under TMPDIR. COMMAND runs with WAYLAND_DISPLAY naming that socket and
XDG_RUNTIME_DIR naming that directory. The display, X authority, session bus, and session manager
variables and LD_PRELOAD inherited from the caller (SESSION_VARIABLES) reach neither process, so
a test can neither open windows on the session that started it nor reach that session's D-Bus
services. The exit status of COMMAND is returned unchanged, so 77 still reports a skipped test;
99 reports that Weston did not start.
"""

from __future__ import annotations

import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

SOCKET = "w"
START_TIMEOUT_S = 12.0
STOP_TIMEOUT_S = 5.0
HARNESS_ERROR = 99
# Without DBUS_SESSION_BUS_ADDRESS, D-Bus clients look for $XDG_RUNTIME_DIR/bus, which the private
# runtime directory does not contain, and D-Bus autolaunch requires DISPLAY, which the wrapper unsets.
SESSION_VARIABLES = (
    "DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XAUTHORITY",
    "DBUS_SESSION_BUS_ADDRESS", "SESSION_MANAGER", "ICEAUTHORITY", "LD_PRELOAD",
)


def stop(process: subprocess.Popen) -> None:
    if process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=STOP_TIMEOUT_S)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


def wait_for_socket(weston: subprocess.Popen, socket: Path) -> bool:
    deadline = time.monotonic() + START_TIMEOUT_S
    while not socket.is_socket():
        if weston.poll() is not None or time.monotonic() > deadline:
            return False
        time.sleep(0.02)
    return True


def main(argv: list[str]) -> int:
    if not argv:
        print(__doc__, file=sys.stderr)
        return 2
    weston_bin = shutil.which("weston")
    if not weston_bin:
        print("with_weston.py: weston is not installed", file=sys.stderr)
        return HARNESS_ERROR

    # Meson stops a test that exceeds its timeout with SIGTERM; raising SystemExit runs the
    # cleanup below, so neither Weston nor the command outlives the wrapper.
    signal.signal(signal.SIGTERM, lambda signum, frame: sys.exit(128 + signum))

    env = os.environ.copy()
    for name in SESSION_VARIABLES:
        env.pop(name, None)
    with tempfile.TemporaryDirectory(prefix="weston-") as runtime:
        env["XDG_RUNTIME_DIR"] = runtime
        log_path = Path(runtime) / "weston.log"
        with log_path.open("w+") as log:
            weston = subprocess.Popen(
                [weston_bin, "--backend=headless", "--renderer=gl", "--refresh-rate=50000",
                 f"--socket={SOCKET}", "--idle-time=0", "--no-config",
                 "--width=1024", "--height=768"],
                env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log)
            command = None
            try:
                if not wait_for_socket(weston, Path(runtime) / SOCKET):
                    log.seek(0)
                    sys.stderr.write(log.read())
                    print("with_weston.py: weston did not start", file=sys.stderr)
                    return HARNESS_ERROR
                env.update(WAYLAND_DISPLAY=SOCKET, XDG_SESSION_TYPE="wayland")
                command = subprocess.Popen(argv, env=env)
                status = command.wait()
                if status < 0:
                    status = 128 - status
                if status not in (0, 77):
                    log.seek(0)
                    sys.stderr.write(log.read())
                return status
            finally:
                if command is not None:
                    stop(command)
                stop(weston)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
