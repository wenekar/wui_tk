test_core = executable(
    'wui_tk_test_core',
    files('core/test_core.c'),
    include_directories: src_inc,
    dependencies: [wui_tk_base_dep],
)
test('wui_tk_core', test_core)

test_scene = executable(
    'wui_tk_test_scene',
    files('scene/test_scene.c'),
    include_directories: src_inc,
    dependencies: [wui_tk_scene_dep],
)
test('wui_tk_scene', test_scene)

test_font = executable(
    'wui_tk_test_font',
    files('font/test_font.c'),
    include_directories: src_inc,
    dependencies: [wui_tk_font_dep],
)
test('wui_tk_font', test_font)

render_test_env = environment()
if get_option('b_sanitize').contains('address')
    render_test_env.set('LSAN_OPTIONS', 'suppressions=' + (meson.project_source_root() / 'tests' / 'sanitizers' / 'lsan.supp'))
endif

test_render = executable(
    'wui_tk_test_render',
    files('render/test_render.c'),
    include_directories: src_inc,
    dependencies: [wui_tk_render_dep],
)
test('wui_tk_render', test_render, env: render_test_env)

ui_test_deps = [wui_tk_ui_dep, wui_tk_render_dep, wui_tk_host_yasl_dep]
if has_sdl3
    ui_test_deps += [wui_tk_host_sdl3_dep]
endif

test_ui = executable(
    'wui_tk_test_ui',
    files('ui/test_ui.c'),
    include_directories: src_inc,
    dependencies: ui_test_deps,
)
test('wui_tk_ui', test_ui)

if add_languages('cpp', native: false, required: false)
    test_cxx = executable(
        'wui_tk_test_cxx',
        files('ffi/test_cxx.cpp'),
        override_options: ['cpp_std=c++20', 'werror=true'],
        dependencies: [wui_tk_dep],
    )
    test('wui_tk_ffi_cxx', test_cxx)
endif
