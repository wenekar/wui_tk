if has_yasl or has_sdl3
    executable(
        'wui_tk_example_counter',
        files('counter.c'),
        dependencies: wui_tk_app_dep,
        override_options: ['werror=true'],
    )
    executable(
        'wui_tk_example_widgets',
        files('widgets_demo.c'),
        dependencies: wui_tk_app_dep,
        override_options: ['werror=true'],
    )
endif
