font_sources = files(
    'atlas.c',
    'font.c',
    'grid_cache.c',
)

if font_backend == 'coretext'
    font_sources += files('backend_coretext.m')
elif font_backend == 'directwrite'
    font_sources += files('backend_dwrite.c')
else
    font_sources += files('backend_ft.c')
endif

wui_tk_font_lib = static_library(
    'wui_tk_font',
    font_sources,
    include_directories: src_inc,
    dependencies: [wui_tk_scene_dep, wui_tk_base_dep] + font_deps,
    override_options: ['werror=true'],
    pic: true,
)

wui_tk_font_dep = declare_dependency(
    link_with: wui_tk_font_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: [wui_tk_scene_dep, wui_tk_base_dep] + font_deps,
)
