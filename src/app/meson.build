app_sources = files('app.c')
app_deps = [wui_tk_host_common_dep, wui_tk_ui_dep, wui_tk_render_dep]
app_defines = []

if has_yasl
    app_sources += files('../host/yasl/app_window.c')
    app_deps += wui_tk_host_yasl_dep
    app_defines += '-DWUI_TK_APP_HAS_YASL=1'
endif
if has_sdl3
    app_sources += files('../host/sdl3/app_window.c')
    app_deps += wui_tk_host_sdl3_dep
    app_defines += '-DWUI_TK_APP_HAS_SDL3=1'
endif
if system == 'darwin'
    app_sources += files('../host/metal_present.m')
    app_deps += dependency('appleframeworks', modules: ['Metal', 'QuartzCore', 'CoreGraphics', 'Foundation'])
endif

wui_tk_app_lib = static_library(
    'wui_tk_app',
    app_sources,
    include_directories: src_inc,
    dependencies: app_deps,
    c_args: app_defines,
    override_options: wui_tk_lib_override_options,
    pic: true,
)

wui_tk_app_dep = declare_dependency(
    link_with: wui_tk_app_lib,
    include_directories: pub_inc,
    dependencies: app_deps,
)
meson.override_dependency('wui_tk-app', wui_tk_app_dep)
