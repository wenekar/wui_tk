# OS support: the loop and the sync primitives that the windowing backends use.
sources += files('loop.c')
if has_win32
    subdir('win32')
else
    subdir('posix')
endif
# Desktop services and helpers shared by the Linux backends.
if system == 'linux'
    subdir('freedesktop')
    subdir('linux')
endif

if has_wayland
    subdir('wayland')
endif
if has_x11
    subdir('x11')
endif
if has_cocoa
    subdir('cocoa')
endif
