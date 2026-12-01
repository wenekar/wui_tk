version_parts = meson.project_version().split('.')
if version_parts.length() != 3
    error('VERSION must contain three dot-separated numbers (MAJOR.MINOR.PATCH), got: ' + meson.project_version())
endif

version_conf = configuration_data()
version_conf.set('WUI_TK_VERSION_MAJOR', version_parts[0])
version_conf.set('WUI_TK_VERSION_MINOR', version_parts[1])
version_conf.set('WUI_TK_VERSION_PATCH', version_parts[2])
version_conf.set('WUI_TK_VERSION_STRING', meson.project_version())

configure_file(
    input: 'version.h.in',
    output: 'version.h',
    configuration: version_conf,
)
