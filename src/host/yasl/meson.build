host_yasl_deps = []
if has_yasl
    host_yasl_deps = [yasl_dep]
endif

wui_tk_host_yasl_lib = static_library(
    'wui_tk_host_yasl',
    files('host_yasl.c'),
    include_directories: src_inc,
    dependencies: [wui_tk_ui_dep, wui_tk_render_dep, wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + host_yasl_deps,
    override_options: ['werror=true'],
    pic: true,
)

wui_tk_host_yasl_dep = declare_dependency(
    link_with: wui_tk_host_yasl_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: [wui_tk_ui_dep, wui_tk_render_dep, wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + host_yasl_deps,
)
