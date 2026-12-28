python = find_program('python3', native: true)
# All Wayland wire tests call uninstrumented libwayland and xkbcommon, so they
# belong to extlib (skipped under MSan). The repro tests also carry the repro suite.
repro_wayland = [
    'repro_concurrency_egl', 'repro_lifecycle', 'repro_buffers_scaling',
    'repro_input_pointer', 'repro_keyboard_ime', 'repro_clipboard_dnd',
]
# yasl/vulkan.h includes <vulkan/vulkan.h>, so the header path must come with the library.
vulkan_headers = has_vulkan ? [vulkan_dep.partial_dependency(compile_args: true, includes: true)] : []
shared_dep = declare_dependency(link_with: yasl_lib.get_shared_lib(),
    include_directories: include_directories('../include'),
    dependencies: vulkan_headers)
foreach kind : ['static', 'shared']
    dep = kind == 'static' ? yasl_dep : shared_dep
    public_test = executable('yasl-' + kind + '-api-test', 'test_lifecycle.c', dependencies: dep)
    test(kind + '-api', public_test)
endforeach
pre_init_test = executable('yasl-public-api-test', 'common/test_public_api.c', dependencies: yasl_dep)
test('public-api', pre_init_test)
foreach std : ['c11', 'c17']
    header_test = executable('yasl-header-' + std + '-test', 'test_header_c11.c',
        include_directories: include_directories('../include'),
        dependencies: vulkan_headers,
        c_args: ['-pedantic-errors'], override_options: ['c_std=' + std])
    test('header-' + std, header_test)
endforeach
if add_languages('cpp', native: false, required: false)
    cpp_api = executable('yasl-cpp-api-test', 'test_api.cpp', dependencies: shared_dep,
        cpp_args: ['-pedantic-errors',
            '-DYASL_HAS_VULKAN=' + (has_vulkan ? '1' : '0'),
            '-DYASL_HAS_WAYLAND=' + (has_wayland ? '1' : '0'),
            '-DYASL_HAS_X11=' + (has_x11 ? '1' : '0'),
            '-DYASL_HAS_COCOA=' + (has_cocoa ? '1' : '0')], override_options: ['cpp_std=c++11'])
    test('cpp-api', cpp_api)
endif
headers = files('../include/yasl/yasl.h')
if has_vulkan
    headers += files('../include/yasl/vulkan.h')
endif
nm = find_program('nm')
export_args = ['--platform=' + system]
if get_option('b_sanitize').contains('address')
    export_args += ['--allow-export=__start_asan_globals', '--allow-export=__stop_asan_globals']
endif
test('public-exports', python, args: [files('helpers/check_exports.py')] + export_args +
    [nm, yasl_lib.get_shared_lib(), headers])

foreach unit : ['contracts', 'timing', 'frame_request', 'utf8', 'timers', 'loop', 'selection', 'events', 'gl_options', 'cpu_damage', 'monitors']
    exe = executable('yasl-' + unit + '-test', 'common/test_' + unit + '.c',
        include_directories: inc, dependencies: yasl_dep)
    test(unit, exe, is_parallel: not has_cocoa or unit != 'timers')
endforeach
if system == 'linux'
    runtime_test = executable('yasl-runtime-test', 'common/test_runtime.c',
        include_directories: inc, dependencies: yasl_dep)
    test('runtime', runtime_test)
endif
if has_cocoa
    cpu_rows_test = executable('yasl-cpu-rows-cocoa-test', 'cocoa/test_cpu_rows.m',
        include_directories: inc, dependencies: yasl_dep)
    test('cpu-rows-cocoa', cpu_rows_test)
endif
keyboard_sources = files('common/test_keyboard.c')
if not has_wayland
    keyboard_sources += files('../src/platform/wayland/keymap.c')
endif
if not has_x11
    keyboard_sources += files('../src/platform/x11/keymap.c')
endif
if not has_cocoa
    keyboard_sources += files('../src/platform/cocoa/keymap.c')
endif
keyboard = executable('yasl-keyboard-test', keyboard_sources, include_directories: inc, dependencies: yasl_dep)
test('keyboard', keyboard)
alloc = executable('yasl-input-alloc-test', ['common/test_input_alloc.c', '../src/common/input.c'],
    include_directories: inc, c_args: ['-Dmalloc=yasl_private_test_malloc'])
test('input-allocation-failure', alloc)
if system == 'linux'
    desktop = executable('yasl-desktop-test', 'common/test_desktop.c',
        include_directories: inc, dependencies: has_dbus ? [yasl_dep, dbus] : [yasl_dep])
    dbus_run = find_program('dbus-run-session', required: false)
    if has_dbus and dbus_run.found()
        test('desktop', dbus_run, args: ['--', desktop], suite: ['extlib'])
    else
        test('desktop', desktop, suite: ['extlib'])
    endif
endif
if has_wayland
    mock_compositor_lib = static_library(
        'yasl-mock-compositor',
        'wayland/mock_compositor.c',
        include_directories: include_directories('../include'),
        dependencies: [yasl_dep, dependency('threads')],
    )
    mock_compositor_dep = declare_dependency(
        link_with: mock_compositor_lib,
        include_directories: include_directories('wayland'),
        dependencies: [yasl_dep, dependency('threads')],
    )
    wayland_units = [
        'state', 'clipboard', 'drop', 'keyboard', 'modifiers', 'input',
        'tablet', 'cursor', 'relative_pointer', 'app_input',
        'move_resize',
        'popup_positioner', 'surface_lifetime', 'timestamp', 'monitors',
        'stage6_protocols', 'presentation', 'gl_swap_concurrency',
    ] + repro_wayland
    # These tests create GL surfaces on the mock EGL, which links into each executable
    # because its dlopen interposer must sit beside the static libyasl.
    mock_egl_units = has_wayland_egl ? ['stage6_protocols', 'repro_concurrency_egl', 'presentation',
        'gl_swap_concurrency'] : []
    foreach unit : wayland_units
        unit_sources = ['wayland/test_' + unit + '.c']
        if unit in mock_egl_units
            unit_sources += 'wayland/mock_egl.c'
        endif
        # stage6_protocols reads the private frame clock.
        exe = executable('yasl-' + unit + '-wayland-test', unit_sources,
            include_directories: unit == 'stage6_protocols' ? inc : [],
            dependencies: [yasl_dep, mock_compositor_dep])
        suites = unit in repro_wayland ? ['extlib', 'repro'] : ['extlib']
        test(unit + '-wayland', exe, suite: suites)
    endforeach
endif
if has_x11
    # window.c builds GL surfaces only with EGL, so gl_timing and present do not apply
    # without it.
    x11_units = ['state', 'surface', 'tablet'] + (has_egl ? ['gl_timing', 'present'] : [])
    foreach unit : x11_units
        exe = executable('yasl-' + unit + '-x11-test', 'x11/test_' + unit + '.c',
            include_directories: inc, dependencies: yasl_dep)
        test(unit + '-x11', exe)
    endforeach
    drop_x11 = executable('yasl-drop-x11-test', 'x11/test_drop.c',
        include_directories: inc, dependencies: [yasl_dep, x11])
    test('drop-x11', python, args: [files('helpers/run_x11_drop.py'), drop_x11], timeout: 300,
        suite: ['extlib'])
    if get_option('x11_tablet_tests')
        xorg = find_program('/usr/lib/Xorg', '/usr/lib/xorg/Xorg', 'Xorg')
        native_tablet = executable('yasl-tablet-x11-native-test', 'x11/test_tablet_native.c',
            include_directories: inc, dependencies: [yasl_dep, x11, xi])
        test('tablet-x11-native', python, args: [files('helpers/run_x11_tablet.py'), xorg, native_tablet], timeout: 30)
    endif
endif
x11_input_args = []
if has_x11 and get_option('integration_tests')
    x11_input_args += [
        executable('yasl-input-x11-test', 'x11/test_input.c',
            include_directories: inc, dependencies: [yasl_dep, x11]),
        executable('yasl-cpu-present-x11-test', 'x11/test_cpu_present.c',
            include_directories: inc, dependencies: [yasl_dep, x11]),
    ]
endif
if get_option('integration_tests')
    display_test_sources = has_cocoa ? files('cocoa/display.m') : []
    integration = executable('yasl-surface-integration', ['common/test_surface_integration.c'] + display_test_sources,
        include_directories: inc, dependencies: yasl_dep)
    gl_integration = '-'
    if has_gl_surfaces
        gl_integration = executable('yasl-gl-integration', 'common/test_gl.c',
            dependencies: yasl_dep)
    endif
    vulkan_integration = '-'
    if has_vulkan
        # The test creates the VkInstance itself, so it links the loader.
        vulkan_integration = executable('yasl-vulkan-integration', 'common/test_vulkan.c',
            dependencies: [yasl_dep, vulkan_dep])
    endif
    if system == 'linux'
        weston = find_program('weston')
        xwayland = find_program('Xwayland')
        test('surface-backends', python, args: [files('helpers/run_surfaces.py'), weston, xwayland,
            integration, hello_example, tablet_example, gl_integration, vulkan_integration, notepad_example] +
            x11_input_args, timeout: 120)
        if has_wayland and has_egl
            reconnect = executable('yasl-reconnect-test', 'wayland/test_reconnect.c',
                dependencies: has_vulkan ? [yasl_dep, vulkan_dep] : [yasl_dep],
                c_args: ['-DTEST_VULKAN=' + (has_vulkan ? '1' : '0')])
            test('reconnect-wayland', python, args: [files('helpers/run_reconnect.py'), weston, reconnect], timeout: 60)
        endif
    elif has_cocoa
        if get_option('cocoa_picker_test')
            picker = executable('yasl-picker-cocoa-test', 'cocoa/test_picker.m',
                include_directories: inc, dependencies: yasl_dep)
            test('picker-cocoa', picker, timeout: 30, is_parallel: false)
        endif
        test('surface-cocoa', integration, args: ['cocoa'], timeout: 30, is_parallel: false)
        foreach unit : ['native', 'ownership', 'keyboard', 'tablet', 'cursor', 'pacing', 'software-stage', 'drop', 'mixed_scale',
                        'menu', 'event_tracking']
            extension = unit == 'native' ? '.c' : '.m'
            exe = executable('yasl-' + unit + '-cocoa-test', 'cocoa/test_' + unit + extension,
                include_directories: inc, dependencies: yasl_dep)
            test(unit + '-cocoa', exe, timeout: 30, is_parallel: false)
        endforeach
    endif
endif

if get_option('benchmarks')
    bench = executable('yasl-benchmark', 'benchmark.c',
        include_directories: inc, dependencies: yasl_dep)
    benchmark('core-bench', bench, timeout: 300)
endif
