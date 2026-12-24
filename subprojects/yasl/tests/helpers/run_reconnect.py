#!/usr/bin/env python3
"""Stop and then kill Weston under a running client, start a new one on the same
socket, and require the client to reconnect: run_reconnect.py <weston> <client>.
The client commits frames while Weston is stopped, so their feedback is pending
when Weston dies."""
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time

from graphics import dump_logs, graphics_env, start_weston, stop_servers


def expect(client, word):
    line = client.stdout.readline().strip()
    if line != word:
        raise RuntimeError(f'client printed {line!r}, expected {word!r}')


def main():
    weston, binary = sys.argv[1:]
    signal.alarm(50)
    with tempfile.TemporaryDirectory(prefix='yasl-reconnect-') as directory:
        root = Path(directory)
        env = os.environ.copy()
        env.pop('WAYLAND_SOCKET', None)
        env.update(XDG_RUNTIME_DIR=directory, WAYLAND_DISPLAY='yasl-test')
        env.update(graphics_env(env))
        with (root/'weston.log').open('w+') as log:
            servers = []
            start_weston(weston, root, env, log, servers)
            client = subprocess.Popen([binary], env=env, stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, text=True)
            try:
                expect(client, 'ready')
                servers[0].send_signal(signal.SIGSTOP)
                client.stdin.write('stopped\n')
                client.stdin.flush()
                expect(client, 'committed')
                servers[0].send_signal(signal.SIGKILL)
                servers[0].wait()
                expect(client, 'lost')
                # Keep the socket absent past the initial 100 ms reconnect retry, then
                # bring Weston back before the 200 ms retry fires.
                time.sleep(0.15)
                start_weston(weston, root, env, log, servers)
                expect(client, 'restored')
                if client.wait(timeout=15) != 0:
                    raise RuntimeError(f'client exited with {client.returncode}')
            except BaseException:
                client.kill()
                dump_logs(log)
                raise
            finally:
                stop_servers(servers, resume=True)


if __name__ == '__main__':
    main()
