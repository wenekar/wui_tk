"""Select graphics drivers and manage private display servers for tests."""
import json
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import time


def wait_for(process, ready, what='Display server', timeout=12, interval=0.005):
    """Polls ready() until it returns true, the process exits, or timeout elapses."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f'{what} stopped before readiness')
        if ready():
            return
        time.sleep(interval)
    raise TimeoutError(f'{what} readiness')


def start_weston(weston, root, env, log, servers, *, socket='yasl-test', renderer='gl',
                 refresh_rate=None, width=1024, height=768):
    """Starts a private headless Weston compositor and waits for its socket."""
    cmd = [weston, '--backend=headless', f'--renderer={renderer}', f'--socket={socket}',
           '--idle-time=0', '--no-config', f'--width={width}', f'--height={height}']
    if refresh_rate is not None:
        cmd.append(f'--refresh-rate={refresh_rate}')
    process = subprocess.Popen(cmd, env=env, stdout=log, stderr=log)
    servers.append(process)
    wait_for(process, lambda: (root / socket).is_socket(), 'Weston')
    return process


def start_xwayland(xwayland, args, env, root, name, log, servers):
    """Starts Xwayland on the running compositor and returns its DISPLAY value."""
    display_file = root / name
    with display_file.open('w') as fd:
        process = subprocess.Popen(
            [xwayland, '-displayfd', str(fd.fileno()), *args, '-noreset', '-nolisten', 'tcp'],
            env=env, pass_fds=(fd.fileno(),), stdout=log, stderr=log)
    servers.append(process)
    wait_for(process, lambda: bool(display_file.read_text().strip()), 'Xwayland')
    return ':' + display_file.read_text().strip()


def dump_logs(*logs, tail=None):
    """Flushes and writes each log file to stderr, optionally keeping the last tail bytes."""
    for log in logs:
        log.flush()
        if tail is None:
            log.seek(0)
        else:
            log.seek(0, 2)
            log.seek(max(0, log.tell() - tail))
        print(log.read(), file=sys.stderr)


def stop_servers(servers, *, resume=False):
    """Stops display servers in reverse startup order, resuming stopped processes if requested."""
    for server in reversed(servers):
        if server.poll() is not None:
            continue
        if resume:
            # A stopped server does not act on SIGTERM until it resumes.
            server.send_signal(signal.SIGCONT)
        server.terminate()
        try:
            server.wait(timeout=5)
        except subprocess.TimeoutExpired:
            server.kill()
            server.wait()


def lavapipe_icd():
    """Return the lavapipe driver file for the word size of this machine, or None.

    A system can have a 32-bit and a 64-bit file. The loader cannot load a
    driver of the other word size, so the first file is not always correct."""
    bits = str(struct.calcsize('P') * 8)
    for path in sorted(Path('/usr/share/vulkan/icd.d').glob('*lvp*.json')):
        try:
            arch = json.loads(path.read_text())['ICD'].get('library_arch', bits)
        except (OSError, ValueError, KeyError, AttributeError):
            continue
        if arch == bits:
            return path
    return None


def graphics_env(env):
    """Return the environment changes that select the drivers.

    With a render node, the compositor and the clients use the drivers that
    the system selects. Without one, or when LIBGL_ALWAYS_SOFTWARE=1 is set,
    they use llvmpipe and lavapipe. The compositor and the clients must agree:
    a compositor on llvmpipe cannot import the buffers of a hardware Vulkan
    driver, and Weston 15 stops with a segmentation fault when it tries."""
    nodes = Path('/dev/dri').glob('renderD*')
    if env.get('LIBGL_ALWAYS_SOFTWARE') != '1' and any(
            os.access(node, os.R_OK | os.W_OK) for node in nodes):
        return {}
    changes = {'LIBGL_ALWAYS_SOFTWARE': '1'}
    lavapipe = lavapipe_icd()
    if lavapipe:
        changes['VK_DRIVER_FILES'] = str(lavapipe)
    return changes
