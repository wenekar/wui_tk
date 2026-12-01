wayland_scanner = find_program('wayland-scanner', native: true)

# Each entry pairs an output stem with its vendored XML filename; xdg-decoration
# uses the shorter stem included by src/platform/wayland/internal.h.
wl_protocols = [
    ['xdg-shell', 'xdg-shell.xml'],
    ['xdg-decoration', 'xdg-decoration-unstable-v1.xml'],
    ['cursor-shape-v1', 'cursor-shape-v1.xml'],
    ['fractional-scale-v1', 'fractional-scale-v1.xml'],
    ['viewporter', 'viewporter.xml'],
    ['tablet-v2', 'tablet-v2.xml'],
    ['text-input-unstable-v3', 'text-input-unstable-v3.xml'],
    ['tearing-control-v1', 'tearing-control-v1.xml'],
    ['presentation-time', 'presentation-time.xml'],
    ['xdg-toplevel-drag-v1', 'xdg-toplevel-drag-v1.xml'],
    ['fifo-v1', 'fifo-v1.xml'],
    ['commit-timing-v1', 'commit-timing-v1.xml'],
    ['primary-selection-unstable-v1', 'primary-selection-unstable-v1.xml'],
    ['relative-pointer-unstable-v1', 'relative-pointer-unstable-v1.xml'],
    ['pointer-constraints-unstable-v1', 'pointer-constraints-unstable-v1.xml'],
    ['xdg-output-unstable-v1', 'xdg-output-unstable-v1.xml'],
]

wl_protocol_src = []
foreach proto : wl_protocols
    stem = proto[0]
    xml = files('xml' / proto[1])
    wl_protocol_src += custom_target(
        stem + '-client-protocol-h',
        input: xml,
        output: stem + '-client-protocol.h',
        command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
    )
    wl_protocol_src += custom_target(
        stem + '-protocol-c',
        input: xml,
        output: stem + '-protocol.c',
        command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
    )
endforeach
