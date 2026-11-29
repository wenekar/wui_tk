"""Embeds a CSS file in a C header.

Usage: embed_css.py SYMBOL INPUT OUTPUT

The output defines `SYMBOL`, a static C string that holds the text of the
input file and ends with a NUL byte. The build writes the header to its own
directory, so the source tree stays free of generated files.
"""

import sys
from pathlib import Path


def c_literal(line):
    out = ['"']
    for ch in line:
        if ch in ('"', '\\'):
            out.append('\\' + ch)
        elif ch == '\n':
            out.append('\\n')
        elif ch == '\t':
            out.append('\\t')
        elif ord(ch) < 0x20 or ord(ch) >= 0x7F:
            out.append('\\%03o' % ord(ch))
        else:
            out.append(ch)
    out.append('"')
    return ''.join(out)


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    symbol, source, output = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    data = source.read_bytes()
    body = [
        '/* Generated from %s. Do not edit. */' % source.name,
        'static const char %s[] = {' % symbol,
    ]
    row = []
    for byte in data:
        row.append('0x%02x' % byte)
        if len(row) == 12:
            body.append('    ' + ', '.join(row) + ',')
            row = []
    row.append('0x00')
    body.append('    ' + ', '.join(row))
    body.append('};')
    output.write_text('\n'.join(body) + '\n')


main()
