host_yasl_deps = [thread_dep]
if has_yasl
    host_yasl_deps += [yasl_dep, m_dep]
endif

host_yasl_sources = files(
    'watch.c',
    'worker.c',
)
if system == 'linux'
    host_yasl_sources += files('watch_inotify.c')
elif system == 'darwin'
    host_yasl_sources += files('watch_kqueue.c')
else
    host_yasl_sources += files('watch_stub.c')
endif

if has_yasl
    host_yasl_sources += files(
        'debug.c',
        'debug_cmd.c',
        'debug_server.c',
        'drop.c',
        'host.c',
        'host_yasl.c',
        'native_input.c',
        'present.c',
        'stats.c',
        'ui.c',
        'ui_accessibility.c',
        'ui_draw.c',
        'ui_input.c',
        'ui_menu.c',
        'ui_root.c',
        'ui_route.c',
        'window.c',
    )
    host_yasl_private_deps = []
    if system == 'darwin'
        host_yasl_sources += files('metal.m')
        host_yasl_deps += dependency(
            'appleframeworks',
            modules: ['AppKit', 'Metal', 'QuartzCore', 'CoreGraphics', 'Foundation'],
        )
    elif has_vulkan
        host_yasl_sources += files('vulkan.c')
        host_yasl_private_deps += vulkan_headers
    else
        host_yasl_sources += files('gpu_none.c')
    endif

    if has_accessibility
        host_yasl_sources += files('accessibility/accessibility.c')
        if accesskit_dlopen
            host_yasl_private_deps += [accesskit_headers_dep]
            host_yasl_deps += [dl_dep]
        else
            host_yasl_deps += [accesskit_dep]
        endif
    endif
else
    host_yasl_private_deps = []
endif

wui_tk_host_yasl_lib = static_library(
    'wui_tk_host_yasl',
    host_yasl_sources,
    c_args: accesskit_defines,
    include_directories: src_inc,
    dependencies: [wui_tk_host_common_dep, wui_tk_ui_dep, wui_tk_render_dep, wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + host_yasl_deps + host_yasl_private_deps,
    override_options: wui_tk_lib_override_options,
    pic: true,
)

wui_tk_host_yasl_dep = declare_dependency(
    link_with: wui_tk_host_yasl_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: [wui_tk_host_common_dep, wui_tk_ui_dep, wui_tk_render_dep, wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + host_yasl_deps,
)
