subdir('protocols')
# Expose the Wayland build directory on the include path so internal.h finds
# generated "protocols/*-client-protocol.h" headers.
inc = [inc, include_directories('.')]
sources += wl_protocol_src + files(
    'buffer.c',
    'clipboard.c',
    'cursor.c',
    'display.c',
    'drag.c',
    'ime.c',
    'keyboard.c',
    'keymap.c',
    'native.c',
    'output.c',
    'pointer.c',
    'popup.c',
    'seat.c',
    'surface.c',
    'tablet.c',
    'touch.c',
)
