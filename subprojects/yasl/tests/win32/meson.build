test('lifecycle', executable('yasl-lifecycle-test', '../test_lifecycle.c', dependencies: yasl_dep))
test('public-api', executable('yasl-public-api-test', '../common/test_public_api.c', dependencies: yasl_dep))
foreach unit : ['timing', 'frame_request', 'utf8', 'selection', 'events', 'gl_options', 'cpu_damage', 'monitors']
    exe = executable('yasl-' + unit + '-test', '../common/test_' + unit + '.c',
        include_directories: inc, dependencies: yasl_dep)
    test(unit, exe)
endforeach

test('loop', executable('yasl-loop-test', 'test_loop.c', dependencies: yasl_dep))
if get_option('integration_tests')
    test('win32-tracking', executable('yasl-tracking-test', 'test_tracking.c', dependencies: yasl_dep),
         is_parallel: false)
    test('win32-window', executable('yasl-window-test', 'test_window.c', dependencies: yasl_dep),
         is_parallel: false)
endif
