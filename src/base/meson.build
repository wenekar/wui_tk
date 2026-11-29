base_sources = files(
    'arena.c',
    'color.c',
    'damage.c',
    'handle.c',
    'hash.c',
    'png.c',
    'str.c',
    'time.c',
    'unicode/scan.c',
    'unicode/uax29.c',
    'version.c',
)

wui_tk_base_lib = static_library(
    'wui_tk_base',
    base_sources,
    include_directories: src_inc,
    dependencies: [m_dep],
    override_options: ['werror=true'],
    pic: true,
)

wui_tk_base_dep = declare_dependency(
    link_with: wui_tk_base_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
    dependencies: [m_dep],
)
