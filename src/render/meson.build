render_sources = files(
    'frame_wait.c',
    'render.c',
    'ui_texture.c',
)
render_deps = [m_dep, thread_dep]

if has_cpu_render
    render_sources += files(
        'cpu/isa.c',
        'cpu/kernels.c',
        'cpu/pair_lut.c',
        'cpu/scene_paint.c',
    )
endif

if has_cell_grid
    render_sources += files(
        'cpu/decor.c',
        'gpu/grid_build.c',
        'grid/draw.c',
        'grid/plan.c',
        'grid/scratch.c',
        'grid/surface.c',
        'grid/walk.c',
    )
    if has_cpu_render
        render_sources += files(
            'cpu/cell_cache.c',
            'cpu/pool.c',
            'cpu/raster.c',
        )
    endif
endif

render_private_deps = []
if has_metal
    subdir('gpu/metal')
    render_deps += [
        dependency('appleframeworks', modules: ['Metal', 'QuartzCore', 'Foundation', 'CoreGraphics']),
    ]
elif has_vulkan
    subdir('gpu/vulkan')
    render_private_deps += vulkan_headers
    render_deps += [dl_dep]
else
    render_sources += files('gpu/none.c')
endif

wui_tk_render_lib = static_library(
    'wui_tk_render',
    render_sources,
    include_directories: src_inc,
    dependencies: [wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + render_deps + render_private_deps,
    c_args: cc.get_supported_arguments('-ffp-contract=off'),
    override_options: wui_tk_lib_override_options,
    pic: true,
)

wui_tk_render_dep = declare_dependency(
    link_with: wui_tk_render_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: [wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + render_deps,
)
