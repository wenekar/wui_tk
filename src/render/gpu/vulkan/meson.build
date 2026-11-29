vulkan_shaders = custom_target(
    'vulkan-shaders-spv',
    input: files(
        '../../vulkan_shaders/ui_scene.vert',
        '../../vulkan_shaders/ui_scene.frag',
    ),
    output: 'vulkan_shaders_spv.h',
    command: [
        python,
        files('../../../../tools/embed_spirv.py'),
        '--dual-src',
        glslc,
        '@OUTPUT@',
        '@PRIVATE_DIR@',
        '@INPUT@',
    ],
)

render_sources += [vulkan_shaders] + files(
    'device.c',
    'frame.c',
    'swapchain.c',
)
