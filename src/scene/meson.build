scene_sources = files(
    'anim.c',
    'damage_tracker.c',
    'palette.c',
    'scene.c',
    'shadow.c',
)

scene_c_args = cc.get_supported_arguments('-ffp-contract=off')

wui_tk_scene_lib = static_library(
    'wui_tk_scene',
    scene_sources,
    include_directories: src_inc,
    c_args: scene_c_args,
    dependencies: [wui_tk_base_dep, m_dep],
    override_options: wui_tk_lib_override_options,
    pic: true,
)

wui_tk_scene_dep = declare_dependency(
    link_with: wui_tk_scene_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: [wui_tk_base_dep, m_dep],
)
