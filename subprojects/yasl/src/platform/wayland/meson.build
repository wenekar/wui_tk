subdir('protocols')
# Expose the Wayland build directory on the include path so internal.h finds
# generated "protocols/*-client-protocol.h" headers.
inc = [inc, include_directories('.')]
sources += wl_protocol_src + files(
    'backend.c',
    'buffer.c',
    'clipboard.c',
    'drag.c',
    'ime.c',
    'keyboard.c',
    'keymap.c',
    'native.c',
    'pointer.c',
    'popup.c',
    'shell.c',
    'surface.c',
)
