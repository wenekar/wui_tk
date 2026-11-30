"""Embeds a Metal shader source in an Objective-C header.

Usage: embed_metal.py SOURCE OUTPUT [INCLUDE_DIR ...]

The output defines `kMetalShaderSource`, a static char array that holds the
expanded source and ends with a NUL byte. It is a byte array and not a string
literal: the source is longer than the 4,095 characters that ISO C requires
compilers to accept in one literal, and -Wpedantic reports a longer literal.
Pass it to Metal as `@(kMetalShaderSource)`. A line that reads
`#include "path"` is replaced by the file. The script looks for the file in
the directory of the including file and then in each INCLUDE_DIR. A file
that was included once is not included again. Angle bracket includes stay
as they are, because the Metal compiler resolves them.
"""

import re
import sys
from pathlib import Path

INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"\s*$')


def expand(path, include_dirs, seen):
    lines = []
    for line in path.read_text().splitlines(keepends=True):
        match = INCLUDE.match(line)
        if not match:
            lines.append(line)
            continue
        name = match.group(1)
        found = None
        for directory in [path.parent, *include_dirs]:
            candidate = (directory / name).resolve()
            if candidate.is_file():
                found = candidate
                break
        if found is None:
            sys.exit(f'embed_metal.py: {path}: cannot find "{name}"')
        if found in seen:
            continue
        seen.add(found)
        text = expand(found, include_dirs, seen)
        lines.append(text if text.endswith('\n') else text + '\n')
    return ''.join(lines)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    source = Path(sys.argv[1]).resolve()
    include_dirs = [Path(arg) for arg in sys.argv[3:]]
    text = expand(source, include_dirs, {source})
    lines = [
        '/* Generated from %s by embed_metal.py. Do not edit. */' % source.name,
        'static const char kMetalShaderSource[] = {',
    ]
    data = list(text.encode('utf-8')) + [0]
    for start in range(0, len(data), 12):
        row = ', '.join('0x%02x' % byte for byte in data[start:start + 12])
        lines.append('    ' + row + ',')
    lines.append('};')
    Path(sys.argv[2]).write_text('\n'.join(lines) + '\n')


main()
