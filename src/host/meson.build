wui_tk_host_common_lib = static_library(
    'wui_tk_host_common',
    files('pacer.c'),
    include_directories: src_inc,
    override_options: wui_tk_lib_override_options,
    pic: true,
)

wui_tk_host_common_dep = declare_dependency(
    link_with: wui_tk_host_common_lib,
    include_directories: pub_inc,
    compile_args: public_defines,
)
