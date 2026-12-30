project(
    'wui_tk',
    'c',
    version: files('VERSION'),
    license: 'MIT',
    license_files: 'LICENSE',
    meson_version: '>=1.6.0',
    default_options: [
        'c_std=c17',
        'warning_level=3',
    ],
)

cc = meson.get_compiler('c')
python = find_program('python3', native: true, version: '>=3.10')
system = host_machine.system()
wui_tk_license = files('LICENSE')
prefer_static = get_option('prefer_static')

project_languages = ['c']
if system == 'darwin'
    add_languages('objc', native: false)
    project_languages += ['objc']
    add_project_arguments('-fblocks', language: 'objc')
    # Sources that define _POSIX_C_SOURCE would otherwise lose every Darwin
    # extension, such as ESHUTDOWN and struct stat's st_mtimespec.
    add_project_arguments('-D_DARWIN_C_SOURCE', language: project_languages)
endif
is_msvc_syntax = cc.get_argument_syntax() == 'msvc'
wui_tk_lib_override_options = meson.is_subproject() ? ['unity=off'] : ['unity=off', 'werror=true']

if is_msvc_syntax
    msvc_args = ['/utf-8', '/wd4324', '-D_CRT_SECURE_NO_WARNINGS', '-D_CRT_NONSTDC_NO_WARNINGS']
    if cc.get_id() == 'msvc'
        # MSVC requires opt-in for C11 atomics and warns about intentional cache-line padding.
        add_project_arguments(['/experimental:c11atomics'] + msvc_args, language: 'c')
    else
        add_project_arguments(msvc_args, language: 'c')
    endif
endif

strict_c_args = cc.get_supported_arguments(
    '-Werror=implicit-function-declaration',
    '-Werror=incompatible-pointer-types',
    '-Werror=return-type',
)
add_project_arguments(strict_c_args, language: project_languages)

section_c_args = cc.get_supported_arguments(
    '-ffunction-sections',
    '-fdata-sections',
)
add_project_arguments(section_c_args, language: project_languages)

if system == 'darwin'
    section_link_args = cc.get_supported_link_arguments('-Wl,-dead_strip')
elif not is_msvc_syntax
    section_link_args = cc.get_supported_link_arguments('-Wl,--gc-sections')
else
    section_link_args = []
endif
add_project_link_arguments(section_link_args, language: project_languages)

if system == 'darwin'
    # accesskit-c links -lobjc and -lc++, and an executable that reaches it
    # through both the UI and a host library gets them twice on its link
    # line. Apple's linker ignores the repeat but prints a warning.
    add_project_link_arguments(
        cc.get_supported_link_arguments('-Wl,-no_warn_duplicate_libraries'),
        language: project_languages,
    )
endif

m_dep = cc.find_library('m', required: false)
dl_dep = cc.find_library('dl', required: system == 'linux')
thread_dep = dependency('threads')

# Resolve font backend
font_backend = get_option('font_backend')
if font_backend == 'auto'
    if system == 'darwin'
        font_backend = 'coretext'
    elif system == 'windows'
        font_backend = 'directwrite'
    else
        font_backend = 'freetype'
    endif
endif

if font_backend == 'coretext' and system != 'darwin'
    error('CoreText font backend requires macOS')
endif
if font_backend == 'directwrite' and system != 'windows'
    error('DirectWrite font backend requires Windows')
endif

harfbuzz_dep = dependency('harfbuzz', version: '>=7.0.0', static: prefer_static)
font_deps = [thread_dep, m_dep]
font_defines = []
if font_backend == 'coretext'
    font_defines += ['-DWUI_TK_USE_CORETEXT=1']
    font_deps += [
        harfbuzz_dep,
        dependency('appleframeworks', modules: ['CoreText', 'CoreGraphics', 'CoreFoundation', 'Foundation']),
    ]
elif font_backend == 'directwrite'
    font_defines += ['-DWUI_TK_USE_DIRECTWRITE=1']
    font_deps += [
        dependency('freetype2', 'Freetype', static: prefer_static),
        harfbuzz_dep,
        cc.find_library('user32'),
    ]
else
    font_deps += [
        dependency('freetype2', 'Freetype', static: prefer_static),
        harfbuzz_dep,
        dl_dep,
    ]
    if system == 'windows'
        font_deps += [cc.find_library('user32')]
    endif
endif

# Resolve renderer selection and dependencies
enabled_renderers = get_option('enabled_renderers')
renderer_names = ','.join(enabled_renderers)
if enabled_renderers.length() == 0
    error('enabled_renderers must list at least one renderer: auto, cpu, metal, or vulkan')
endif
if enabled_renderers.contains('auto') and enabled_renderers.length() > 1
    error('enabled_renderers cannot combine auto with other renderers: ' + renderer_names)
endif
use_auto_renderers = enabled_renderers.contains('auto')
if not use_auto_renderers
    if enabled_renderers.contains('metal') and enabled_renderers.contains('vulkan')
        error('enabled_renderers requests more than one GPU renderer (metal and vulkan); select one')
    endif
    if enabled_renderers.contains('metal') and system != 'darwin'
        error('enabled_renderers=metal is only supported on macOS (host: ' + system + ')')
    endif
    if enabled_renderers.contains('vulkan') and system == 'darwin'
        error('enabled_renderers=vulkan is not supported on macOS; use metal or cpu')
    endif
endif

has_cpu_render = true
has_metal = use_auto_renderers ? system == 'darwin' : enabled_renderers.contains('metal')
want_vulkan = use_auto_renderers ? system != 'darwin' : enabled_renderers.contains('vulkan')
vulkan_required = not use_auto_renderers
has_vulkan = false
vulkan_headers = []

if want_vulkan
    # VK_EXT_multisampled_render_to_swapchain first appears in the headers of this version.
    vulkan_headers_version = '>=1.4.353'
    vulkan_dep = dependency('VulkanHeaders', version: vulkan_headers_version, method: 'cmake', modules: 'Vulkan::Headers', required: false)
    if not vulkan_dep.found()
        vulkan_dep = dependency('vulkan', version: vulkan_headers_version, required: vulkan_required)
    endif
    vulkan_sdk = run_command(python, '-c', 'import os; print(os.getenv("VULKAN_SDK", ""))', check: true).stdout().strip()
    glslc_dirs = vulkan_sdk == '' ? [] : [vulkan_sdk / 'bin', vulkan_sdk / 'Bin']
    glslc = find_program('glslc', native: true, dirs: glslc_dirs, required: vulkan_required)
    if vulkan_dep.found() and glslc.found()
        has_vulkan = true
        vulkan_headers += [vulkan_dep.partial_dependency(compile_args: true, includes: true)]
    endif
endif

grid_opt = get_option('cell_grid')
has_cell_grid = not grid_opt.disabled()

json_opt = get_option('json')
has_json = not json_opt.disabled()

sdl3_opt = get_option('host_sdl3')
sdl3_dep = dependency(
    'sdl3',
    'SDL3',
    static: prefer_static,
    fallback: ['sdl3', 'sdl3_dep'],
    default_options: ['default_library=static', 'warning_level=0', 'werror=false'],
    required: sdl3_opt,
)
has_sdl3 = sdl3_dep.found()

yasl_opt = get_option('host_yasl')
has_yasl = false
yasl_dep = disabler()
if yasl_opt.allowed() and (system in ['linux', 'darwin'] or (system == 'windows' and yasl_opt.enabled()))
    yasl_dep = dependency(
        'yasl',
        fallback: ['yasl', 'yasl_dep'],
        default_options: ['default_library=static', 'install=false', 'tests=false', 'examples=false'],
        required: yasl_opt,
    )
    has_yasl = yasl_dep.found()
elif yasl_opt.enabled()
    error('YASL host adapter is supported on Linux, macOS, and Windows')
endif

a11y_opt = get_option('accessibility')
has_accessibility = false
accesskit_dlopen = false
accesskit_dep = disabler()
accesskit_headers_dep = disabler()
accesskit_shared_targets = []
accesskit_defines = []
if a11y_opt.enabled() and not has_yasl
    error('AccessKit accessibility integration requires host_yasl')
elif a11y_opt.allowed() and has_yasl
    if system == 'linux' and not get_option('accessibility_static')
        accesskit_dep = dependency(
            'accesskit-c-0.23',
            version: ['>=0.23.2', '<0.24.0'],
            fallback: ['accesskit-c', 'accesskit_c_dep'],
            default_options: ['default_library=shared'],
            required: a11y_opt,
        )
        has_accessibility = accesskit_dep.found()
        if has_accessibility
            accesskit_dlopen = true
            if accesskit_dep.type_name() == 'internal'
                accesskit_sub = subproject('accesskit-c', required: false)
                if accesskit_sub.found()
                    accesskit_shared_targets += accesskit_sub.get_variable('accesskit_c_shared_lib', [])
                endif
                # A parent can configure the AccessKit subproject for static linkage.
                accesskit_dlopen = accesskit_shared_targets.length() > 0
            endif
        endif
        if accesskit_dlopen
            accesskit_headers_dep = accesskit_dep.partial_dependency(
                compile_args: true,
                includes: true,
            )
            accesskit_defines += [
                '-DWUI_TK_ACCESSKIT_DLOPEN=1',
                '-DWUI_TK_ACCESSKIT_SONAME="libaccesskit-c-0.23.so.0"',
            ]
            if accesskit_shared_targets.length() > 0
                accesskit_defines += [
                    '-DWUI_TK_ACCESSKIT_BUILD_PATH="' + accesskit_shared_targets[0].full_path() + '"',
                ]
            endif
        endif
    else
        accesskit_dep = dependency(
            'accesskit-c-0.23',
            version: ['>=0.23.2', '<0.24.0'],
            static: true,
            fallback: ['accesskit-c', 'accesskit_c_dep'],
            default_options: ['default_library=static'],
            required: a11y_opt,
        )
        has_accessibility = accesskit_dep.found()
    endif
endif

public_defines = []
private_defines = []
if has_metal
    public_defines += ['-DWUI_TK_ENABLE_METAL=1']
endif
if has_vulkan
    public_defines += ['-DWUI_TK_ENABLE_VULKAN=1']
endif
if has_cpu_render
    public_defines += ['-DWUI_TK_ENABLE_CPU_RENDER=1']
endif
if has_cell_grid
    public_defines += ['-DWUI_TK_ENABLE_CELL_GRID=1']
endif
if has_json
    public_defines += ['-DWUI_TK_ENABLE_JSON=1']
endif
if has_yasl
    public_defines += ['-DWUI_TK_ENABLE_YASL=1']
endif
if has_sdl3
    public_defines += ['-DWUI_TK_ENABLE_SDL3=1']
endif
if has_accessibility
    private_defines += ['-DWUI_TK_ENABLE_ACCESSIBILITY=1']
endif

add_project_arguments(public_defines + private_defines + font_defines, language: project_languages)

pub_inc = include_directories('include')
src_inc = include_directories('include', 'src')

subdir('include/wui_tk')
subdir('src')

all_objects = [
    wui_tk_base_lib.extract_all_objects(recursive: true),
    wui_tk_scene_lib.extract_all_objects(recursive: true),
    wui_tk_font_lib.extract_all_objects(recursive: true),
    wui_tk_render_lib.extract_all_objects(recursive: true),
    wui_tk_ui_lib.extract_all_objects(recursive: true),
    wui_tk_host_common_lib.extract_all_objects(recursive: true),
    wui_tk_host_yasl_lib.extract_all_objects(recursive: true),
]
wui_tk_link_deps = [
    m_dep,
    dl_dep,
    thread_dep,
] + base_deps + font_deps + render_deps + ui_deps + host_yasl_deps

if has_sdl3
    all_objects += [wui_tk_host_sdl3_lib.extract_all_objects(recursive: true)]
    wui_tk_link_deps += host_sdl3_deps
endif

wui_tk_lib = static_library(
    'wui_tk',
    objects: all_objects,
    dependencies: wui_tk_link_deps,
    pic: true,
)

wui_tk_dep = declare_dependency(
    link_with: wui_tk_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: wui_tk_link_deps,
)
meson.override_dependency('wui_tk', wui_tk_dep)
meson.override_dependency('wui_tk-base', wui_tk_base_dep)
meson.override_dependency('wui_tk-scene', wui_tk_scene_dep)
meson.override_dependency('wui_tk-font', wui_tk_font_dep)
meson.override_dependency('wui_tk-render', wui_tk_render_dep)
meson.override_dependency('wui_tk-ui', wui_tk_ui_dep)
meson.override_dependency('wui_tk-host-common', wui_tk_host_common_dep)
meson.override_dependency('wui_tk-host-yasl', wui_tk_host_yasl_dep)
if has_sdl3
    meson.override_dependency('wui_tk-host-sdl3', wui_tk_host_sdl3_dep)
endif

if not meson.is_subproject()
    sanitizer_common = 'halt_on_error=1:abort_on_error=1:print_summary=1'
    asan_options = sanitizer_common + ':detect_stack_use_after_return=1:strict_string_checks=1:check_initialization_order=1:strict_init_order=1:detect_invalid_pointer_pairs=2'
    if system == 'linux'
        asan_options += ':detect_leaks=1'
    endif
    add_test_setup(
        'asan',
        env: {
            'ASAN_OPTIONS': asan_options,
            'UBSAN_OPTIONS': sanitizer_common + ':print_stacktrace=1',
            'LSAN_OPTIONS': 'report_objects=1',
        },
    )
    tsan_options = sanitizer_common + ':history_size=7:second_deadlock_stack=1'
    if system == 'linux'
        tsan_options += ':suppressions=' + meson.current_source_dir() / 'tests' / 'sanitizers' / 'tsan.supp'
    endif
    add_test_setup(
        'tsan',
        env: {
            'TSAN_OPTIONS': tsan_options,
        },
    )
endif

if get_option('tests')
    subdir('tests')
endif

if get_option('benchmarks')
    subdir('benchmarks')
endif

if get_option('examples')
    subdir('examples')
endif

if not meson.is_subproject()
    summary(
        {
            'Renderer option': renderer_names,
            'Font backend': font_backend,
            'CPU render': has_cpu_render,
            'Cell grid': has_cell_grid,
            'Vulkan': has_vulkan,
            'Metal': has_metal,
            'YASL host': has_yasl,
            'SDL3 host': has_sdl3,
            'Accessibility': has_accessibility,
        },
        section: 'Features',
        bool_yn: true,
    )
endif
