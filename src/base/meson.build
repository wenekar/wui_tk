base_sources = files(
    'app_identity.c',
    'arena.c',
    'color.c',
    'config.c',
    'damage.c',
    'file.c',
    'file_dialog.c',
    'fs.c',
    'grow.c',
    'handle.c',
    'hash.c',
    'input/command.c',
    'input/config.c',
    'input/input.c',
    'input/keybind.c',
    'json.c',
    'latency_probe.c',
    'options.c',
    'path.c',
    'png.c',
    'proc.c',
    'signals.c',
    'srgb_tables.c',
    'str.c',
    'time.c',
    'unicode/scan.c',
    'unicode/uax29.c',
    'version.c',
)

if system == 'darwin'
    base_sources += files(
        'platform/darwin/file_dialog.m',
        'platform/darwin/notify.m',
        'platform/darwin/platform.c',
    )
elif system == 'windows'
    base_sources += files(
        'platform/win32/file_dialog.c',
        'platform/win32/platform.c',
    )
else
    base_sources += files(
        'platform/linux/file_dialog.c',
        'platform/linux/platform.c',
    )
endif

base_deps = [m_dep, thread_dep]
if has_json
    base_deps += [yyjson_dep]
endif
if system == 'darwin'
    base_deps += [dependency('appleframeworks', modules: ['AppKit', 'CoreFoundation', 'Foundation', 'UniformTypeIdentifiers', 'UserNotifications'])]
elif system == 'windows'
    base_deps += [
        cc.find_library('ole32'),
        cc.find_library('shell32'),
        cc.find_library('uuid'),
    ]
elif system == 'linux'
    base_deps += [dl_dep]
endif

wui_tk_base_lib = static_library(
    'wui_tk_base',
    base_sources,
    include_directories: src_inc,
    dependencies: base_deps,
    override_options: ['werror=true'],
    pic: true,
)

wui_tk_base_dep = declare_dependency(
    link_with: wui_tk_base_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: base_deps,
)
