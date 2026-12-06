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
    'present.c',
    'present_policy.c',
    'present_timing.c',
    'swapchain.c',
)

if has_cell_grid
    vulkan_grid_shaders = custom_target(
        'vulkan-grid-shaders-spv',
        input: files(
            '../../vulkan_shaders/grid_uber.vert',
            '../../vulkan_shaders/grid_uber.frag',
        ),
        output: 'vulkan_grid_shaders_spv.h',
        command: [
            python,
            files('../../../../tools/embed_spirv.py'),
            '--dual-src',
            '--fast-premul',
            glslc,
            '@OUTPUT@',
            '@PRIVATE_DIR@',
            '@INPUT@',
        ],
    )
    render_sources += [vulkan_grid_shaders] + files('grid_frame.c')
endif
