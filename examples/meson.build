if has_yasl
    yasl_imm_demo_deps = [wui_tk_dep, yasl_dep]
    if has_vulkan
        yasl_imm_demo_deps += vulkan_headers
    endif
    executable(
        'wui_tk_example_yasl_imm',
        files('yasl_imm_demo.c'),
        dependencies: yasl_imm_demo_deps,
        override_options: ['werror=true'],
    )
endif
