test_assert_args = is_msvc_syntax ? ['/UNDEBUG'] : ['-UNDEBUG']
has_c_threads = system != 'windows' or cc.has_header('threads.h')
render_test_env = {}
if get_option('b_sanitize').contains('address')
    render_test_env += {'LSAN_OPTIONS': 'suppressions=' + (meson.project_source_root() / 'tests' / 'sanitizers' / 'lsan.supp')}
endif
linux_tsan = system == 'linux' and get_option('b_sanitize').contains('thread')
if linux_tsan
    # TSan cannot see the synchronization in Mesa's disk cache or llvmpipe's worker pool.
    # Keep the driver calls visible so it can track Wayland locks across callbacks.
    render_test_env += {'MESA_SHADER_CACHE_DISABLE': 'true', 'LP_NUM_THREADS': '0'}
endif

dirgraph_script = meson.project_source_root() / 'tools' / 'dev' / 'dirgraph.py'
test('wui_tk_dirgraph_self_test', python, args: ['-I', dirgraph_script, '--self-test'])
test('wui_tk_dirgraph', python, args: ['-I', dirgraph_script, meson.project_source_root()])

renderer_options_script = meson.project_source_root() / 'tests' / 'render' / 'renderer_options_test.py'
meson_program = find_program('meson', required: false)
if meson_program.found() and not meson.is_subproject()
    test(
        'wui_tk_renderer_options',
        python,
        args: ['-I', renderer_options_script, meson_program.full_path()],
        timeout: 180,
    )
endif

# `meson test --setup weston` runs the tests under a private headless Weston, so tests that
# require a display run instead of returning 77, without reaching the session that runs meson.
# The setup omits the portal suite: wui_tk_file_dialog_portal fails with a display, because
# the installed portal backends that D-Bus activates after the mock portal stops then start and
# serve the request that the test expects to be unsupported. WUI_TK_TEST_REFRESH_NS gives the
# tests the 20 ms refresh interval of the 50 Hz Weston output.
if not meson.is_subproject()
    with_weston_script = meson.project_source_root() / 'tools' / 'dev' / 'with_weston.py'
    add_test_setup(
        'weston',
        exe_wrapper: [python, '-I', with_weston_script],
        exclude_suites: ['portal'],
        env: ['WUI_TK_TEST_REFRESH_NS=20000000'],
    )
endif

test_core = executable(
    'wui_tk_test_core',
    files('core/test_core.c'),
    c_args: test_assert_args + ['-DWUI_TK_TEST_VERSION="' + meson.project_version() + '"'],
    include_directories: src_inc,
    dependencies: [wui_tk_base_dep],
)
test('wui_tk_core', test_core)

test_session = executable(
    'wui_tk_test_session',
    files('core/session_test.c'),
    c_args: test_assert_args,
    include_directories: src_inc,
    dependencies: [wui_tk_base_dep],
)
test('wui_tk_session', test_session)

# Apple's libc does not ship <threads.h>; tests/compat provides a small
# pthreads-backed shim for targets that include it. Other platforms use
# their system header (the compat dir is only added on darwin).
threads_compat_inc = []
if host_machine.system() == 'darwin'
    threads_compat_inc = include_directories('compat')
endif

test_text_break = executable(
    'wui_tk_test_text_break',
    files('core/text_break_test.c'),
    c_args: test_assert_args,
    dependencies: [wui_tk_base_dep],
    override_options: ['werror=true'],
)
test('wui_tk_text_break', test_text_break)

test_file_dialog = executable(
    'wui_tk_test_file_dialog',
    files('core/file_dialog_test.c'),
    c_args: test_assert_args,
    dependencies: [wui_tk_base_dep, thread_dep],
    override_options: ['werror=true'],
)
test('wui_tk_file_dialog', test_file_dialog)
if system == 'linux'
    dbus_run_session = find_program('dbus-run-session', required: false)
    if dbus_run_session.found()
        test(
            'wui_tk_file_dialog_portal',
            dbus_run_session,
            args: ['--', test_file_dialog, '--portal-mock'],
            suite: 'portal',
        )
    endif
endif

if system != 'windows'
    test_app_identity = executable(
        'wui_tk_test_app_identity',
        files('util/app_identity_test.c'),
        c_args: test_assert_args,
        dependencies: [wui_tk_base_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_app_identity', test_app_identity)
endif

if has_yasl or has_sdl3
    app_nodes_test = executable(
        'wui_tk_test_app_nodes',
        files('app/nodes_test.c'),
        c_args: test_assert_args,
        dependencies: wui_tk_app_dep,
        override_options: ['werror=true'],
    )
    test('wui_tk_app_nodes', app_nodes_test)

    # The scheduling test reads the runner's private test hook in src/app/testing.h and
    # drives the runner with a fake window host, so it requires no display. Apple runners
    # attach no CPU present hook, and the fake host sleeps with nanosleep().
    if has_cpu_render and system != 'darwin' and system != 'windows'
        app_schedule_test = executable(
            'wui_tk_test_app_schedule',
            files('app/schedule_test.c'),
            c_args: test_assert_args,
            include_directories: src_inc,
            dependencies: wui_tk_app_dep,
            override_options: ['werror=true'],
        )
        test('wui_tk_app_schedule', app_schedule_test, timeout: 60)
    endif

    # The test compiles src/host/yasl/app_window.c with a fake YASL loop, so it requires no
    # display.
    if has_yasl
        app_window_yasl_test = executable(
            'wui_tk_test_app_window_yasl',
            files('host_yasl/app_window_test.c'),
            c_args: test_assert_args,
            include_directories: src_inc,
            dependencies: [wui_tk_app_dep, yasl_dep],
            override_options: ['werror=true'],
        )
        test('wui_tk_app_window_yasl', app_window_yasl_test)
    endif

    app_run_test = executable(
        'wui_tk_test_app_run',
        files('app/run_test.c'),
        include_directories: src_inc,
        dependencies: [wui_tk_app_dep, thread_dep] + vulkan_headers,
        c_args: test_assert_args + (has_sdl3 ? ['-DWUI_TK_TEST_HAS_SDL3=1'] : []),
        override_options: ['werror=true'],
    )
    app_surfaces = []
    if has_yasl
        app_surfaces += 'yasl'
    endif
    if has_sdl3
        app_surfaces += 'sdl3'
    endif
    app_renderers = []
    if has_cpu_render
        app_renderers += 'cpu'
    endif
    if has_vulkan
        app_renderers += 'vulkan'
    elif has_metal
        app_renderers += 'metal'
    endif
    foreach surface : app_surfaces
        foreach renderer : app_renderers
            # Cocoa gives CPU frames no presentation feedback.
            presented = 'any'
            if renderer == 'cpu'
                presented = surface == 'yasl' and system != 'darwin' ? 'shown' : 'none'
            elif renderer == 'vulkan' and system != 'darwin'
                presented = system == 'windows' ? 'if-supported' : 'shown'
            endif
            app_test_env = {
                'WUI_TK_SURFACE': surface,
                'WUI_TK_RENDERER': renderer,
                'WUI_TK_TEST_PRESENTED': presented,
            }
            if renderer == 'vulkan'
                app_test_env += render_test_env
            elif linux_tsan and has_vulkan and surface == 'sdl3' and renderer == 'cpu'
                # SDL uploads the CPU framebuffer through Gallium by default. Its GL
                # worker synchronization is invisible to TSan on Wayland.
                app_test_env += render_test_env + {'SDL_FRAMEBUFFER_ACCELERATION': 'vulkan'}
            endif
            test(
                'wui_tk_app_' + surface + '_' + renderer,
                app_run_test,
                env: app_test_env,
                is_parallel: false,
                timeout: 15,
            )
        endforeach
    endforeach
endif

# The pacer test reads the private pacer layout in src/host/pacer.h, and its producer threads
# require <threads.h> on Windows.
if has_c_threads
    test_host_pacer = executable(
        'wui_tk_test_host_pacer',
        files('host/pacer_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_host_common_dep, thread_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_host_pacer', test_host_pacer)
endif

if has_json
    test_json = executable(
        'wui_tk_test_json',
        files('util/json_test.c'),
        c_args: test_assert_args,
        dependencies: [wui_tk_base_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_json', test_json)
endif

if system != 'windows'
    test_options = executable(
        'wui_tk_test_options',
        files('util/options_test.c'),
        c_args: test_assert_args,
        dependencies: [wui_tk_base_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_options', test_options)

    test_proc = executable(
        'wui_tk_test_proc',
        files('util/proc_test.c'),
        c_args: test_assert_args,
        dependencies: [wui_tk_base_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_proc', test_proc)

    if system == 'linux'
        test_notify = executable(
            'wui_tk_test_notify',
            files('util/notify_test.c'),
            c_args: test_assert_args,
            dependencies: [wui_tk_base_dep],
            override_options: ['werror=true'],
        )
        test('wui_tk_notify', test_notify)
    endif

    test_input = executable(
        'wui_tk_test_input',
        files('input/input_test.c'),
        c_args: test_assert_args,
        dependencies: [wui_tk_base_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_input', test_input)
endif

if has_yasl and system != 'windows'
    test_watch = executable(
        'wui_tk_test_watch',
        files('loop/watch_test.c'),
        c_args: test_assert_args,
        dependencies: [wui_tk_host_yasl_dep, yasl_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_watch', test_watch)

    test_worker = executable(
        'wui_tk_test_worker',
        files('loop/worker_test.c'),
        c_args: test_assert_args,
        dependencies: [wui_tk_host_yasl_dep, yasl_dep, thread_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_worker', test_worker)

endif

if has_yasl
    host_yasl_test_names = [
        'host_registry',
        'host_veto',
        'observer',
        'popup_close_live',
        'stats',
        'translate_event',
        'window_present',
        'ui_input',
        'ui_root_destroy',
        'text_menu',
        'native_input',
        'key_route',
        'drop_route',
        'drop_route_regress',
    ]
    foreach name : host_yasl_test_names
        t = executable(
            'wui_tk_test_yasl_' + name,
            files('host_yasl/' + name + '_test.c'),
            c_args: test_assert_args,
            include_directories: name == 'observer' ? src_inc : [],
            dependencies: [wui_tk_host_yasl_dep, yasl_dep],
            override_options: ['werror=true'],
        )
        test('wui_tk_yasl_' + name, t)
    endforeach

    if has_accessibility and system == 'linux'
        test_yasl_accessibility = executable(
            'wui_tk_test_yasl_accessibility',
            files('host_yasl/accessibility_test.c'),
            c_args: test_assert_args + (accesskit_dlopen ? ['-DWUI_TK_TEST_ACCESSKIT_DLOPEN=1'] : []),
            include_directories: src_inc,
            dependencies: [wui_tk_host_yasl_dep, yasl_dep, dl_dep, thread_dep],
            override_options: ['werror=true'],
        )
        test(
            'wui_tk_yasl_accessibility',
            test_yasl_accessibility,
            depends: accesskit_shared_targets,
        )
    endif
endif

test_scene = executable(
    'wui_tk_test_scene',
    files('scene/test_scene.c'),
    c_args: test_assert_args,
    include_directories: src_inc,
    dependencies: [wui_tk_scene_dep],
)
test('wui_tk_scene', test_scene)

test_anim = executable(
    'wui_tk_test_anim',
    files('scene/anim_test.c'),
    c_args: test_assert_args,
    dependencies: [wui_tk_scene_dep, m_dep],
    override_options: ['werror=true'],
)
test('wui_tk_anim', test_anim)

test_scene_px = executable(
    'wui_tk_test_scene_px',
    files('scene/scene_px_test.c'),
    c_args: test_assert_args,
    dependencies: [wui_tk_scene_dep],
    override_options: ['werror=true'],
)
test('wui_tk_scene_px', test_scene_px)

if has_c_threads
    test_font = executable(
        'wui_tk_test_font',
        files('font/test_font.c'),
        c_args: test_assert_args,
        include_directories: [src_inc, threads_compat_inc],
        dependencies: [wui_tk_font_dep],
    )
    test('wui_tk_font', test_font)
endif

if system != 'windows'
    test_font_public = executable(
        'wui_tk_test_font_public',
        files('font/test_font_public.c'),
        c_args: test_assert_args,
        include_directories: [src_inc, threads_compat_inc],
        dependencies: [wui_tk_font_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_font_public', test_font_public)

    test_font_sessions = executable(
        'wui_tk_test_font_sessions',
        files('font/test_font_sessions.c'),
        c_args: test_assert_args,
        include_directories: threads_compat_inc,
        dependencies: [wui_tk_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_font_sessions', test_font_sessions)
endif

test_font_variant = executable(
    'wui_tk_test_font_variant',
    files('font/test_font_variant.c'),
    c_args: test_assert_args,
    include_directories: src_inc,
    dependencies: [wui_tk_font_dep],
)
test('wui_tk_font_variant', test_font_variant)

# The attached-family checks build their fixture fonts in memory (font/fixture_font.h), so
# they run without installed fonts or network access. Setting WUI_TK_TEST_UNINSTALLED_TTF to a
# font file whose family is not installed opts in to one more check: attaching the file by
# path adds its family to the session's family list.
test_font_text = executable(
    'wui_tk_test_font_text',
    files('font/test_font_text.c'),
    c_args: test_assert_args,
    include_directories: src_inc,
    dependencies: [wui_tk_font_dep, thread_dep, m_dep],
    override_options: ['werror=true'],
)
test('wui_tk_font_text', test_font_text, timeout: 120)

test_font_text_alloc = executable(
    'wui_tk_test_font_text_alloc',
    files('font/test_font_text_alloc.c'),
    c_args: test_assert_args,
    include_directories: src_inc,
    dependencies: [wui_tk_font_dep],
    override_options: ['werror=true'],
)
test('wui_tk_font_text_alloc', test_font_text_alloc)

test_font_cache = executable(
    'wui_tk_test_font_cache',
    files('font/test_font_cache.c'),
    c_args: test_assert_args,
    include_directories: src_inc,
    dependencies: [wui_tk_font_dep],
)
test('wui_tk_font_cache', test_font_cache)

if has_c_threads
    test_render = executable(
        'wui_tk_test_render',
        files('render/test_render.c'),
        c_args: test_assert_args,
        include_directories: [src_inc, threads_compat_inc],
        dependencies: [wui_tk_render_dep],
    )
    test('wui_tk_render', test_render, env: render_test_env)

    test_render_regression = executable(
        'wui_tk_test_render_regression',
        files('render/regression_test.c'),
        c_args: test_assert_args,
        include_directories: [src_inc, threads_compat_inc],
        dependencies: [wui_tk_render_dep],
        override_options: ['werror=true'],
    )
    foreach regression_case : ['stale-image', 'nearest-filter', 'atlas-lifetime']
        test(
            'wui_tk_render_regression_' + regression_case.replace('-', '_'),
            test_render_regression,
            args: [regression_case],
            env: render_test_env,
        )
    endforeach

    if has_cpu_render
        test_render_image_store = executable(
            'wui_tk_test_render_image_store',
            files('render/image_store_test.c'),
            c_args: test_assert_args,
            include_directories: [src_inc, threads_compat_inc],
            dependencies: [wui_tk_render_dep],
            override_options: ['werror=true'],
        )
        foreach image_case : ['cpu-draw', 'gpu-parity', 'nearest-filter', 'update', 'retire', 'gpu-transitions', 'free-function', 'formats']
            test(
                'wui_tk_render_image_store_' + image_case.replace('-', '_'),
                test_render_image_store,
                args: [image_case],
                env: render_test_env,
            )
        endforeach
    endif
endif

# Pixel-space text run cases select their check by name; GPU cases skip with exit 77 when the
# cell grid or a Vulkan device is unavailable.
if has_cpu_render
    test_render_text_run = executable(
        'wui_tk_test_render_text_run',
        files('render/text_run_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep, m_dep],
        override_options: ['werror=true'],
    )
    text_run_cases = [
        'cpu-pixels', 'clip', 'damage', 'layout', 'dpr', 'color-lcd', 'atlas-churn', 'atlas-saturation',
        'atlas-partial-repaint', 'epoch-repaint', 'gpu-build', 'vulkan-parity',
    ]
    foreach text_run_case : text_run_cases
        test(
            'wui_tk_render_text_run_' + text_run_case.replace('-', '_'),
            test_render_text_run,
            args: [text_run_case],
            env: render_test_env,
            timeout: 60,
        )
    endforeach

    test_render_text_run_alloc = executable(
        'wui_tk_test_render_text_run_alloc',
        files('render/text_run_alloc_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_render_text_run_alloc', test_render_text_run_alloc, env: render_test_env)
endif

test_render_pixel_scene_gpu = executable(
    'wui_tk_test_render_pixel_scene_gpu',
    files('render/pixel_scene_gpu_test.c'),
    c_args: test_assert_args,
    include_directories: src_inc,
    dependencies: [wui_tk_render_dep, m_dep] + (has_vulkan ? vulkan_headers : []),
    override_options: ['werror=true'],
)
foreach pixel_case : [
    'cpu-deep-clips', 'gpu-deep-clips', 'pixel-ops-offscreen', 'gpu-images',
    'external-vk-image', 'paths-and-rect-f', 'vvl-steady-state',
]
    test(
        'wui_tk_render_pixel_scene_gpu_' + pixel_case.replace('-', '_'),
        test_render_pixel_scene_gpu,
        args: [pixel_case],
        env: render_test_env,
        timeout: 60,
    )
endforeach

if has_vulkan
    test_vk_present_policy = executable(
        'wui_tk_test_vk_present_policy',
        files('render/vk_present_policy_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_vk_present_policy', test_vk_present_policy)

    test_vk_timing_ring = executable(
        'wui_tk_test_vk_timing_ring',
        files('render/vk_timing_ring_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep, wui_tk_host_common_dep, thread_dep] + vulkan_headers,
        override_options: ['werror=true'],
    )
    test('wui_tk_vk_timing_ring', test_vk_timing_ring, env: render_test_env, timeout: 30)

    if has_cell_grid
        test_vk_ubershader = executable(
            'wui_tk_test_vk_ubershader',
            files('render/vk_ubershader_test.c'),
            c_args: test_assert_args,
            include_directories: src_inc,
            dependencies: [wui_tk_ui_dep, wui_tk_render_dep, thread_dep] + vulkan_headers,
            override_options: ['werror=true'],
        )
        test('wui_tk_vk_ubershader', test_vk_ubershader, env: render_test_env, timeout: 30)
    endif
endif

# The live presentation test opens a YASL window and reads the Vulkan context internals; it
# returns 77 without a display.
if has_vulkan and has_yasl and system == 'linux'
    test_vk_present_live = executable(
        'wui_tk_test_vk_present_live',
        files('render/vk_present_live_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep, wui_tk_host_common_dep, yasl_dep, thread_dep] + vulkan_headers,
        override_options: ['werror=true'],
    )
    # Other GPU tests can delay presentation past the frame deadline this test measures.
    test('wui_tk_vk_present_live', test_vk_present_live, env: render_test_env, timeout: 60, is_parallel: false)

    test_vk_pixel_capture_live = executable(
        'wui_tk_test_vk_pixel_capture_live',
        files('render/vk_pixel_capture_live_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep, yasl_dep, thread_dep] + vulkan_headers,
        override_options: ['werror=true'],
    )
    test('wui_tk_vk_pixel_capture_live', test_vk_pixel_capture_live, env: render_test_env, timeout: 60)

    if has_cell_grid
        test_vk_loss_live = executable(
            'wui_tk_test_vk_loss_live',
            files('render/vk_loss_live_test.c'),
            c_args: test_assert_args,
            include_directories: src_inc,
            dependencies: [wui_tk_render_dep, wui_tk_host_yasl_dep, yasl_dep, thread_dep] + vulkan_headers,
            override_options: ['werror=true'],
        )
        test('wui_tk_vk_loss_live', test_vk_loss_live, env: render_test_env, timeout: 60)

        wayland_client_dep = dependency('wayland-client', required: false)
        if wayland_client_dep.found()
            test_vk_display_loss_live = executable(
                'wui_tk_test_vk_display_loss_live',
                files('render/vk_display_loss_live_test.c'),
                c_args: test_assert_args,
                dependencies: [
                    wui_tk_render_dep,
                    wui_tk_host_yasl_dep,
                    yasl_dep,
                    wayland_client_dep,
                    thread_dep,
                ] + vulkan_headers,
                override_options: ['werror=true'],
            )
            test(
                'wui_tk_vk_display_loss_live',
                test_vk_display_loss_live,
                env: render_test_env,
                timeout: 60,
            )
        endif
    endif
endif

if has_metal
    test_metal_external = executable(
        'wui_tk_test_metal_external',
        files('render/test_metal_external.m'),
        objc_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep],
        override_options: ['werror=true'],
    )
    # The runtime then reports objects autoreleased with no pool in place, which
    # the test's frame loop without a pool checks for.
    metal_external_env = render_test_env + {'OBJC_DEBUG_MISSING_POOLS': 'YES'}
    test('wui_tk_metal_external', test_metal_external, env: metal_external_env)
endif

if has_cpu_render and system != 'windows'
    test_render_kernels = executable(
        'wui_tk_test_render_kernels',
        files('render/kernels_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_render_kernels', test_render_kernels)
endif

if has_cell_grid
    test_render_gpu_build = executable(
        'wui_tk_test_render_gpu_build',
        files('render/gpu_build_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_render_gpu_build', test_render_gpu_build)

    if has_c_threads
        test_grid_api = executable(
            'wui_tk_test_grid_api',
            files('render/grid_api_test.c'),
            c_args: test_assert_args,
            include_directories: [src_inc, threads_compat_inc],
            dependencies: [wui_tk_font_dep],
            override_options: ['werror=true'],
        )
        test('wui_tk_grid_api', test_grid_api)
    endif

    test_render_plan_ink = executable(
        'wui_tk_test_render_plan_ink',
        files('render/plan_ink_test.c'),
        c_args: test_assert_args,
        dependencies: [wui_tk_render_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_render_plan_ink', test_render_plan_ink)
endif

if has_cell_grid and has_cpu_render
    if system != 'windows'
        test_render_pool = executable(
            'wui_tk_test_render_pool',
            files('render/pool_test.c'),
            c_args: test_assert_args,
            include_directories: src_inc,
            dependencies: [wui_tk_render_dep, thread_dep],
            override_options: ['werror=true'],
        )
        test('wui_tk_render_pool', test_render_pool, env: render_test_env)
    endif

    test_render_scene = executable(
        'wui_tk_test_render_scene',
        files('render/scene_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_render_scene', test_render_scene, env: render_test_env)

    test_render_powerline = executable(
        'wui_tk_test_render_powerline',
        files('render/powerline_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_render_powerline', test_render_powerline, env: render_test_env)

    test_render_grid_slot = executable(
        'wui_tk_test_render_grid_slot',
        files('render/grid_slot_test.c'),
        c_args: test_assert_args,
        include_directories: src_inc,
        dependencies: [wui_tk_render_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_render_grid_slot', test_render_grid_slot, env: render_test_env, timeout: 60)
endif

if has_sdl3 and has_c_threads
    test_ui = executable(
        'wui_tk_test_ui',
        files('ui/test_ui.c'),
        c_args: test_assert_args,
        include_directories: [src_inc, threads_compat_inc],
        dependencies: [wui_tk_ui_dep, wui_tk_render_dep, wui_tk_host_yasl_dep, wui_tk_host_sdl3_dep],
    )
    test('wui_tk_ui', test_ui)
endif

if has_sdl3
    test_host_sdl3_surface = executable(
        'wui_tk_test_host_sdl3_surface',
        files('host_sdl3/surface_dispatch_test.c'),
        c_args: test_assert_args,
        dependencies: [wui_tk_host_sdl3_dep, m_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_host_sdl3_surface', test_host_sdl3_surface)
endif

ui_unit_tests = [
    ['wui_tk_ui_css_parser', 'ui/css/parser_test.c'],
    ['wui_tk_ui_css_selector', 'ui/css/selector_test.c'],
    ['wui_tk_ui_css_lookup', 'ui/css/lookup_test.c'],
    ['wui_tk_ui_anchor', 'ui/anchor_test.c'],
    ['wui_tk_ui_drag_event', 'ui/drag_event_test.c'],
    ['wui_tk_ui_text_select', 'ui/text_select_test.c'],
    ['wui_tk_ui_text_font', 'ui/text_font_test.c'],
    ['wui_tk_ui_text_font_alloc', 'ui/text_font_alloc_test.c'],
    ['wui_tk_ui_widget', 'ui/widget_test.c'],
    ['wui_tk_ui_custom', 'ui/custom_test.c'],
    ['wui_tk_ui_box', 'ui/box_test.c'],
    ['wui_tk_ui_stack', 'ui/stack_test.c'],
    ['wui_tk_ui_focus', 'ui/focus_test.c'],
    ['wui_tk_ui_dispatch', 'ui/dispatch_test.c'],
    ['wui_tk_ui_surface', 'ui/surface_test.c'],
    ['wui_tk_ui_style_context', 'ui/style_context_test.c'],
    ['wui_tk_ui_paint', 'ui/paint_test.c'],
    ['wui_tk_ui_overflow', 'ui/overflow_test.c'],
    ['wui_tk_ui_overflow_layout', 'ui/overflow_layout_test.c'],
    ['wui_tk_ui_transition', 'ui/transition_test.c'],
    ['wui_tk_ui_hover_damage', 'ui/hover_damage_test.c'],
    ['wui_tk_ui_typed_widgets', 'ui/typed_widgets_test.c'],
    ['wui_tk_ui_core_contract', 'ui/core_contract_test.c'],
    ['wui_tk_ui_model_contract', 'ui/model_contract_test.c'],
    ['wui_tk_ui_acceptance', 'ui/acceptance_test.c'],
    ['wui_tk_ui_accessibility', 'ui/accessibility_test.c'],
    ['wui_tk_ui_debug', 'ui/debug_test.c'],
    ['wui_tk_ui_widgets_controls', 'ui/widgets/controls_test.c'],
    ['wui_tk_ui_widgets_dropdown', 'ui/widgets/dropdown_test.c'],
    ['wui_tk_ui_widgets_input', 'ui/widgets/input_test.c'],
    ['wui_tk_ui_widgets_label', 'ui/widgets/label_test.c'],
    ['wui_tk_ui_widgets_list', 'ui/widgets/list_test.c'],
    ['wui_tk_ui_widgets_menu', 'ui/widgets/menu_test.c'],
    ['wui_tk_ui_widgets_palette', 'ui/widgets/palette_test.c'],
    ['wui_tk_ui_widgets_scrollview', 'ui/widgets/scrollview_test.c'],
    ['wui_tk_ui_widgets_toggle', 'ui/widgets/toggle_test.c'],
    ['wui_tk_ui_tooltip', 'ui/tooltip_test.c'],
]
if system != 'windows'
    ui_unit_tests += [
        ['wui_tk_ui_part_handle', 'ui/part_handle_test.c'],
        ['wui_tk_ui_look_catalog', 'ui/look_catalog_test.c'],
        ['wui_tk_ui_view_oom', 'ui/view_oom_test.c'],
        ['wui_tk_ui_overflow_alloc', 'ui/overflow_alloc_test.c'],
        ['wui_tk_ui_widgets_input_oom', 'ui/widgets/input_oom_test.c'],
        ['wui_tk_ui_tooltip_alloc', 'ui/tooltip_alloc_test.c'],
    ]
endif

foreach t : ui_unit_tests
    exe = executable(
        t[0],
        files(t[1]),
        # The allocator interposer must not fold its malloc and memset calls into itself.
        c_args: test_assert_args + (t[0] in ['wui_tk_ui_view_oom', 'wui_tk_ui_overflow_alloc',
                                             'wui_tk_ui_tooltip_alloc']
            ? ['-fno-builtin-malloc'] : []),
        dependencies: [wui_tk_ui_dep, m_dep, dl_dep],
        override_options: ['werror=true'],
    )
    test(t[0], exe)
endforeach

if has_cpu_render
    test_ui_css_clipping = executable(
        'wui_tk_ui_css_clipping',
        files('ui/css/clipping_test.c'),
        c_args: test_assert_args,
        dependencies: [wui_tk_ui_dep, wui_tk_render_dep, m_dep],
        override_options: ['werror=true'],
    )
    test('wui_tk_ui_css_clipping', test_ui_css_clipping)
endif

test_public_c = executable(
    'wui_tk_test_public_c',
    files('ffi/test_public_c.c'),
    c_args: test_assert_args,
    override_options: ['c_std=c11', 'werror=true'],
    dependencies: [wui_tk_dep],
)
test('wui_tk_ffi_public_c', test_public_c)

if add_languages('cpp', native: false, required: false)
    test_cxx_args = test_assert_args
    if is_msvc_syntax
        test_cxx_args += ['/utf-8', '/wd4324', '-D_CRT_SECURE_NO_WARNINGS', '-D_CRT_NONSTDC_NO_WARNINGS']
    endif
    test_cxx = executable(
        'wui_tk_test_cxx',
        files('ffi/test_cxx.cpp'),
        cpp_args: test_cxx_args,
        override_options: ['cpp_std=c++20', 'werror=true'],
        dependencies: [wui_tk_dep],
    )
    test('wui_tk_ffi_cxx', test_cxx)
endif
