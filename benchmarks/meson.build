# The fallback coverage cache exists only in the FreeType backend. The
# benchmark calls its internal functions, so it needs the source includes.
if font_backend == 'freetype'
    font_fallback_bench = executable(
        'font-fallback-bench',
        files('font_fallback_bench.c'),
        include_directories: src_inc,
        dependencies: [wui_tk_font_dep],
    )
    benchmark('font-fallback-bench', font_fallback_bench, timeout: 300)
endif
