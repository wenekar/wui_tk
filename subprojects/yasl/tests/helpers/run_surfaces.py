#!/usr/bin/env python3
"""Run the public surface/GPU contract tests on private Weston and Xwayland."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from graphics import graphics_env

def wait_for(process, ready):
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError('Display server stopped before readiness')
        if ready():
            return
        time.sleep(0.02)
    raise TimeoutError('Display server readiness')

def run_case(binary, args, env, label, allow_skip=False, check_leaks=True):
    print('Testing', Path(binary).name, *args, 'on', label, flush=True)
    # The Vulkan loader unloads the Vulkan driver before LeakSanitizer runs at exit, so
    # allocations that the driver never frees are reported as leaks in frames without a
    # module name, and no suppression can match them. Cases that load a Vulkan driver turn
    # the leak check off and retain the other AddressSanitizer checks.
    if not check_leaks:
        env = dict(env, ASAN_OPTIONS=env.get('ASAN_OPTIONS', '') + ':detect_leaks=0')
    result = subprocess.run([binary, *args], env=env, timeout=15)
    # With allow_skip, exit status 77 reports a missing optional capability.
    if allow_skip and result.returncode == 77:
        print('Skipped', Path(binary).name, *args, flush=True)
    elif result.returncode:
        raise subprocess.CalledProcessError(result.returncode, [binary, *args])

def start_xwayland(xwayland, args, env, root, name, log, servers):
    """Starts Xwayland on the running compositor and returns its DISPLAY value."""
    display_file = root/name
    with display_file.open('w') as fd:
        x = subprocess.Popen([xwayland, '-displayfd', str(fd.fileno()), *args,
            '-noreset', '-nolisten', 'tcp'], env=env,
            pass_fds=(fd.fileno(),), stdout=log, stderr=log)
    servers.append(x)
    wait_for(x, lambda: bool(display_file.read_text().strip()))
    return ':' + display_file.read_text().strip()

def main():
    # Optional trailing binaries run only in the X11 phase.
    weston, xwayland, contract, hello, tablet, gl, vulkan, notepad, *x11_only = sys.argv[1:]
    servers = []
    with tempfile.TemporaryDirectory(prefix='yasl-surfaces-') as directory:
        root = Path(directory)
        env = os.environ.copy()
        env.pop('WAYLAND_SOCKET', None)
        # Weston's headless output refreshes at 50 Hz, so presentation reports carry 20 ms.
        env.update(XDG_RUNTIME_DIR=directory, WAYLAND_DISPLAY='yasl-test',
                   XDG_SESSION_TYPE='wayland', YASL_TEST_REFRESH_NS='20000000')
        drivers = graphics_env(env)
        env.update(drivers)
        with (root/'weston.log').open('w+') as wl_log, (root/'xwayland.log').open('w+') as x_log:
            try:
                wl = subprocess.Popen([weston, '--backend=headless', '--renderer=gl',
                    '--socket=yasl-test', '--idle-time=0', '--no-config',
                    '--width=1024', '--height=768', '--refresh-rate=50000'],
                    env=env, stdout=wl_log, stderr=wl_log)
                servers.append(wl)
                wait_for(wl, lambda: (root/'yasl-test').is_socket())
                # Xwayland -shm has no DRI3, so Mesa presents GL frames with PutImage
                # instead of Present, and YASL reports them UNTRACKED.
                env['DISPLAY'] = start_xwayland(xwayland, ['-shm'], env, root, 'display',
                                                x_log, servers)
                for backend in ('wayland', 'x11'):
                    case = env.copy()
                    if backend == 'x11':
                        case.pop('WAYLAND_DISPLAY', None)
                        case['XDG_SESSION_TYPE'] = 'x11'
                        case['YASL_TEST_X11_GL_REPORTS'] = 'untracked'
                    # Of these cases, only the IMMEDIATE Vulkan case can skip: a driver
                    # without that present mode exits 77.
                    cases = [(contract,[backend],False), (gl,[backend],False),
                            (vulkan,[backend],False), (vulkan,[backend,'immediate'],True),
                            (tablet,['--backend',backend,'--smoke-test'],False),
                            (notepad,['--smoke-test'],False)]
                    if backend == 'x11':
                        cases += [(binary, [], False) for binary in x11_only]
                    for binary, args, allow_skip in cases:
                        if binary != '-':
                            run_case(binary, args, case, backend, allow_skip,
                                     check_leaks=binary != vulkan)
                    # hello runs until closed: it must survive its first frames.
                    if hello == '-':
                        continue
                    print('Testing', Path(hello).name, backend, flush=True)
                    process = subprocess.Popen([hello], env=case)
                    try:
                        process.wait(timeout=1)
                        raise RuntimeError(f'{Path(hello).name} exited with {process.returncode}')
                    except subprocess.TimeoutExpired:
                        process.terminate()
                        process.wait()
                # Zink presents EGL frames through Mesa's Vulkan WSI, which creates its own
                # fifo, commit timer, and tearing control on the GL surface; a second object
                # of the same kind is a fatal protocol error. Zink requires a hardware Vulkan
                # driver, and test_gl exits 77 when Mesa falls back to another driver.
                if gl != '-' and not drivers:
                    case = dict(env, MESA_LOADER_DRIVER_OVERRIDE='zink',
                                YASL_TEST_GL_RENDERER='zink')
                    run_case(gl, ['wayland'], case, 'wayland zink', allow_skip=True,
                             check_leaks=False)
                # Xwayland on the render node (glamor) has DRI3, so Mesa DRI drivers present
                # GL frames with Present and report SHOWN with ESTIMATED frame-step times.
                # Zink presents through Mesa's Vulkan X11 WSI, whose serials YASL cannot
                # match, so its frames report UNTRACKED.
                if not drivers:
                    glamor = dict(env, DISPLAY=start_xwayland(xwayland, [], env, root,
                        'display-glamor', x_log, servers), XDG_SESSION_TYPE='x11')
                    glamor.pop('WAYLAND_DISPLAY', None)
                    run_case(contract, ['x11'], glamor, 'x11 glamor')
                    for binary in x11_only:
                        if 'cpu-present' in Path(binary).name:
                            run_case(binary, [], glamor, 'x11 glamor')
                    if gl != '-':
                        run_case(gl, ['x11'], dict(glamor, YASL_TEST_X11_GL_REPORTS='shown'),
                                 'x11 glamor')
                        case = dict(glamor, MESA_LOADER_DRIVER_OVERRIDE='zink',
                                    YASL_TEST_GL_RENDERER='zink',
                                    YASL_TEST_X11_GL_REPORTS='untracked')
                        run_case(gl, ['x11'], case, 'x11 glamor zink', allow_skip=True,
                                 check_leaks=False)
            except BaseException:
                for log in (wl_log,x_log):
                    log.flush();log.seek(0);print(log.read(), file=sys.stderr)
                raise
            finally:
                for server in reversed(servers):
                    server.terminate()
                    try:
                        server.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        server.kill();server.wait()
if __name__ == '__main__':
    main()
