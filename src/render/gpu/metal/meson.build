# The header lands in this directory of the build tree, so render.m finds it
# at "render/gpu/metal/metal_shader_source.h" through the build's src
# include directory, as the CMake build arranges it.
metal_shaders = custom_target(
    'metal-shader-source',
    input: files('shaders.metal'),
    output: 'metal_shader_source.h',
    depend_files: files('../../../../tools/embed_metal.py', '../../../scene/spi/shape_math.h'),
    command: [
        python,
        files('../../../../tools/embed_metal.py'),
        '@INPUT@',
        '@OUTPUT@',
        meson.project_source_root() / 'src',
    ],
)

render_sources += [metal_shaders] + files('frame_log.m', 'render.m')
