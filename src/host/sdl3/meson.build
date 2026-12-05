host_sdl3_deps = []
if has_sdl3
    host_sdl3_deps = [sdl3_dep]
    wui_tk_host_sdl3_lib = static_library(
        'wui_tk_host_sdl3',
        files('host_sdl3.c', 'wayland_resize.c'),
        include_directories: src_inc,
        dependencies: [wui_tk_host_common_dep, wui_tk_ui_dep, wui_tk_render_dep, wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + host_sdl3_deps + vulkan_headers,
        override_options: wui_tk_lib_override_options,
        pic: true,
    )
    wui_tk_host_sdl3_dep = declare_dependency(
        link_with: wui_tk_host_sdl3_lib,
        include_directories: pub_inc,
        compile_args: public_defines,
        dependencies: [wui_tk_host_common_dep, wui_tk_ui_dep, wui_tk_render_dep, wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + host_sdl3_deps,
    )
else
    wui_tk_host_sdl3_dep = disabler()
endif
