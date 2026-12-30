"""Smoke-test Meson renderer option resolution, summary values, and reconfiguration."""

import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = [
    '--buildtype=plain', '--wrap-mode=nodownload', '-Dtests=false', '-Dbenchmarks=false',
    '-Dexamples=false', '-Dhost_sdl3=disabled', '-Dhost_yasl=disabled', '-Daccessibility=disabled',
]
MAC = sys.platform == 'darwin'


def meson(program, *args):
    command = [sys.executable, program] if program.endswith('.py') else [program]
    result = subprocess.run(
        [*command, *args], cwd=ROOT, text=True, capture_output=True, timeout=180
    )
    return result.returncode, result.stdout + result.stderr


def summary(out, key):
    match = re.search(rf'^\s*{re.escape(key)}\s*:\s*(.*?)\s*$', out, re.M)
    assert match, f'missing summary value {key!r}\n{out}'
    return match.group(1)


def check(out, option, cpu, metal, vulkan):
    got = {
        'Renderer option': summary(out, 'Renderer option'),
        'CPU render': summary(out, 'CPU render'),
        'Metal': summary(out, 'Metal'),
        'Vulkan': summary(out, 'Vulkan'),
    }
    want = {
        'Renderer option': option,
        'CPU render': 'YES' if cpu else 'NO',
        'Metal': 'YES' if metal else 'NO',
        'Vulkan': 'YES' if vulkan else 'NO',
    }
    assert got == want, f'summary mismatch: {got} != {want}\n{out}'


def ok(program, *args):
    rc, out = meson(program, *args)
    assert rc == 0, f'meson failed with exit code {rc}\n{out}'
    return out


def main():
    program = sys.argv[1] if len(sys.argv) > 1 else (shutil.which('meson') or 'meson')
    with tempfile.TemporaryDirectory(prefix='wui_tk_renderer_options_') as tmp:
        root = Path(tmp)
        build = root / 'build'
        setup_args = BASE.copy()
        if sys.platform == 'win32':
            # The system python3.exe alias can point at the Microsoft Store.
            native = root / 'python.ini'
            native.write_text(f"[binaries]\npython3 = '{Path(sys.executable).as_posix()}'\n", encoding='utf-8')
            setup_args += ['--native-file', str(native)]
        out = ok(program, 'setup', str(build), *setup_args)
        vulkan_available = not MAC and summary(out, 'Vulkan') == 'YES'
        check(out, 'auto', True, MAC, vulkan_available)
        steps = [
            (['-Denabled_renderers=cpu'], ('cpu', True, False, False)),
        ]
        if MAC:
            steps.append((['-Denabled_renderers=metal'], ('metal', True, True, False)))
        elif vulkan_available:
            steps.append((['-Denabled_renderers=vulkan'], ('vulkan', True, False, True)))
        steps.append((['-Denabled_renderers=auto'], ('auto', True, MAC, vulkan_available)))
        for options, expected in steps:
            ok(program, 'configure', str(build), *options)
            out = ok(program, 'setup', '--reconfigure', str(build))
            check(out, *expected)
        bad = root / 'bad'
        cases = [
            ('', None),
            ('auto,cpu', 'cannot combine auto'),
            ('metal,vulkan', 'more than one GPU renderer'),
            ('vulkan' if MAC else 'metal',
             'not supported on macOS' if MAC else 'only supported on macOS'),
            ('bogus', None),
        ]
        if not MAC and not vulkan_available:
            cases.append(('vulkan', None))
        for option, needle in cases:
            shutil.rmtree(bad, ignore_errors=True)
            rc, out = meson(program, 'setup', str(bad), *setup_args, f'-Denabled_renderers={option}')
            assert rc != 0 and (needle is None or needle in out), f'{option!r}: expected {needle!r}\n{out}'
    print('renderer_options_test: all configurations passed')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
