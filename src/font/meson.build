font_sources = files(
    'api.c',
    'atlas.c',
    'cell_draw.c',
    'cell_font.c',
    'cell_resolver.c',
    'damage.c',
    'fc_dl.c',
    'font.c',
    'glyph/cache.c',
    'glyph/glyph_mem.c',
    'glyph/intern.c',
    'glyph/layout.c',
    'glyph/run.c',
    'glyph/tile.c',
    'grid_cache.c',
    'hinting.c',
    'text_api.c',
)

if system != 'windows'
    font_sources += files('file/posix.c')
endif

if font_backend == 'coretext'
    font_sources += files('backend_coretext.m', 'backends/coretext.m', 'backends/coretext/fit.c')
else
    font_sources += files(
        'backend_ft.c',
        'backends/freetype/blit.c',
        'backends/freetype/face.c',
        'backends/freetype/fallback.c',
        'backends/freetype/freetype.c',
        'backends/freetype/raster.c',
        'backends/freetype/shape.c',
    )
endif

wui_tk_font_lib = static_library(
    'wui_tk_font',
    font_sources,
    include_directories: src_inc,
    dependencies: [wui_tk_scene_dep, wui_tk_base_dep] + font_deps,
    override_options: wui_tk_lib_override_options,
    pic: true,
)

wui_tk_font_dep = declare_dependency(
    link_with: wui_tk_font_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: [wui_tk_scene_dep, wui_tk_base_dep] + font_deps,
)
