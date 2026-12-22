ui_generated_headers = [
    custom_target(
        'wui-tk-core-css',
        input: files('../../assets/ui/core.css'),
        output: 'wui_tk_core_css.h',
        command: [
            python,
            files('../../tools/embed_css.py'),
            'kWuiTkCoreCss',
            '@INPUT@',
            '@OUTPUT@',
        ],
    ),
    custom_target(
        'wui-tk-svg-icons',
        input: files(
            '../../assets/ui/icons/check.svg',
            '../../assets/ui/icons/chevron-down.svg',
            '../../assets/ui/icons/chevron-right.svg',
            '../../assets/ui/icons/close.svg',
            '../../assets/ui/icons/plus.svg',
        ),
        output: 'wui_tk_svg_icons.h',
        command: [
            python,
            files('../../tools/embed_svg.py'),
            '@OUTPUT@',
            '@INPUT@',
        ],
    ),
]

ui_sources = files(
    'accessibility.c',
    'anchor.c',
    'audit.c',
    'box.c',
    'chrome.c',
    'css.c',
    'debug.c',
    'describe.c',
    'layout.c',
    'look.c',
    'paint.c',
    'script.c',
    'scroll.c',
    'style_context.c',
    'surface.c',
    'svg_icon.c',
    'text.c',
    'text_select.c',
    'tooltip.c',
    'widget.c',
    'widgets/button.c',
    'widgets/dropdown.c',
    'widgets/icon.c',
    'widgets/input.c',
    'widgets/label.c',
    'widgets/list.c',
    'widgets/menu.c',
    'widgets/palette.c',
    'widgets/progress.c',
    'widgets/scrollview.c',
    'widgets/slider.c',
    'widgets/spinner.c',
    'widgets/tab_preview.c',
    'widgets/toggle.c',
    'widgets/tabbar/geometry.c',
    'widgets/tabbar/scene.c',
    'widgets/tabbar/style.c',
    'widgets/tabbar/tabbar.c',
) + ui_generated_headers

ui_deps = [m_dep]

wui_tk_ui_lib = static_library(
    'wui_tk_ui',
    ui_sources,
    include_directories: [src_inc, include_directories('.')],
    dependencies: [wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + ui_deps,
    override_options: wui_tk_lib_override_options,
    pic: true,
)

wui_tk_ui_dep = declare_dependency(
    link_with: wui_tk_ui_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: [wui_tk_font_dep, wui_tk_scene_dep, wui_tk_base_dep] + ui_deps,
)
