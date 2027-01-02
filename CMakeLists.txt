cmake_minimum_required(VERSION 3.22)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" WUI_TK_VERSION_LINES LIMIT_COUNT 1)
list(LENGTH WUI_TK_VERSION_LINES WUI_TK_VERSION_LINE_COUNT)
if(NOT WUI_TK_VERSION_LINE_COUNT EQUAL 1)
    message(FATAL_ERROR "VERSION must contain a single semantic version line (MAJOR.MINOR.PATCH)")
endif()
list(GET WUI_TK_VERSION_LINES 0 WUI_TK_VERSION_STRING)
string(STRIP "${WUI_TK_VERSION_STRING}" WUI_TK_VERSION_STRING)
if(NOT WUI_TK_VERSION_STRING MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "VERSION must have the form MAJOR.MINOR.PATCH, got '${WUI_TK_VERSION_STRING}'")
endif()

project(wui_tk VERSION ${WUI_TK_VERSION_STRING} LANGUAGES C)

set(WUI_TK_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
set(WUI_TK_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
set(WUI_TK_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
set(WUI_TK_VERSION_STRING "${PROJECT_VERSION}")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/include/wui_tk/version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/include/wui_tk/version.h"
    @ONLY
)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# This project's sources are not unity-safe: sibling files define file-local
# helpers that share a name (wui_tk_ui), and sources such as
# src/base/platform/linux/platform.c set feature macros that land after a
# sibling in the same batch has included a libc header already. Build one file
# per translation unit, even when the host sets CMAKE_UNITY_BUILD.
set(CMAKE_UNITY_BUILD OFF)

include(CheckCCompilerFlag)
include(CheckLanguage)
include(CheckLibraryExists)
include(CMakeDependentOption)
include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

if(APPLE)
    enable_language(OBJC)
    add_compile_options($<$<COMPILE_LANGUAGE:OBJC>:-fblocks>)
    # Sources that define _POSIX_C_SOURCE would otherwise lose every Darwin
    # extension, such as ESHUTDOWN and struct stat's st_mtimespec.
    add_compile_definitions(_DARWIN_C_SOURCE)
    set(WUI_TK_DEFAULT_VULKAN OFF)
    set(WUI_TK_DEFAULT_FONT_BACKEND "coretext")
elseif(WIN32)
    set(WUI_TK_DEFAULT_VULKAN ON)
    set(WUI_TK_DEFAULT_FONT_BACKEND "directwrite")
else()
    set(WUI_TK_DEFAULT_VULKAN ON)
    set(WUI_TK_DEFAULT_FONT_BACKEND "freetype")
endif()

option(WUI_TK_ENABLE_VULKAN "Build the Vulkan 1.3 GPU rendering backend" ${WUI_TK_DEFAULT_VULKAN})
option(WUI_TK_ENABLE_CPU_RENDER "Build the SIMD CPU scene rasterizer" ON)
option(WUI_TK_ENABLE_CELL_GRID "Build the incremental cell-grid damage planner" ON)
option(WUI_TK_ENABLE_HOST_SDL3 "Build the SDL3 host adapter" ON)
option(WUI_TK_ENABLE_HOST_YASL "Build the YASL host adapter" OFF)
option(WUI_TK_ENABLE_JSON "Enable built-in JSON serialization support" ON)
option(WUI_TK_ENABLE_ACCESSIBILITY "Enable AccessKit accessibility integration" OFF)
option(WUI_TK_ACCESSIBILITY_STATIC "Link AccessKit statically on Linux instead of loading via dlopen" OFF)
option(WUI_TK_BUILD_TESTS "Build and register unit and FFI tests" OFF)
option(WUI_TK_BUILD_EXAMPLES "Build example desktop applications" OFF)
option(WUI_TK_INSTALL "Install headers, libraries, and CMake package files" ${PROJECT_IS_TOP_LEVEL})
option(WUI_TK_WERROR "Treat compiler warnings as errors" ${PROJECT_IS_TOP_LEVEL})
set(WUI_TK_FONT_BACKEND "auto" CACHE STRING "Font backend: auto, freetype, coretext, or directwrite")
set_property(CACHE WUI_TK_FONT_BACKEND PROPERTY STRINGS auto freetype coretext directwrite)

set(WUI_TK_VALID_FONT_BACKENDS auto freetype coretext directwrite)
if(NOT WUI_TK_FONT_BACKEND IN_LIST WUI_TK_VALID_FONT_BACKENDS)
    message(FATAL_ERROR "WUI_TK_FONT_BACKEND must be auto, freetype, coretext, or directwrite, got '${WUI_TK_FONT_BACKEND}'")
endif()
if(WUI_TK_FONT_BACKEND STREQUAL "auto")
    set(WUI_TK_FONT_BACKEND_RESOLVED "${WUI_TK_DEFAULT_FONT_BACKEND}")
else()
    set(WUI_TK_FONT_BACKEND_RESOLVED "${WUI_TK_FONT_BACKEND}")
endif()

find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

if(MSVC)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS)
    add_compile_options($<$<COMPILE_LANG_AND_ID:C,MSVC>:/experimental:c11atomics>)
else()
    check_c_compiler_flag("-ffunction-sections" WUI_TK_HAVE_FUNCTION_SECTIONS)
    check_c_compiler_flag("-fdata-sections" WUI_TK_HAVE_DATA_SECTIONS)
    if(WUI_TK_HAVE_FUNCTION_SECTIONS)
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX,OBJC>:-ffunction-sections>)
    endif()
    if(WUI_TK_HAVE_DATA_SECTIONS)
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX,OBJC>:-fdata-sections>)
    endif()
    include(CheckLinkerFlag)
    if(APPLE)
        check_linker_flag(C "-Wl,-dead_strip" WUI_TK_HAVE_DEAD_STRIP)
        if(WUI_TK_HAVE_DEAD_STRIP)
            add_link_options(-Wl,-dead_strip)
        endif()
        check_linker_flag(C "-Wl,-no_warn_duplicate_libraries" WUI_TK_HAVE_NO_WARN_DUP_LIBS)
        if(WUI_TK_HAVE_NO_WARN_DUP_LIBS)
            add_link_options(-Wl,-no_warn_duplicate_libraries)
        endif()
    else()
        check_linker_flag(C "-Wl,--gc-sections" WUI_TK_HAVE_GC_SECTIONS)
        if(WUI_TK_HAVE_GC_SECTIONS)
            add_link_options(-Wl,--gc-sections)
        endif()
    endif()
endif()

# Strict warning flags helper (build-local only).
function(wui_tk_apply_strict_flags target)
    if(MSVC)
        # Cache-line alignment deliberately pads several internal structures.
        target_compile_options(${target} PRIVATE /W4 /utf-8 /wd4324)
        if(WUI_TK_WERROR)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic
            $<$<COMPILE_LANGUAGE:C>:-Werror=implicit-function-declaration>
            -Werror=return-type
        )
        if(WUI_TK_WERROR)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# Public feature defines propagated to targets and consumers.
set(WUI_TK_PUBLIC_DEFINES "")
if(APPLE)
    list(APPEND WUI_TK_PUBLIC_DEFINES WUI_TK_ENABLE_METAL=1)
endif()
if(WUI_TK_ENABLE_VULKAN AND NOT APPLE)
    list(APPEND WUI_TK_PUBLIC_DEFINES WUI_TK_ENABLE_VULKAN=1)
endif()
if(WUI_TK_ENABLE_CPU_RENDER)
    list(APPEND WUI_TK_PUBLIC_DEFINES WUI_TK_ENABLE_CPU_RENDER=1)
endif()
if(WUI_TK_ENABLE_CELL_GRID)
    list(APPEND WUI_TK_PUBLIC_DEFINES WUI_TK_ENABLE_CELL_GRID=1)
endif()
if(WUI_TK_ENABLE_HOST_YASL)
    list(APPEND WUI_TK_PUBLIC_DEFINES WUI_TK_ENABLE_YASL=1)
endif()
if(WUI_TK_ENABLE_HOST_SDL3)
    list(APPEND WUI_TK_PUBLIC_DEFINES WUI_TK_ENABLE_SDL3=1)
endif()

set(WUI_TK_HAVE_JSON FALSE)
if(WUI_TK_ENABLE_JSON)
    set(WUI_TK_HAVE_JSON TRUE)
    list(APPEND WUI_TK_PUBLIC_DEFINES WUI_TK_ENABLE_JSON=1)
endif()

# Math library on Unix. Use a non-path library name so exported targets stay relocatable.
set(WUI_TK_MATH_LIB "")
if(UNIX)
    check_library_exists(m sin "" WUI_TK_HAVE_LIBM)
    if(WUI_TK_HAVE_LIBM)
        set(WUI_TK_MATH_LIB m)
    endif()
endif()

# Dynamic loader library on Linux.
set(WUI_TK_DL_LIB "")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(WUI_TK_DL_LIB "${CMAKE_DL_LIBS}")
endif()

# ---------------------------------------------------------------------------
# 1. base module
# ---------------------------------------------------------------------------
set(WUI_TK_BASE_SOURCES
    src/base/app_identity.c
    src/base/arena.c
    src/base/color.c
    src/base/config.c
    src/base/damage.c
    src/base/file.c
    src/base/file_dialog.c
    src/base/fs.c
    src/base/grow.c
    src/base/handle.c
    src/base/hash.c
    src/base/input/command.c
    src/base/input/config.c
    src/base/input/input.c
    src/base/input/keybind.c
    src/base/json.c
    src/base/options.c
    src/base/path.c
    src/base/png.c
    src/base/proc.c
    src/base/session/feedback.c
    src/base/session/save.c
    src/base/session/session.c
    src/base/signals.c
    src/base/srgb_tables.c
    src/base/str.c
    src/base/time.c
    src/base/unicode/scan.c
    src/base/unicode/uax29.c
    src/base/version.c
)
set(WUI_TK_BASE_DEPS Threads::Threads ${WUI_TK_MATH_LIB})
if(APPLE)
    list(APPEND WUI_TK_BASE_SOURCES
        src/base/platform/darwin/file_dialog.m
        src/base/platform/darwin/notify.m
        src/base/platform/darwin/platform.c
    )
    list(APPEND WUI_TK_BASE_DEPS "-framework AppKit" "-framework CoreFoundation" "-framework Foundation" "-framework UniformTypeIdentifiers" "-framework UserNotifications")
elseif(WIN32)
    list(APPEND WUI_TK_BASE_SOURCES
        src/base/platform/win32/file_dialog.c
        src/base/platform/win32/platform.c
    )
    list(APPEND WUI_TK_BASE_DEPS user32 uuid)
else()
    list(APPEND WUI_TK_BASE_SOURCES
        src/base/platform/linux/file_dialog.c
        src/base/platform/linux/platform.c
    )
    if(WUI_TK_DL_LIB)
        list(APPEND WUI_TK_BASE_DEPS ${WUI_TK_DL_LIB})
    endif()
endif()

add_library(wui_tk_base STATIC ${WUI_TK_BASE_SOURCES})
add_library(wui_tk::base ALIAS wui_tk_base)
set_target_properties(wui_tk_base PROPERTIES EXPORT_NAME base POSITION_INDEPENDENT_CODE ON)
set_source_files_properties(
    src/base/app_identity.c
    src/base/config.c
    src/base/file.c
    src/base/input/config.c
    src/base/options.c
    src/base/path.c
    src/base/proc.c
    src/base/session/save.c
    src/base/session/session.c
    src/base/signals.c
    src/base/time.c
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)
target_include_directories(wui_tk_base
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_definitions(wui_tk_base PUBLIC ${WUI_TK_PUBLIC_DEFINES})
target_link_libraries(wui_tk_base PUBLIC ${WUI_TK_BASE_DEPS})
wui_tk_apply_strict_flags(wui_tk_base)

# ---------------------------------------------------------------------------
# 2. scene module
# ---------------------------------------------------------------------------
add_library(wui_tk_scene STATIC
    src/scene/anim.c
    src/scene/damage_tracker.c
    src/scene/palette.c
    src/scene/scene.c
    src/scene/shadow.c
)
add_library(wui_tk::scene ALIAS wui_tk_scene)
set_target_properties(wui_tk_scene PROPERTIES EXPORT_NAME scene POSITION_INDEPENDENT_CODE ON)
target_include_directories(wui_tk_scene
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
check_c_compiler_flag("-ffp-contract=off" WUI_TK_HAVE_FP_CONTRACT_OFF)
if(WUI_TK_HAVE_FP_CONTRACT_OFF)
    target_compile_options(wui_tk_scene PRIVATE -ffp-contract=off)
endif()
target_link_libraries(wui_tk_scene PUBLIC wui_tk::base ${WUI_TK_MATH_LIB})
wui_tk_apply_strict_flags(wui_tk_scene)

# ---------------------------------------------------------------------------
# 3. font module
# ---------------------------------------------------------------------------
set(WUI_TK_FONT_SOURCES
    src/font/api.c
    src/font/atlas.c
    src/font/cell_draw.c
    src/font/cell_font.c
    src/font/cell_resolver.c
    src/font/damage.c
    src/font/fc_dl.c
    src/font/font.c
    src/font/glyph/cache.c
    src/font/glyph/glyph_mem.c
    src/font/glyph/intern.c
    src/font/glyph/layout.c
    src/font/glyph/run.c
    src/font/glyph/tile.c
    src/font/grid_cache.c
    src/font/hinting.c
    src/font/text_api.c
)
if(NOT WIN32)
    list(APPEND WUI_TK_FONT_SOURCES src/font/file/posix.c)
endif()
set(WUI_TK_FONT_DEPS Threads::Threads ${WUI_TK_MATH_LIB})
set(WUI_TK_FONT_DEFINES "")

find_package(harfbuzz 7.0.0 CONFIG QUIET)
if(TARGET harfbuzz::harfbuzz)
    list(APPEND WUI_TK_FONT_DEPS harfbuzz::harfbuzz)
elseif(PkgConfig_FOUND)
    pkg_check_modules(WUI_TK_HB REQUIRED IMPORTED_TARGET GLOBAL harfbuzz>=7.0.0)
    list(APPEND WUI_TK_FONT_DEPS PkgConfig::WUI_TK_HB)
else()
    message(FATAL_ERROR "HarfBuzz 7.0.0 or newer is required")
endif()

if(WUI_TK_FONT_BACKEND_RESOLVED STREQUAL "coretext")
    if(NOT APPLE)
        message(FATAL_ERROR "CoreText font backend requires macOS")
    endif()
    list(APPEND WUI_TK_FONT_SOURCES
        src/font/backend_coretext.m
        src/font/backends/coretext.m
        src/font/backends/coretext/fit.c
    )
    list(APPEND WUI_TK_FONT_DEFINES WUI_TK_USE_CORETEXT=1)
    list(APPEND WUI_TK_FONT_DEPS "-framework CoreText" "-framework CoreGraphics" "-framework CoreFoundation" "-framework Foundation")
else()
    list(APPEND WUI_TK_FONT_SOURCES src/font/backend_ft.c)
    if(WUI_TK_FONT_BACKEND_RESOLVED STREQUAL "directwrite" AND NOT WIN32)
        message(FATAL_ERROR "DirectWrite font backend requires Windows")
    endif()
    list(APPEND WUI_TK_FONT_SOURCES
        src/font/backends/freetype/blit.c
        src/font/backends/freetype/face.c
        src/font/backends/freetype/fallback.c
        src/font/backends/freetype/freetype.c
        src/font/backends/freetype/raster.c
        src/font/backends/freetype/shape.c
    )
    set_source_files_properties(
        src/font/backend_ft.c
        src/font/backends/freetype/face.c
        src/font/backends/freetype/fallback.c
        src/font/backends/freetype/freetype.c
        src/font/backends/freetype/shape.c
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
    )
    find_package(Freetype QUIET)
    if(TARGET Freetype::Freetype)
        list(APPEND WUI_TK_FONT_DEPS Freetype::Freetype)
    elseif(PkgConfig_FOUND)
        pkg_check_modules(WUI_TK_FT REQUIRED IMPORTED_TARGET GLOBAL freetype2)
        list(APPEND WUI_TK_FONT_DEPS PkgConfig::WUI_TK_FT)
    else()
        message(FATAL_ERROR "Freetype was not found")
    endif()

    if(WIN32)
        list(APPEND WUI_TK_FONT_DEPS user32)
    endif()
    if(WUI_TK_DL_LIB)
        list(APPEND WUI_TK_FONT_DEPS ${WUI_TK_DL_LIB})
    endif()
endif()

add_library(wui_tk_font STATIC ${WUI_TK_FONT_SOURCES})
add_library(wui_tk::font ALIAS wui_tk_font)
set_target_properties(wui_tk_font PROPERTIES EXPORT_NAME font POSITION_INDEPENDENT_CODE ON)
target_include_directories(wui_tk_font
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_definitions(wui_tk_font PRIVATE ${WUI_TK_FONT_DEFINES})
target_link_libraries(wui_tk_font PUBLIC wui_tk::scene wui_tk::base ${WUI_TK_FONT_DEPS})
wui_tk_apply_strict_flags(wui_tk_font)

# ---------------------------------------------------------------------------
# 4. render module
# ---------------------------------------------------------------------------
set(WUI_TK_RENDER_SOURCES
    src/render/render.c
    src/render/gpu/grid_build.c
)
set(WUI_TK_RENDER_DEPS Threads::Threads ${WUI_TK_MATH_LIB})
set(WUI_TK_RENDER_PRIVATE_INCLUDES "")

if(WUI_TK_ENABLE_CPU_RENDER)
    list(APPEND WUI_TK_RENDER_SOURCES
        src/render/cpu/isa.c
        src/render/cpu/kernels.c
        src/render/cpu/pair_lut.c
        src/render/cpu/scene_paint.c
    )
endif()

if(WUI_TK_ENABLE_CELL_GRID)
    list(APPEND WUI_TK_RENDER_SOURCES
        src/render/cpu/decor.c
        src/render/grid/draw.c
        src/render/grid/plan.c
        src/render/grid/scratch.c
        src/render/grid/surface.c
        src/render/grid/walk.c
    )
    if(WUI_TK_ENABLE_CPU_RENDER)
        list(APPEND WUI_TK_RENDER_SOURCES
            src/render/cpu/cell_cache.c
            src/render/cpu/pool.c
            src/render/cpu/raster.c
        )
    endif()
endif()

if(APPLE)
    set(WUI_TK_METAL_HDR "${CMAKE_CURRENT_BINARY_DIR}/generated/render/gpu/metal/metal_shader_source.h")
    add_custom_command(
        OUTPUT "${WUI_TK_METAL_HDR}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/render/gpu/metal"
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_metal.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/gpu/metal/shaders.metal"
            "${WUI_TK_METAL_HDR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_metal.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/gpu/metal/shaders.metal"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/scene/spi/shape_math.h"
        COMMENT "Embedding Metal shader source"
        VERBATIM
    )
    list(APPEND WUI_TK_RENDER_SOURCES
        "${WUI_TK_METAL_HDR}" src/render/gpu/metal/frame_log.m src/render/gpu/metal/render.m)
    list(APPEND WUI_TK_RENDER_PRIVATE_INCLUDES "${CMAKE_CURRENT_BINARY_DIR}/generated")
    list(APPEND WUI_TK_RENDER_DEPS "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework CoreGraphics")
elseif(WUI_TK_ENABLE_VULKAN)
    # VK_EXT_multisampled_render_to_swapchain first appears in the headers of this version.
    set(WUI_TK_VK_HEADERS_VERSION 1.4.353)
    find_package(VulkanHeaders ${WUI_TK_VK_HEADERS_VERSION} CONFIG QUIET)
    if(TARGET Vulkan::Headers)
        set(WUI_TK_VK_TARGET Vulkan::Headers)
    else()
        find_package(Vulkan ${WUI_TK_VK_HEADERS_VERSION} QUIET)
        if(TARGET Vulkan::Headers)
            set(WUI_TK_VK_TARGET Vulkan::Headers)
        elseif(TARGET Vulkan::Vulkan)
            set(WUI_TK_VK_TARGET Vulkan::Vulkan)
        elseif(PkgConfig_FOUND)
            pkg_check_modules(WUI_TK_VK REQUIRED IMPORTED_TARGET GLOBAL "vulkan>=${WUI_TK_VK_HEADERS_VERSION}")
            set(WUI_TK_VK_TARGET PkgConfig::WUI_TK_VK)
        else()
            message(FATAL_ERROR "WUI_TK_ENABLE_VULKAN is ON but Vulkan headers ${WUI_TK_VK_HEADERS_VERSION} or newer were not found")
        endif()
    endif()

    find_program(WUI_TK_GLSLC_EXECUTABLE NAMES glslc HINTS "$ENV{VULKAN_SDK}/bin" "$ENV{VULKAN_SDK}/Bin" REQUIRED)

    set(WUI_TK_SPV_HDR "${CMAKE_CURRENT_BINARY_DIR}/generated/render/gpu/vulkan/vulkan_shaders_spv.h")
    set(WUI_TK_SPV_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/spv")
    add_custom_command(
        OUTPUT "${WUI_TK_SPV_HDR}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/render/gpu/vulkan"
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_spirv.py"
            --dual-src
            "${WUI_TK_GLSLC_EXECUTABLE}"
            "${WUI_TK_SPV_HDR}"
            "${WUI_TK_SPV_WORKDIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan_shaders/ui_scene.vert"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan_shaders/ui_scene.frag"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_spirv.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan_shaders/ui_scene.vert"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan_shaders/ui_scene.frag"
        COMMENT "Compiling GLSL shaders to SPIR-V header"
        VERBATIM
    )
    set(WUI_TK_GRID_SPV_HDR "${CMAKE_CURRENT_BINARY_DIR}/generated/render/gpu/vulkan/vulkan_grid_shaders_spv.h")
    set(WUI_TK_GRID_SPV_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/spv_grid")
    add_custom_command(
        OUTPUT "${WUI_TK_GRID_SPV_HDR}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/render/gpu/vulkan"
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_spirv.py"
            --dual-src
            --fast-premul
            "${WUI_TK_GLSLC_EXECUTABLE}"
            "${WUI_TK_GRID_SPV_HDR}"
            "${WUI_TK_GRID_SPV_WORKDIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan_shaders/grid_uber.vert"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan_shaders/grid_uber.frag"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_spirv.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan_shaders/grid_uber.vert"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/vulkan_shaders/grid_uber.frag"
        COMMENT "Compiling pixel-space/cell-grid GLSL ubershader to SPIR-V header"
        VERBATIM
    )
    list(APPEND WUI_TK_RENDER_SOURCES
        "${WUI_TK_SPV_HDR}"
        "${WUI_TK_GRID_SPV_HDR}"
        src/render/gpu/vulkan/device.c
        src/render/gpu/vulkan/frame.c
        src/render/gpu/vulkan/grid_frame.c
        src/render/gpu/vulkan/present.c
        src/render/gpu/vulkan/present_policy.c
        src/render/gpu/vulkan/present_timing.c
        src/render/gpu/vulkan/swapchain.c
    )
    list(APPEND WUI_TK_RENDER_PRIVATE_INCLUDES "${CMAKE_CURRENT_BINARY_DIR}/generated")
    # Header-only Vulkan dependency (device.c loads libvulkan dynamically via dlopen/LoadLibrary).
    add_library(wui_tk_vk_headers INTERFACE)
    target_include_directories(wui_tk_vk_headers INTERFACE
        $<TARGET_PROPERTY:${WUI_TK_VK_TARGET},INTERFACE_INCLUDE_DIRECTORIES>
    )
    list(APPEND WUI_TK_RENDER_DEPS ${WUI_TK_DL_LIB})
else()
    list(APPEND WUI_TK_RENDER_SOURCES src/render/gpu/none.c)
endif()

add_library(wui_tk_render STATIC ${WUI_TK_RENDER_SOURCES})
add_library(wui_tk::render ALIAS wui_tk_render)
set_target_properties(wui_tk_render PROPERTIES EXPORT_NAME render POSITION_INDEPENDENT_CODE ON)
target_include_directories(wui_tk_render
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${WUI_TK_RENDER_PRIVATE_INCLUDES}
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(wui_tk_render PUBLIC wui_tk::font wui_tk::scene wui_tk::base ${WUI_TK_RENDER_DEPS})
if(TARGET wui_tk_vk_headers)
    target_link_libraries(wui_tk_render PRIVATE $<BUILD_INTERFACE:wui_tk_vk_headers>)
endif()
target_compile_options(wui_tk_render PRIVATE $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
wui_tk_apply_strict_flags(wui_tk_render)

# ---------------------------------------------------------------------------
# 5. ui module
# ---------------------------------------------------------------------------
set(WUI_TK_CORE_CSS_HDR "${CMAKE_CURRENT_BINARY_DIR}/generated/ui/wui_tk_core_css.h")
add_custom_command(
    OUTPUT "${WUI_TK_CORE_CSS_HDR}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/ui"
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_css.py"
        "kWuiTkCoreCss"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/ui/core.css"
        "${WUI_TK_CORE_CSS_HDR}"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_css.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/ui/core.css"
    COMMENT "Embedding default core.css stylesheet"
    VERBATIM
)

set(WUI_TK_SVG_ICONS_HDR "${CMAKE_CURRENT_BINARY_DIR}/generated/ui/wui_tk_svg_icons.h")
file(GLOB WUI_TK_SVG_ICONS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/ui/icons/*.svg")
add_custom_command(
    OUTPUT "${WUI_TK_SVG_ICONS_HDR}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/ui"
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_svg.py"
        "${WUI_TK_SVG_ICONS_HDR}"
        ${WUI_TK_SVG_ICONS}
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_svg.py"
        ${WUI_TK_SVG_ICONS}
    COMMENT "Embedding built-in SVG icons"
    VERBATIM
)

add_library(wui_tk_ui STATIC
    "${WUI_TK_CORE_CSS_HDR}"
    "${WUI_TK_SVG_ICONS_HDR}"
    src/ui/accessibility.c
    src/ui/anchor.c
    src/ui/audit.c
    src/ui/box.c
    src/ui/chrome.c
    src/ui/css.c
    src/ui/desktop.c
    src/ui/custom.c
    src/ui/debug.c
    src/ui/describe.c
    src/ui/layout.c
    src/ui/look.c
    src/ui/paint.c
    src/ui/script.c
    src/ui/scroll.c
    src/ui/style_context.c
    src/ui/surface.c
    src/ui/svg_icon.c
    src/ui/text.c
    src/ui/text_select.c
    src/ui/tooltip.c
    src/ui/widget.c
    src/ui/widget_text.c
    src/ui/widgets/button.c
    src/ui/widgets/dropdown.c
    src/ui/widgets/icon.c
    src/ui/widgets/input.c
    src/ui/widgets/label.c
    src/ui/widgets/list.c
    src/ui/widgets/menu.c
    src/ui/widgets/palette.c
    src/ui/widgets/progress.c
    src/ui/widgets/scrollview.c
    src/ui/widgets/slider.c
    src/ui/widgets/spinner.c
    src/ui/widgets/tab_preview.c
    src/ui/widgets/toggle.c
    src/ui/widgets/tabbar/geometry.c
    src/ui/widgets/tabbar/scene.c
    src/ui/widgets/tabbar/style.c
    src/ui/widgets/tabbar/tabbar.c
)
add_library(wui_tk::ui ALIAS wui_tk_ui)
set_target_properties(wui_tk_ui PROPERTIES EXPORT_NAME ui POSITION_INDEPENDENT_CODE ON)
set_source_files_properties(src/ui/script.c PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE)
target_include_directories(wui_tk_ui
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated/ui"
        ${CMAKE_CURRENT_SOURCE_DIR}/src/ui
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
set(WUI_TK_UI_DEPS ${WUI_TK_MATH_LIB})
if(WIN32)
    find_package(PCRE2 CONFIG REQUIRED COMPONENTS 8BIT)
    list(APPEND WUI_TK_UI_DEPS PCRE2::8BIT)
endif()
target_link_libraries(wui_tk_ui PUBLIC wui_tk::font wui_tk::scene wui_tk::base ${WUI_TK_UI_DEPS})
wui_tk_apply_strict_flags(wui_tk_ui)

# ---------------------------------------------------------------------------
# 6. host_common, host_sdl3, and host_yasl modules
# ---------------------------------------------------------------------------
set(WUI_TK_CORE_DEPS wui_tk::ui wui_tk::render wui_tk::font wui_tk::scene wui_tk::base)
set(WUI_TK_UMBRELLA_DEPS ${WUI_TK_CORE_DEPS})

# The always-built and exported host_yasl links host_common, and install(EXPORT) rejects a
# dependency outside the export set, so host_common is built and exported unconditionally.
add_library(wui_tk_host_common STATIC src/host/pacer.c)
add_library(wui_tk::host_common ALIAS wui_tk_host_common)
set_target_properties(wui_tk_host_common PROPERTIES EXPORT_NAME host_common POSITION_INDEPENDENT_CODE ON)
target_include_directories(wui_tk_host_common
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_definitions(wui_tk_host_common PUBLIC ${WUI_TK_PUBLIC_DEFINES})
wui_tk_apply_strict_flags(wui_tk_host_common)
list(APPEND WUI_TK_UMBRELLA_DEPS wui_tk::host_common)

if(WUI_TK_ENABLE_HOST_SDL3)
    find_package(SDL3 QUIET)
    if(TARGET SDL3::SDL3)
        set(WUI_TK_SDL3_TARGET SDL3::SDL3)
    elseif(PkgConfig_FOUND)
        pkg_check_modules(WUI_TK_SDL3 REQUIRED IMPORTED_TARGET GLOBAL sdl3)
        set(WUI_TK_SDL3_TARGET PkgConfig::WUI_TK_SDL3)
    else()
        message(FATAL_ERROR "WUI_TK_ENABLE_HOST_SDL3 is ON but SDL3 was not found")
    endif()

    add_library(wui_tk_host_sdl3 STATIC
        src/host/sdl3/host_sdl3.c
        src/host/sdl3/wayland_resize.c
    )
    add_library(wui_tk::host_sdl3 ALIAS wui_tk_host_sdl3)
    set_target_properties(wui_tk_host_sdl3 PROPERTIES EXPORT_NAME host_sdl3 POSITION_INDEPENDENT_CODE ON)
    target_include_directories(wui_tk_host_sdl3
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    target_link_libraries(wui_tk_host_sdl3
        PUBLIC ${WUI_TK_CORE_DEPS} ${WUI_TK_SDL3_TARGET}
        PRIVATE wui_tk::host_common
    )
    if(TARGET wui_tk_vk_headers)
        target_link_libraries(wui_tk_host_sdl3 PRIVATE $<BUILD_INTERFACE:wui_tk_vk_headers>)
    endif()
    wui_tk_apply_strict_flags(wui_tk_host_sdl3)
    list(APPEND WUI_TK_UMBRELLA_DEPS wui_tk::host_sdl3)
endif()

if(WUI_TK_ENABLE_ACCESSIBILITY AND NOT WUI_TK_ENABLE_HOST_YASL)
    message(FATAL_ERROR "WUI_TK_ENABLE_ACCESSIBILITY requires WUI_TK_ENABLE_HOST_YASL")
endif()

set(WUI_TK_HOST_YASL_SOURCES
    src/host/yasl/watch.c
    src/host/yasl/worker.c
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND WUI_TK_HOST_YASL_SOURCES src/host/yasl/watch_inotify.c)
elseif(APPLE)
    list(APPEND WUI_TK_HOST_YASL_SOURCES src/host/yasl/watch_kqueue.c)
else()
    list(APPEND WUI_TK_HOST_YASL_SOURCES src/host/yasl/watch_stub.c)
endif()
if(WUI_TK_ENABLE_HOST_YASL)
    list(APPEND WUI_TK_HOST_YASL_SOURCES
        src/host/yasl/debug.c
        src/host/yasl/debug_cmd.c
        src/host/yasl/debug_server.c
        src/host/yasl/drop.c
        src/host/yasl/host.c
        src/host/yasl/host_yasl.c
        src/host/yasl/native_input.c
        src/host/yasl/present.c
        src/host/yasl/stats.c
        src/host/yasl/ui.c
        src/host/yasl/ui_accessibility.c
        src/host/yasl/ui_draw.c
        src/host/yasl/ui_input.c
        src/host/yasl/ui_menu.c
        src/host/yasl/ui_root.c
        src/host/yasl/ui_route.c
        src/host/yasl/window.c
    )
    if(APPLE)
        list(APPEND WUI_TK_HOST_YASL_SOURCES src/host/yasl/metal.m)
    elseif(TARGET wui_tk_vk_headers)
        list(APPEND WUI_TK_HOST_YASL_SOURCES src/host/yasl/vulkan.c)
    else()
        list(APPEND WUI_TK_HOST_YASL_SOURCES src/host/yasl/gpu_none.c)
    endif()
    if(WUI_TK_ENABLE_ACCESSIBILITY)
        list(APPEND WUI_TK_HOST_YASL_SOURCES src/host/yasl/accessibility/accessibility.c)
    endif()
endif()
add_library(wui_tk_host_yasl STATIC ${WUI_TK_HOST_YASL_SOURCES})
add_library(wui_tk::host_yasl ALIAS wui_tk_host_yasl)
set_target_properties(wui_tk_host_yasl PROPERTIES EXPORT_NAME host_yasl POSITION_INDEPENDENT_CODE ON)
set_source_files_properties(
    src/host/yasl/watch.c
    src/host/yasl/watch_inotify.c
    src/host/yasl/watch_kqueue.c
    src/host/yasl/worker.c
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)
target_include_directories(wui_tk_host_yasl
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
set(WUI_TK_HOST_YASL_DEPS Threads::Threads)
set(WUI_TK_ACCESSKIT_USE_DLOPEN OFF)
if(WUI_TK_ENABLE_HOST_YASL)
    list(APPEND WUI_TK_HOST_YASL_DEPS ${WUI_TK_MATH_LIB})
    find_package(yasl CONFIG QUIET)
    if(TARGET yasl::yasl)
        list(APPEND WUI_TK_HOST_YASL_DEPS yasl::yasl)
    elseif(PkgConfig_FOUND)
        pkg_check_modules(WUI_TK_YASL REQUIRED IMPORTED_TARGET GLOBAL yasl)
        list(APPEND WUI_TK_HOST_YASL_DEPS PkgConfig::WUI_TK_YASL)
    else()
        message(FATAL_ERROR "WUI_TK_ENABLE_HOST_YASL is ON but yasl was not found")
    endif()
    if(APPLE)
        list(APPEND WUI_TK_HOST_YASL_DEPS "-framework AppKit" "-framework Carbon" "-framework IOSurface" "-framework Metal" "-framework QuartzCore" "-framework CoreGraphics" "-framework Foundation")
    elseif(TARGET wui_tk_vk_headers)
        target_link_libraries(wui_tk_host_yasl PRIVATE $<BUILD_INTERFACE:wui_tk_vk_headers>)
    endif()
    if(WUI_TK_ENABLE_ACCESSIBILITY)
        target_compile_definitions(wui_tk_host_yasl PRIVATE WUI_TK_ENABLE_ACCESSIBILITY=1)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT WUI_TK_ACCESSIBILITY_STATIC)
            set(WUI_TK_ACCESSKIT_USE_DLOPEN ON)
        endif()
        set(WUI_TK_AK_TARGET "")
        foreach(candidate IN ITEMS accesskit_c accesskit-shared accesskit-static)
            if(TARGET "${candidate}")
                set(WUI_TK_AK_TARGET "${candidate}")
                break()
            endif()
        endforeach()
        if(WUI_TK_AK_TARGET)
            get_target_property(WUI_TK_AK_TYPE "${WUI_TK_AK_TARGET}" TYPE)
            if(WUI_TK_ACCESSKIT_USE_DLOPEN AND WUI_TK_AK_TYPE STREQUAL "SHARED_LIBRARY")
                target_include_directories(wui_tk_host_yasl PRIVATE
                    $<TARGET_PROPERTY:${WUI_TK_AK_TARGET},INTERFACE_INCLUDE_DIRECTORIES>
                )
                target_compile_definitions(wui_tk_host_yasl PRIVATE
                    WUI_TK_ACCESSKIT_DLOPEN=1
                    WUI_TK_ACCESSKIT_SONAME="libaccesskit-c-0.23.so.0"
                    WUI_TK_ACCESSKIT_BUILD_PATH="$<TARGET_FILE:${WUI_TK_AK_TARGET}>"
                )
            else()
                set(WUI_TK_ACCESSKIT_USE_DLOPEN OFF)
                list(APPEND WUI_TK_HOST_YASL_DEPS "${WUI_TK_AK_TARGET}")
            endif()
        elseif(PkgConfig_FOUND)
            pkg_check_modules(WUI_TK_ACCESSKIT REQUIRED IMPORTED_TARGET GLOBAL accesskit-c-0.23)
            if(WUI_TK_ACCESSKIT_USE_DLOPEN)
                target_include_directories(wui_tk_host_yasl PRIVATE
                    $<TARGET_PROPERTY:PkgConfig::WUI_TK_ACCESSKIT,INTERFACE_INCLUDE_DIRECTORIES>
                )
                target_compile_definitions(wui_tk_host_yasl PRIVATE
                    WUI_TK_ACCESSKIT_DLOPEN=1
                    WUI_TK_ACCESSKIT_SONAME="libaccesskit-c-0.23.so.0"
                )
            else()
                list(APPEND WUI_TK_HOST_YASL_DEPS PkgConfig::WUI_TK_ACCESSKIT)
            endif()
        else()
            message(FATAL_ERROR "WUI_TK_ENABLE_ACCESSIBILITY is ON but accesskit-c-0.23 was not found")
        endif()
        if(WUI_TK_ACCESSKIT_USE_DLOPEN AND WUI_TK_DL_LIB)
            list(APPEND WUI_TK_HOST_YASL_DEPS ${WUI_TK_DL_LIB})
        endif()
    endif()
endif()
target_link_libraries(wui_tk_host_yasl
    PUBLIC ${WUI_TK_CORE_DEPS} ${WUI_TK_HOST_YASL_DEPS}
    PRIVATE wui_tk::host_common
)
wui_tk_apply_strict_flags(wui_tk_host_yasl)
list(APPEND WUI_TK_UMBRELLA_DEPS wui_tk::host_yasl)

if(WUI_TK_ENABLE_HOST_YASL OR WUI_TK_ENABLE_HOST_SDL3)
    add_library(wui_tk_app STATIC src/app/app.c)
    add_library(wui_tk::app ALIAS wui_tk_app)
    set_target_properties(wui_tk_app PROPERTIES EXPORT_NAME app POSITION_INDEPENDENT_CODE ON)
    target_include_directories(wui_tk_app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(wui_tk_app PUBLIC ${WUI_TK_CORE_DEPS} PRIVATE wui_tk::host_common)
    if(WUI_TK_ENABLE_HOST_YASL)
        target_sources(wui_tk_app PRIVATE src/host/yasl/app_window.c)
        target_compile_definitions(wui_tk_app PRIVATE WUI_TK_APP_HAS_YASL=1)
        target_link_libraries(wui_tk_app PRIVATE wui_tk::host_yasl)
    endif()
    if(WUI_TK_ENABLE_HOST_SDL3)
        target_sources(wui_tk_app PRIVATE src/host/sdl3/app_window.c)
        target_compile_definitions(wui_tk_app PRIVATE WUI_TK_APP_HAS_SDL3=1)
        target_link_libraries(wui_tk_app PRIVATE wui_tk::host_sdl3)
    endif()
    if(APPLE)
        target_sources(wui_tk_app PRIVATE src/host/metal_present.m)
        target_link_libraries(wui_tk_app PRIVATE "-framework Metal" "-framework QuartzCore" "-framework CoreGraphics" "-framework Foundation")
    endif()
    wui_tk_apply_strict_flags(wui_tk_app)
endif()

# ---------------------------------------------------------------------------
# 7. Umbrella target wui_tk::wui_tk
# ---------------------------------------------------------------------------
add_library(wui_tk INTERFACE)
add_library(wui_tk::wui_tk ALIAS wui_tk)
target_link_libraries(wui_tk INTERFACE ${WUI_TK_UMBRELLA_DEPS})

# ---------------------------------------------------------------------------
# 8. Install & CMake package config
# ---------------------------------------------------------------------------
if(WUI_TK_INSTALL)
    install(FILES tools/session/viewer.html DESTINATION "${CMAKE_INSTALL_DATADIR}/wui_tk/session")
    install(DIRECTORY include/wui_tk
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        PATTERN "meson.build" EXCLUDE
        PATTERN "*.in" EXCLUDE
    )
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/include/wui_tk/version.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/wui_tk"
    )

    set(WUI_TK_EXPORT_TARGETS wui_tk wui_tk_base wui_tk_scene wui_tk_font wui_tk_render wui_tk_ui wui_tk_host_common wui_tk_host_yasl)
    if(TARGET wui_tk_app)
        list(APPEND WUI_TK_EXPORT_TARGETS wui_tk_app)
    endif()
    if(TARGET wui_tk_host_sdl3)
        list(APPEND WUI_TK_EXPORT_TARGETS wui_tk_host_sdl3)
    endif()

    install(TARGETS ${WUI_TK_EXPORT_TARGETS} EXPORT wui_tkTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    )
    install(EXPORT wui_tkTargets
        FILE wui_tkTargets.cmake
        NAMESPACE wui_tk::
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/wui_tk"
    )

    set(WUI_TK_CONFIG_PKG_MODULES "")
    set(wui_tk_export_deps ${WUI_TK_FONT_DEPS} ${WUI_TK_HOST_YASL_DEPS} ${WUI_TK_SDL3_TARGET})
    foreach(module IN ITEMS HB FT YASL ACCESSKIT SDL3)
        if("PkgConfig::WUI_TK_${module}" IN_LIST wui_tk_export_deps)
            list(APPEND WUI_TK_CONFIG_PKG_MODULES "${module}")
        endif()
    endforeach()
    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/wui_tkConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/wui_tkConfig.cmake"
        INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/wui_tk"
    )
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/wui_tkConfigVersion.cmake"
        VERSION "${PROJECT_VERSION}"
        COMPATIBILITY SameMajorVersion
    )
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/wui_tkConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/wui_tkConfigVersion.cmake"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/wui_tk"
    )
endif()

# ---------------------------------------------------------------------------
# 9. Tests
# ---------------------------------------------------------------------------
if(WUI_TK_BUILD_TESTS)
    enable_testing()

    function(wui_tk_apply_test_flags target)
        wui_tk_apply_strict_flags(${target})
        # The tests use assert() for checks and for calls under test.
        if(MSVC)
            target_compile_options(${target} PRIVATE /UNDEBUG)
        else()
            target_compile_options(${target} PRIVATE -UNDEBUG)
        endif()
    endfunction()

    # Apple's libc does not ship <threads.h>; tests/compat provides a small
    # pthreads-backed shim for the tests that include it, as in the meson build.
    set(WUI_TK_TEST_THREADS_COMPAT_INC "")
    if(APPLE)
        set(WUI_TK_TEST_THREADS_COMPAT_INC ${CMAKE_CURRENT_SOURCE_DIR}/tests/compat)
    endif()

    add_executable(wui_tk_test_core tests/core/test_core.c)
    target_include_directories(wui_tk_test_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(wui_tk_test_core PRIVATE
        "WUI_TK_TEST_VERSION=\"${WUI_TK_VERSION_STRING}\""
    )
    target_link_libraries(wui_tk_test_core PRIVATE wui_tk::base)
    wui_tk_apply_test_flags(wui_tk_test_core)
    add_test(NAME wui_tk_core COMMAND wui_tk_test_core)

    add_executable(wui_tk_test_session tests/core/session_test.c)
    target_include_directories(wui_tk_test_session PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(wui_tk_test_session PRIVATE wui_tk::base)
    wui_tk_apply_test_flags(wui_tk_test_session)
    add_test(NAME wui_tk_session COMMAND wui_tk_test_session)

    add_executable(wui_tk_test_text_break tests/core/text_break_test.c)
    target_link_libraries(wui_tk_test_text_break PRIVATE wui_tk::base)
    wui_tk_apply_test_flags(wui_tk_test_text_break)
    add_test(NAME wui_tk_text_break COMMAND wui_tk_test_text_break)

    add_executable(wui_tk_test_file_dialog tests/core/file_dialog_test.c)
    target_link_libraries(wui_tk_test_file_dialog PRIVATE wui_tk::base Threads::Threads)
    wui_tk_apply_test_flags(wui_tk_test_file_dialog)
    add_test(NAME wui_tk_file_dialog COMMAND wui_tk_test_file_dialog)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_program(WUI_TK_DBUS_RUN_SESSION dbus-run-session)
        if(WUI_TK_DBUS_RUN_SESSION)
            add_test(
                NAME wui_tk_file_dialog_portal
                COMMAND ${WUI_TK_DBUS_RUN_SESSION}
                    "--config-file=${CMAKE_CURRENT_SOURCE_DIR}/tests/core/portal-bus.conf"
                    -- $<TARGET_FILE:wui_tk_test_file_dialog> --portal-mock
            )
        endif()
    endif()

    if(NOT WIN32)
        add_executable(wui_tk_test_app_identity tests/util/app_identity_test.c)
        target_link_libraries(wui_tk_test_app_identity PRIVATE wui_tk::base)
        wui_tk_apply_test_flags(wui_tk_test_app_identity)
        add_test(NAME wui_tk_app_identity COMMAND wui_tk_test_app_identity)

        if(WUI_TK_HAVE_JSON)
            add_executable(wui_tk_test_json tests/util/json_test.c)
            target_link_libraries(wui_tk_test_json PRIVATE wui_tk::base)
            wui_tk_apply_test_flags(wui_tk_test_json)
            add_test(NAME wui_tk_json COMMAND wui_tk_test_json)
        endif()

        add_executable(wui_tk_test_options tests/util/options_test.c)
        target_link_libraries(wui_tk_test_options PRIVATE wui_tk::base)
        wui_tk_apply_test_flags(wui_tk_test_options)
        add_test(NAME wui_tk_options COMMAND wui_tk_test_options)

        add_executable(wui_tk_test_proc tests/util/proc_test.c)
        target_link_libraries(wui_tk_test_proc PRIVATE wui_tk::base)
        wui_tk_apply_test_flags(wui_tk_test_proc)
        add_test(NAME wui_tk_proc COMMAND wui_tk_test_proc)

        add_executable(wui_tk_test_input tests/input/input_test.c)
        target_link_libraries(wui_tk_test_input PRIVATE wui_tk::base)
        wui_tk_apply_test_flags(wui_tk_test_input)
        add_test(NAME wui_tk_input COMMAND wui_tk_test_input)

        if(WUI_TK_ENABLE_HOST_YASL)
            add_executable(wui_tk_test_watch tests/loop/watch_test.c)
            target_link_libraries(wui_tk_test_watch PRIVATE wui_tk::host_yasl ${WUI_TK_HOST_YASL_DEPS})
            wui_tk_apply_test_flags(wui_tk_test_watch)
            add_test(NAME wui_tk_watch COMMAND wui_tk_test_watch)

            add_executable(wui_tk_test_worker tests/loop/worker_test.c)
            target_link_libraries(wui_tk_test_worker PRIVATE wui_tk::host_yasl ${WUI_TK_HOST_YASL_DEPS} Threads::Threads)
            wui_tk_apply_test_flags(wui_tk_test_worker)
            add_test(NAME wui_tk_worker COMMAND wui_tk_test_worker)

            foreach(WUI_TK_YASL_TEST IN ITEMS
                host_registry
                host_veto
                observer
                popup_close_live
                stats
                translate_event
                window_present
                ui_input
                ui_root_destroy
                text_menu
                native_input
                key_route
                drop_route
                drop_route_regress
            )
                add_executable(wui_tk_test_yasl_${WUI_TK_YASL_TEST} tests/host_yasl/${WUI_TK_YASL_TEST}_test.c)
                if(WUI_TK_YASL_TEST STREQUAL "observer")
                    target_include_directories(wui_tk_test_yasl_${WUI_TK_YASL_TEST} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
                endif()
                target_link_libraries(wui_tk_test_yasl_${WUI_TK_YASL_TEST} PRIVATE wui_tk::host_yasl ${WUI_TK_HOST_YASL_DEPS})
                wui_tk_apply_test_flags(wui_tk_test_yasl_${WUI_TK_YASL_TEST})
                add_test(NAME wui_tk_yasl_${WUI_TK_YASL_TEST} COMMAND wui_tk_test_yasl_${WUI_TK_YASL_TEST})
            endforeach()
            set_tests_properties(wui_tk_yasl_popup_close_live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)

            if(WUI_TK_ENABLE_ACCESSIBILITY AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
                add_executable(wui_tk_test_yasl_accessibility tests/host_yasl/accessibility_test.c)
                target_include_directories(wui_tk_test_yasl_accessibility PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
                if(WUI_TK_ACCESSKIT_USE_DLOPEN)
                    target_compile_definitions(wui_tk_test_yasl_accessibility PRIVATE WUI_TK_TEST_ACCESSKIT_DLOPEN=1)
                endif()
                target_link_libraries(wui_tk_test_yasl_accessibility PRIVATE wui_tk::host_yasl ${WUI_TK_HOST_YASL_DEPS} ${WUI_TK_DL_LIB} Threads::Threads)
                wui_tk_apply_test_flags(wui_tk_test_yasl_accessibility)
                add_test(NAME wui_tk_yasl_accessibility COMMAND wui_tk_test_yasl_accessibility)
            endif()
        endif()
    endif()

    add_executable(wui_tk_test_scene tests/scene/test_scene.c)
    target_include_directories(wui_tk_test_scene PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(wui_tk_test_scene PRIVATE wui_tk::scene)
    wui_tk_apply_test_flags(wui_tk_test_scene)
    add_test(NAME wui_tk_scene COMMAND wui_tk_test_scene)

    add_executable(wui_tk_test_anim tests/scene/anim_test.c)
    target_link_libraries(wui_tk_test_anim PRIVATE wui_tk::scene ${WUI_TK_MATH_LIB})
    wui_tk_apply_test_flags(wui_tk_test_anim)
    add_test(NAME wui_tk_anim COMMAND wui_tk_test_anim)

    add_executable(wui_tk_test_scene_px tests/scene/scene_px_test.c)
    target_link_libraries(wui_tk_test_scene_px PRIVATE wui_tk::scene)
    wui_tk_apply_test_flags(wui_tk_test_scene_px)
    add_test(NAME wui_tk_scene_px COMMAND wui_tk_test_scene_px)

    add_executable(wui_tk_test_font tests/font/test_font.c)
    target_include_directories(wui_tk_test_font PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${WUI_TK_TEST_THREADS_COMPAT_INC})
    target_compile_definitions(wui_tk_test_font PRIVATE ${WUI_TK_FONT_DEFINES})
    target_link_libraries(wui_tk_test_font PRIVATE wui_tk::font)
    wui_tk_apply_test_flags(wui_tk_test_font)
    add_test(NAME wui_tk_font COMMAND wui_tk_test_font)

    if(NOT WIN32)
        add_executable(wui_tk_test_font_public tests/font/test_font_public.c)
        target_include_directories(wui_tk_test_font_public PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${WUI_TK_TEST_THREADS_COMPAT_INC})
        target_compile_definitions(wui_tk_test_font_public PRIVATE ${WUI_TK_FONT_DEFINES})
        target_link_libraries(wui_tk_test_font_public PRIVATE wui_tk::font)
        wui_tk_apply_test_flags(wui_tk_test_font_public)
        add_test(NAME wui_tk_font_public COMMAND wui_tk_test_font_public)

        add_executable(wui_tk_test_font_sessions tests/font/test_font_sessions.c)
        target_include_directories(wui_tk_test_font_sessions PRIVATE
            ${WUI_TK_TEST_THREADS_COMPAT_INC})
        target_compile_definitions(wui_tk_test_font_sessions PRIVATE ${WUI_TK_FONT_DEFINES})
        target_link_libraries(wui_tk_test_font_sessions PRIVATE wui_tk::wui_tk)
        wui_tk_apply_test_flags(wui_tk_test_font_sessions)
        add_test(NAME wui_tk_font_sessions COMMAND wui_tk_test_font_sessions)
    endif()

    add_executable(wui_tk_test_font_variant tests/font/test_font_variant.c)
    target_include_directories(wui_tk_test_font_variant PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(wui_tk_test_font_variant PRIVATE ${WUI_TK_FONT_DEFINES})
    target_link_libraries(wui_tk_test_font_variant PRIVATE wui_tk::font)
    wui_tk_apply_test_flags(wui_tk_test_font_variant)
    add_test(NAME wui_tk_font_variant COMMAND wui_tk_test_font_variant)

    # The attached-family checks build their fixture fonts in memory (tests/font/fixture_font.h),
    # so they run without installed fonts or network access. Setting WUI_TK_TEST_UNINSTALLED_TTF
    # to a font file whose family is not installed opts in to one more check: attaching the file
    # by path adds its family to the session's family list.
    add_executable(wui_tk_test_font_text tests/font/test_font_text.c)
    target_include_directories(wui_tk_test_font_text PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(wui_tk_test_font_text PRIVATE ${WUI_TK_FONT_DEFINES})
    target_link_libraries(wui_tk_test_font_text PRIVATE wui_tk::font ${WUI_TK_MATH_LIB})
    wui_tk_apply_test_flags(wui_tk_test_font_text)
    add_test(NAME wui_tk_font_text COMMAND wui_tk_test_font_text)
    set_tests_properties(wui_tk_font_text PROPERTIES TIMEOUT 120)

    add_executable(wui_tk_test_font_text_alloc tests/font/test_font_text_alloc.c)
    target_include_directories(wui_tk_test_font_text_alloc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(wui_tk_test_font_text_alloc PRIVATE ${WUI_TK_FONT_DEFINES})
    target_link_libraries(wui_tk_test_font_text_alloc PRIVATE wui_tk::font)
    wui_tk_apply_test_flags(wui_tk_test_font_text_alloc)
    add_test(NAME wui_tk_font_text_alloc COMMAND wui_tk_test_font_text_alloc)

    add_executable(wui_tk_test_font_cache tests/font/test_font_cache.c)
    target_include_directories(wui_tk_test_font_cache PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(wui_tk_test_font_cache PRIVATE ${WUI_TK_FONT_DEFINES})
    target_link_libraries(wui_tk_test_font_cache PRIVATE wui_tk::font)
    wui_tk_apply_test_flags(wui_tk_test_font_cache)
    add_test(NAME wui_tk_font_cache COMMAND wui_tk_test_font_cache)

    add_executable(wui_tk_test_render tests/render/test_render.c)
    target_include_directories(wui_tk_test_render PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${WUI_TK_TEST_THREADS_COMPAT_INC})
    target_link_libraries(wui_tk_test_render PRIVATE wui_tk::render)
    wui_tk_apply_test_flags(wui_tk_test_render)
    add_test(NAME wui_tk_render COMMAND wui_tk_test_render)

    add_executable(wui_tk_test_render_regression tests/render/regression_test.c)
    target_include_directories(wui_tk_test_render_regression PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${WUI_TK_TEST_THREADS_COMPAT_INC})
    target_link_libraries(wui_tk_test_render_regression PRIVATE wui_tk::render)
    wui_tk_apply_test_flags(wui_tk_test_render_regression)
    foreach(regression_case stale-image nearest-filter atlas-lifetime)
        string(REPLACE "-" "_" regression_name "${regression_case}")
        add_test(NAME wui_tk_render_regression_${regression_name}
            COMMAND wui_tk_test_render_regression ${regression_case})
        set_tests_properties(wui_tk_render_regression_${regression_name} PROPERTIES SKIP_RETURN_CODE 77)
    endforeach()

    if(WUI_TK_ENABLE_CPU_RENDER)
        add_executable(wui_tk_test_render_image_store tests/render/image_store_test.c)
        target_include_directories(wui_tk_test_render_image_store PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${WUI_TK_TEST_THREADS_COMPAT_INC})
        target_link_libraries(wui_tk_test_render_image_store PRIVATE wui_tk::render)
        wui_tk_apply_test_flags(wui_tk_test_render_image_store)
        foreach(image_case cpu-draw gpu-parity nearest-filter update retire gpu-transitions free-function formats)
            string(REPLACE "-" "_" image_name "${image_case}")
            add_test(NAME wui_tk_render_image_store_${image_name}
                COMMAND wui_tk_test_render_image_store ${image_case})
            set_tests_properties(wui_tk_render_image_store_${image_name} PROPERTIES SKIP_RETURN_CODE 77)
        endforeach()
    endif()

    # Pixel-space text run cases select their check by name; GPU cases skip with exit 77 when
    # the cell grid or a Vulkan device is unavailable.
    if(WUI_TK_ENABLE_CPU_RENDER)
        add_executable(wui_tk_test_render_text_run tests/render/text_run_test.c)
        target_include_directories(wui_tk_test_render_text_run PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(wui_tk_test_render_text_run PRIVATE wui_tk::render ${WUI_TK_MATH_LIB})
        wui_tk_apply_test_flags(wui_tk_test_render_text_run)
        foreach(text_run_case cpu-pixels clip damage layout dpr color-lcd atlas-churn atlas-saturation
                atlas-partial-repaint epoch-repaint gpu-build vulkan-parity)
            string(REPLACE "-" "_" text_run_name "${text_run_case}")
            add_test(NAME wui_tk_render_text_run_${text_run_name}
                COMMAND wui_tk_test_render_text_run ${text_run_case})
            set_tests_properties(wui_tk_render_text_run_${text_run_name} PROPERTIES
                SKIP_RETURN_CODE 77 TIMEOUT 60)
        endforeach()

        add_executable(wui_tk_test_render_text_run_alloc tests/render/text_run_alloc_test.c)
        target_include_directories(wui_tk_test_render_text_run_alloc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(wui_tk_test_render_text_run_alloc PRIVATE wui_tk::render)
        wui_tk_apply_test_flags(wui_tk_test_render_text_run_alloc)
        add_test(NAME wui_tk_render_text_run_alloc COMMAND wui_tk_test_render_text_run_alloc)
    endif()

    add_executable(wui_tk_test_render_pixel_scene_gpu tests/render/pixel_scene_gpu_test.c)
    target_include_directories(wui_tk_test_render_pixel_scene_gpu PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(wui_tk_test_render_pixel_scene_gpu PRIVATE wui_tk::render ${WUI_TK_MATH_LIB})
    if(TARGET wui_tk_vk_headers)
        target_link_libraries(wui_tk_test_render_pixel_scene_gpu PRIVATE $<BUILD_INTERFACE:wui_tk_vk_headers>)
    endif()
    wui_tk_apply_test_flags(wui_tk_test_render_pixel_scene_gpu)
    foreach(pixel_case cpu-deep-clips gpu-deep-clips pixel-ops-offscreen gpu-images
                       external-vk-image paths-and-rect-f vvl-steady-state)
        string(REPLACE "-" "_" pixel_name "${pixel_case}")
        add_test(NAME wui_tk_render_pixel_scene_gpu_${pixel_name}
            COMMAND wui_tk_test_render_pixel_scene_gpu ${pixel_case})
        set_tests_properties(wui_tk_render_pixel_scene_gpu_${pixel_name} PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 60)
    endforeach()

    if(WUI_TK_ENABLE_VULKAN AND NOT APPLE)
        add_executable(wui_tk_test_vk_present_policy tests/render/vk_present_policy_test.c)
        target_include_directories(wui_tk_test_vk_present_policy PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(wui_tk_test_vk_present_policy PRIVATE wui_tk::render)
        wui_tk_apply_test_flags(wui_tk_test_vk_present_policy)
        add_test(NAME wui_tk_vk_present_policy COMMAND wui_tk_test_vk_present_policy)

        add_executable(wui_tk_test_vk_timing_ring tests/render/vk_timing_ring_test.c)
        target_include_directories(wui_tk_test_vk_timing_ring PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(wui_tk_test_vk_timing_ring PRIVATE
            wui_tk::render wui_tk::host_common Threads::Threads $<BUILD_INTERFACE:wui_tk_vk_headers>)
        wui_tk_apply_test_flags(wui_tk_test_vk_timing_ring)
        add_test(NAME wui_tk_vk_timing_ring COMMAND wui_tk_test_vk_timing_ring)
        set_tests_properties(wui_tk_vk_timing_ring PROPERTIES TIMEOUT 30)

        if(WUI_TK_ENABLE_CELL_GRID)
            add_executable(wui_tk_test_vk_ubershader tests/render/vk_ubershader_test.c)
            target_include_directories(wui_tk_test_vk_ubershader PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
            target_link_libraries(wui_tk_test_vk_ubershader PRIVATE
                wui_tk::ui wui_tk::render Threads::Threads $<BUILD_INTERFACE:wui_tk_vk_headers>)
            wui_tk_apply_test_flags(wui_tk_test_vk_ubershader)
            add_test(NAME wui_tk_vk_ubershader COMMAND wui_tk_test_vk_ubershader)
            set_tests_properties(wui_tk_vk_ubershader PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
        endif()

        if(WUI_TK_ENABLE_HOST_YASL AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_executable(wui_tk_test_vk_present_live tests/render/vk_present_live_test.c)
            target_include_directories(wui_tk_test_vk_present_live PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
            target_link_libraries(wui_tk_test_vk_present_live PRIVATE
                wui_tk::render wui_tk::host_common wui_tk::host_yasl Threads::Threads $<BUILD_INTERFACE:wui_tk_vk_headers>)
            wui_tk_apply_test_flags(wui_tk_test_vk_present_live)
            add_test(NAME wui_tk_vk_present_live COMMAND wui_tk_test_vk_present_live)
            set_tests_properties(wui_tk_vk_present_live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)

            add_executable(wui_tk_test_vk_loss_live tests/render/vk_loss_live_test.c)
            target_include_directories(wui_tk_test_vk_loss_live PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
            target_link_libraries(wui_tk_test_vk_loss_live PRIVATE
                wui_tk::render wui_tk::host_common wui_tk::host_yasl Threads::Threads $<BUILD_INTERFACE:wui_tk_vk_headers>)
            wui_tk_apply_test_flags(wui_tk_test_vk_loss_live)
            add_test(NAME wui_tk_vk_loss_live COMMAND wui_tk_test_vk_loss_live)
            set_tests_properties(wui_tk_vk_loss_live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
            add_executable(wui_tk_test_vk_pixel_capture_live tests/render/vk_pixel_capture_live_test.c)
            target_include_directories(wui_tk_test_vk_pixel_capture_live PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
            target_link_libraries(wui_tk_test_vk_pixel_capture_live PRIVATE
                wui_tk::render wui_tk::host_yasl Threads::Threads $<BUILD_INTERFACE:wui_tk_vk_headers>)
            wui_tk_apply_test_flags(wui_tk_test_vk_pixel_capture_live)
            add_test(NAME wui_tk_vk_pixel_capture_live COMMAND wui_tk_test_vk_pixel_capture_live)
            set_tests_properties(wui_tk_vk_pixel_capture_live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
        endif()
    endif()

    if(APPLE)
        add_executable(wui_tk_test_metal_external tests/render/test_metal_external.m)
        target_include_directories(wui_tk_test_metal_external PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(wui_tk_test_metal_external PRIVATE wui_tk::render)
        wui_tk_apply_test_flags(wui_tk_test_metal_external)
        add_test(NAME wui_tk_metal_external COMMAND wui_tk_test_metal_external)
        # Makes the runtime report objects autoreleased with no pool in place,
        # which the test's frame loop without a pool checks for.
        set_tests_properties(wui_tk_metal_external PROPERTIES
            ENVIRONMENT "OBJC_DEBUG_MISSING_POOLS=YES")
    endif()

    if(WUI_TK_ENABLE_CPU_RENDER AND NOT WIN32)
        add_executable(wui_tk_test_render_kernels tests/render/kernels_test.c)
        target_include_directories(wui_tk_test_render_kernels PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(wui_tk_test_render_kernels PRIVATE wui_tk::render)
        wui_tk_apply_test_flags(wui_tk_test_render_kernels)
        add_test(NAME wui_tk_render_kernels COMMAND wui_tk_test_render_kernels)
    endif()

    if(WUI_TK_ENABLE_CELL_GRID)
        add_executable(wui_tk_test_render_gpu_build tests/render/gpu_build_test.c)
        target_include_directories(wui_tk_test_render_gpu_build PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(wui_tk_test_render_gpu_build PRIVATE wui_tk::render)
        wui_tk_apply_test_flags(wui_tk_test_render_gpu_build)
        add_test(NAME wui_tk_render_gpu_build COMMAND wui_tk_test_render_gpu_build)

        add_executable(wui_tk_test_grid_api tests/render/grid_api_test.c)
        target_include_directories(wui_tk_test_grid_api PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${WUI_TK_TEST_THREADS_COMPAT_INC})
        target_link_libraries(wui_tk_test_grid_api PRIVATE wui_tk::font Threads::Threads)
        wui_tk_apply_test_flags(wui_tk_test_grid_api)
        add_test(NAME wui_tk_grid_api COMMAND wui_tk_test_grid_api)

        add_executable(wui_tk_test_render_plan_ink tests/render/plan_ink_test.c)
        target_link_libraries(wui_tk_test_render_plan_ink PRIVATE wui_tk::render)
        wui_tk_apply_test_flags(wui_tk_test_render_plan_ink)
        add_test(NAME wui_tk_render_plan_ink COMMAND wui_tk_test_render_plan_ink)
    endif()

    if(WUI_TK_ENABLE_CELL_GRID AND WUI_TK_ENABLE_CPU_RENDER)
        if(NOT WIN32)
            add_executable(wui_tk_test_render_pool tests/render/pool_test.c)
            target_include_directories(wui_tk_test_render_pool PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
            target_link_libraries(wui_tk_test_render_pool PRIVATE wui_tk::render Threads::Threads)
            wui_tk_apply_test_flags(wui_tk_test_render_pool)
            add_test(NAME wui_tk_render_pool COMMAND wui_tk_test_render_pool)
        endif()

        add_executable(wui_tk_test_render_scene tests/render/scene_test.c)
        target_include_directories(wui_tk_test_render_scene PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(wui_tk_test_render_scene PRIVATE wui_tk::render)
        wui_tk_apply_test_flags(wui_tk_test_render_scene)
        add_test(NAME wui_tk_render_scene COMMAND wui_tk_test_render_scene)

        add_executable(wui_tk_test_render_grid_slot tests/render/grid_slot_test.c)
        target_include_directories(wui_tk_test_render_grid_slot PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(wui_tk_test_render_grid_slot PRIVATE wui_tk::render)
        wui_tk_apply_test_flags(wui_tk_test_render_grid_slot)
        add_test(NAME wui_tk_render_grid_slot COMMAND wui_tk_test_render_grid_slot)
        set_tests_properties(wui_tk_render_grid_slot PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
    endif()

    if(WUI_TK_ENABLE_HOST_SDL3)
        add_executable(wui_tk_test_ui tests/ui/test_ui.c)
        target_include_directories(wui_tk_test_ui PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${WUI_TK_TEST_THREADS_COMPAT_INC})
        target_link_libraries(wui_tk_test_ui PRIVATE wui_tk::wui_tk)
        wui_tk_apply_test_flags(wui_tk_test_ui)
        add_test(NAME wui_tk_ui COMMAND wui_tk_test_ui)

        add_executable(wui_tk_test_host_sdl3_surface tests/host_sdl3/surface_dispatch_test.c)
        target_link_libraries(wui_tk_test_host_sdl3_surface PRIVATE wui_tk::host_sdl3 ${WUI_TK_MATH_LIB})
        wui_tk_apply_test_flags(wui_tk_test_host_sdl3_surface)
        add_test(NAME wui_tk_host_sdl3_surface COMMAND wui_tk_test_host_sdl3_surface)
    endif()

    function(wui_tk_add_ui_test name src)
        add_executable(${name} ${src})
        target_link_libraries(${name} PRIVATE wui_tk::ui ${WUI_TK_MATH_LIB} ${CMAKE_DL_LIBS})
        wui_tk_apply_test_flags(${name})
        add_test(NAME ${name} COMMAND ${name})
    endfunction()

    wui_tk_add_ui_test(wui_tk_ui_css_parser tests/ui/css/parser_test.c)
    wui_tk_add_ui_test(wui_tk_ui_css_selector tests/ui/css/selector_test.c)
    wui_tk_add_ui_test(wui_tk_ui_css_lookup tests/ui/css/lookup_test.c)
    wui_tk_add_ui_test(wui_tk_ui_anchor tests/ui/anchor_test.c)
    wui_tk_add_ui_test(wui_tk_ui_drag_event tests/ui/drag_event_test.c)
    wui_tk_add_ui_test(wui_tk_ui_text_select tests/ui/text_select_test.c)
    wui_tk_add_ui_test(wui_tk_ui_text_font tests/ui/text_font_test.c)
    wui_tk_add_ui_test(wui_tk_ui_text_font_alloc tests/ui/text_font_alloc_test.c)
    wui_tk_add_ui_test(wui_tk_ui_widget tests/ui/widget_test.c)
    wui_tk_add_ui_test(wui_tk_ui_custom tests/ui/custom_test.c)
    wui_tk_add_ui_test(wui_tk_ui_box tests/ui/box_test.c)
    wui_tk_add_ui_test(wui_tk_ui_focus tests/ui/focus_test.c)
    wui_tk_add_ui_test(wui_tk_ui_dispatch tests/ui/dispatch_test.c)
    wui_tk_add_ui_test(wui_tk_ui_surface tests/ui/surface_test.c)
    wui_tk_add_ui_test(wui_tk_ui_style_context tests/ui/style_context_test.c)
    wui_tk_add_ui_test(wui_tk_ui_paint tests/ui/paint_test.c)
    wui_tk_add_ui_test(wui_tk_ui_overflow tests/ui/overflow_test.c)
    wui_tk_add_ui_test(wui_tk_ui_overflow_layout tests/ui/overflow_layout_test.c)
    wui_tk_add_ui_test(wui_tk_ui_transition tests/ui/transition_test.c)
    wui_tk_add_ui_test(wui_tk_ui_hover_damage tests/ui/hover_damage_test.c)
    wui_tk_add_ui_test(wui_tk_ui_typed_widgets tests/ui/typed_widgets_test.c)
    wui_tk_add_ui_test(wui_tk_ui_core_contract tests/ui/core_contract_test.c)
    wui_tk_add_ui_test(wui_tk_ui_model_contract tests/ui/model_contract_test.c)
    wui_tk_add_ui_test(wui_tk_ui_acceptance tests/ui/acceptance_test.c)
    wui_tk_add_ui_test(wui_tk_ui_accessibility tests/ui/accessibility_test.c)
    wui_tk_add_ui_test(wui_tk_ui_debug tests/ui/debug_test.c)
    wui_tk_add_ui_test(wui_tk_ui_widgets_controls tests/ui/widgets/controls_test.c)
    wui_tk_add_ui_test(wui_tk_ui_widgets_dropdown tests/ui/widgets/dropdown_test.c)
    wui_tk_add_ui_test(wui_tk_ui_widgets_input tests/ui/widgets/input_test.c)
    wui_tk_add_ui_test(wui_tk_ui_widgets_label tests/ui/widgets/label_test.c)
    wui_tk_add_ui_test(wui_tk_ui_widgets_list tests/ui/widgets/list_test.c)
    wui_tk_add_ui_test(wui_tk_ui_widgets_menu tests/ui/widgets/menu_test.c)
    wui_tk_add_ui_test(wui_tk_ui_widgets_palette tests/ui/widgets/palette_test.c)
    wui_tk_add_ui_test(wui_tk_ui_widgets_scrollview tests/ui/widgets/scrollview_test.c)
    wui_tk_add_ui_test(wui_tk_ui_widgets_toggle tests/ui/widgets/toggle_test.c)
    wui_tk_add_ui_test(wui_tk_ui_tooltip tests/ui/tooltip_test.c)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        wui_tk_add_ui_test(wui_tk_ui_desktop tests/ui/desktop_test.c)
    endif()

    if(UNIX)
        wui_tk_add_ui_test(wui_tk_ui_part_handle tests/ui/part_handle_test.c)
        wui_tk_add_ui_test(wui_tk_ui_look_catalog tests/ui/look_catalog_test.c)
        wui_tk_add_ui_test(wui_tk_ui_view_oom tests/ui/view_oom_test.c)
        # The allocator interposer must not fold its malloc and memset calls into itself.
        target_compile_options(wui_tk_ui_view_oom PRIVATE -fno-builtin-malloc)
        wui_tk_add_ui_test(wui_tk_ui_overflow_alloc tests/ui/overflow_alloc_test.c)
        target_compile_options(wui_tk_ui_overflow_alloc PRIVATE -fno-builtin-malloc)
        wui_tk_add_ui_test(wui_tk_ui_widgets_input_oom tests/ui/widgets/input_oom_test.c)
        wui_tk_add_ui_test(wui_tk_ui_tooltip_alloc tests/ui/tooltip_alloc_test.c)
        target_compile_options(wui_tk_ui_tooltip_alloc PRIVATE -fno-builtin-malloc)
    endif()

    if(WUI_TK_ENABLE_CPU_RENDER)
        add_executable(wui_tk_ui_css_clipping tests/ui/css/clipping_test.c)
        target_link_libraries(wui_tk_ui_css_clipping PRIVATE wui_tk::ui wui_tk::render ${WUI_TK_MATH_LIB})
        wui_tk_apply_test_flags(wui_tk_ui_css_clipping)
        add_test(NAME wui_tk_ui_css_clipping COMMAND wui_tk_ui_css_clipping)
    endif()

    add_test(
        NAME wui_tk_dirgraph_self_test
        COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/dev/dirgraph.py" --self-test
    )
    add_test(
        NAME wui_tk_dirgraph
        COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/dev/dirgraph.py" "${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_executable(wui_tk_test_host_pacer tests/host/pacer_test.c)
    target_include_directories(wui_tk_test_host_pacer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(wui_tk_test_host_pacer PRIVATE wui_tk::host_common Threads::Threads)
    wui_tk_apply_test_flags(wui_tk_test_host_pacer)
    add_test(NAME wui_tk_host_pacer COMMAND wui_tk_test_host_pacer)

    add_executable(wui_tk_test_public_c tests/ffi/test_public_c.c)
    target_link_libraries(wui_tk_test_public_c PRIVATE wui_tk::wui_tk)
    set_target_properties(wui_tk_test_public_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
    wui_tk_apply_test_flags(wui_tk_test_public_c)
    add_test(NAME wui_tk_ffi_public_c COMMAND wui_tk_test_public_c)

    check_language(CXX)
    if(CMAKE_CXX_COMPILER)
        enable_language(CXX)
        add_executable(wui_tk_test_cxx tests/ffi/test_cxx.cpp)
        target_link_libraries(wui_tk_test_cxx PRIVATE wui_tk::wui_tk)
        wui_tk_apply_test_flags(wui_tk_test_cxx)
        add_test(NAME wui_tk_ffi_cxx COMMAND wui_tk_test_cxx)
    endif()

    if(TARGET wui_tk_app)
        add_executable(wui_tk_test_app_nodes tests/app/nodes_test.c)
        target_link_libraries(wui_tk_test_app_nodes PRIVATE wui_tk::app)
        wui_tk_apply_test_flags(wui_tk_test_app_nodes)
        add_test(NAME wui_tk_app_nodes COMMAND wui_tk_test_app_nodes)

        # The scheduling test reads the runner's private test hook in src/app/testing.h and
        # drives the runner with a fake window host, so it requires no display. Apple runners
        # attach no CPU present hook, and the fake host sleeps with nanosleep().
        if(WUI_TK_ENABLE_CPU_RENDER AND NOT WIN32 AND NOT APPLE)
            add_executable(wui_tk_test_app_schedule tests/app/schedule_test.c)
            target_include_directories(wui_tk_test_app_schedule PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
            target_link_libraries(wui_tk_test_app_schedule PRIVATE wui_tk::app)
            wui_tk_apply_test_flags(wui_tk_test_app_schedule)
            add_test(NAME wui_tk_app_schedule COMMAND wui_tk_test_app_schedule)
        endif()

        # The test compiles src/host/yasl/app_window.c with a fake YASL loop, so it requires no
        # display.
        if(WUI_TK_ENABLE_HOST_YASL)
            add_executable(wui_tk_test_app_window_yasl tests/host_yasl/app_window_test.c)
            target_include_directories(wui_tk_test_app_window_yasl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
            target_link_libraries(wui_tk_test_app_window_yasl PRIVATE wui_tk::app ${WUI_TK_HOST_YASL_DEPS})
            wui_tk_apply_test_flags(wui_tk_test_app_window_yasl)
            add_test(NAME wui_tk_app_window_yasl COMMAND wui_tk_test_app_window_yasl)
        endif()

        if(NOT WIN32)
            add_executable(wui_tk_test_app_run tests/app/run_test.c)
            target_include_directories(wui_tk_test_app_run PRIVATE src)
            target_link_libraries(wui_tk_test_app_run PRIVATE wui_tk::app Threads::Threads)
            if(WUI_TK_ENABLE_VULKAN AND WUI_TK_ENABLE_CELL_GRID)
                target_include_directories(wui_tk_test_app_run PRIVATE
                    $<TARGET_PROPERTY:${WUI_TK_VK_TARGET},INTERFACE_INCLUDE_DIRECTORIES>)
            endif()
            if(WUI_TK_ENABLE_HOST_SDL3)
                target_compile_definitions(wui_tk_test_app_run PRIVATE WUI_TK_TEST_HAS_SDL3=1)
                target_link_libraries(wui_tk_test_app_run PRIVATE wui_tk::host_sdl3)
            endif()
            wui_tk_apply_test_flags(wui_tk_test_app_run)

            set(WUI_TK_APP_SURFACES "")
            if(WUI_TK_ENABLE_HOST_YASL)
                list(APPEND WUI_TK_APP_SURFACES yasl)
            endif()
            if(WUI_TK_ENABLE_HOST_SDL3)
                list(APPEND WUI_TK_APP_SURFACES sdl3)
            endif()
            set(WUI_TK_APP_RENDERERS "")
            if(WUI_TK_ENABLE_CPU_RENDER)
                list(APPEND WUI_TK_APP_RENDERERS cpu)
            endif()
            if(APPLE)
                list(APPEND WUI_TK_APP_RENDERERS metal)
            elseif(WUI_TK_ENABLE_VULKAN)
                list(APPEND WUI_TK_APP_RENDERERS vulkan)
            endif()
            foreach(WUI_TK_APP_SURFACE IN LISTS WUI_TK_APP_SURFACES)
                foreach(WUI_TK_APP_RENDERER IN LISTS WUI_TK_APP_RENDERERS)
                    set(WUI_TK_APP_TEST_NAME "wui_tk_app_${WUI_TK_APP_SURFACE}_${WUI_TK_APP_RENDERER}")
                    # Cocoa gives CPU frames no presentation feedback.
                    set(WUI_TK_APP_PRESENTED any)
                    if(WUI_TK_APP_RENDERER STREQUAL "cpu")
                        if(WUI_TK_APP_SURFACE STREQUAL "yasl" AND NOT APPLE)
                            set(WUI_TK_APP_PRESENTED shown)
                        else()
                            set(WUI_TK_APP_PRESENTED none)
                        endif()
                    elseif(WUI_TK_APP_RENDERER STREQUAL "vulkan" AND WIN32)
                        set(WUI_TK_APP_PRESENTED if-supported)
                    elseif(WUI_TK_APP_RENDERER STREQUAL "vulkan" AND NOT APPLE)
                        set(WUI_TK_APP_PRESENTED shown)
                    endif()
                    add_test(NAME "${WUI_TK_APP_TEST_NAME}" COMMAND wui_tk_test_app_run)
                    set_tests_properties("${WUI_TK_APP_TEST_NAME}" PROPERTIES
                        ENVIRONMENT "WUI_TK_SURFACE=${WUI_TK_APP_SURFACE};WUI_TK_RENDERER=${WUI_TK_APP_RENDERER};WUI_TK_TEST_PRESENTED=${WUI_TK_APP_PRESENTED}"
                        RUN_SERIAL TRUE
                        SKIP_RETURN_CODE 77
                        TIMEOUT 15
                    )
                endforeach()
            endforeach()
        endif()
    endif()
endif()

if(WUI_TK_BUILD_EXAMPLES AND TARGET wui_tk_app)
    add_executable(wui_tk_example_counter examples/counter.c)
    target_link_libraries(wui_tk_example_counter PRIVATE wui_tk::app)
    wui_tk_apply_strict_flags(wui_tk_example_counter)

    add_executable(wui_tk_example_widgets examples/widgets_demo.c)
    target_link_libraries(wui_tk_example_widgets PRIVATE wui_tk::app)
    wui_tk_apply_strict_flags(wui_tk_example_widgets)
endif()
