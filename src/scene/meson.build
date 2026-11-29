scene_sources = files(
    'anim.c',
    'palette.c',
    'scene.c',
    'shadow.c',
)

wui_tk_scene_lib = static_library(
    'wui_tk_scene',
    scene_sources,
    include_directories: src_inc,
    dependencies: [wui_tk_base_dep, m_dep],
    override_options: ['werror=true'],
    pic: true,
)

wui_tk_scene_dep = declare_dependency(
    link_with: wui_tk_scene_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: [wui_tk_base_dep, m_dep],
)
