ui_sources = files(
    'audit.c',
    'chrome.c',
    'css.c',
    'describe.c',
    'imm_context.c',
    'imm_slice.c',
    'imm_widgets.c',
    'layout.c',
    'look.c',
    'paint_controls.c',
    'script.c',
    'style_context.c',
    'surface.c',
    'widget.c',
)

ui_deps = [m_dep]
if has_json
    ui_deps += [yyjson_dep]
endif
if has_accessibility
    ui_deps += [accesskit_dep]
endif

wui_tk_ui_lib = static_library(
    'wui_tk_ui',
    ui_sources,
    include_directories: src_inc,
    dependencies: [wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + ui_deps,
    override_options: ['werror=true'],
    pic: true,
)

wui_tk_ui_dep = declare_dependency(
    link_with: wui_tk_ui_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: [wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + ui_deps,
)
