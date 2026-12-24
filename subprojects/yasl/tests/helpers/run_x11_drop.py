#!/usr/bin/env python3
"""Run the X11 drop test on Xwayland under a private headless weston.

Exit 77 (skip) when weston or Xwayland is not installed."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from graphics import dump_logs, start_weston, start_xwayland, stop_servers

SKIP = 77


def main():
    (test,) = sys.argv[1:]
    weston = shutil.which('weston')
    xwayland = shutil.which('Xwayland')
    if not weston or not xwayland:
        print('SKIP: needs weston and Xwayland')
        raise SystemExit(SKIP)
    servers = []
    code = 1
    with tempfile.TemporaryDirectory(prefix='yasl-drop-x11-') as directory:
        root = Path(directory)
        socket = 'yasl-drop-x11'
        env = os.environ.copy()
        for name in ('DISPLAY', 'WAYLAND_DISPLAY', 'WAYLAND_SOCKET'):
            env.pop(name, None)
        env.update(XDG_RUNTIME_DIR=directory, XDG_SESSION_TYPE='wayland',
                   WAYLAND_DISPLAY=socket)
        with (root / 'weston.log').open('w+') as wl_log, (root / 'xwayland.log').open('w+') as x_log:
            try:
                start_weston(weston, root, env, wl_log, servers, socket=socket, renderer='pixman')
                env['DISPLAY'] = start_xwayland(xwayland, ['-shm'], env, root, 'display',
                                                x_log, servers)
                env.pop('WAYLAND_DISPLAY', None)
                code = subprocess.run([test], env=env, timeout=240).returncode
            except BaseException:
                dump_logs(wl_log, x_log)
                raise
            finally:
                stop_servers(servers)
    if code:
        raise SystemExit(code)


if __name__ == '__main__':
    main()
