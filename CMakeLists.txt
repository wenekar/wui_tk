cmake_minimum_required(VERSION 3.22)

project(wui_tk VERSION 0.0.2 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CMakeDependentOption)
include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

if(APPLE)
    enable_language(OBJC)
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
option(WUI_TK_ENABLE_JSON "Enable yyjson look-pack and view JSON support" ON)
option(WUI_TK_ENABLE_ACCESSIBILITY "Enable AccessKit accessibility integration" OFF)
option(WUI_TK_BUILD_TESTS "Build and register unit and FFI tests" OFF)
set(WUI_TK_FONT_BACKEND "auto" CACHE STRING "Font backend: auto, freetype, coretext, or directwrite")
set_property(CACHE WUI_TK_FONT_BACKEND PROPERTY STRINGS auto freetype coretext directwrite)

if(WUI_TK_FONT_BACKEND STREQUAL "auto")
    set(WUI_TK_FONT_BACKEND_RESOLVED "${WUI_TK_DEFAULT_FONT_BACKEND}")
else()
    set(WUI_TK_FONT_BACKEND_RESOLVED "${WUI_TK_FONT_BACKEND}")
endif()

find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# Strict warning flags helper (build-local only).
function(wui_tk_apply_strict_flags target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Werror
            $<$<COMPILE_LANGUAGE:C>:-Werror=implicit-function-declaration>
            -Werror=return-type
        )
    endif()
endfunction()

# Public feature defines propagated to targets and consumers.
set(WUI_TK_PUBLIC_DEFINES "")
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

set(WUI_TK_HAVE_JSON FALSE)
set(WUI_TK_JSON_TARGET "")
if(WUI_TK_ENABLE_JSON)
    find_package(yyjson QUIET)
    if(TARGET yyjson::yyjson)
        set(WUI_TK_HAVE_JSON TRUE)
        set(WUI_TK_JSON_TARGET yyjson::yyjson)
    elseif(PkgConfig_FOUND)
        pkg_check_modules(WUI_TK_YYJSON QUIET IMPORTED_TARGET yyjson>=0.12.0)
        if(TARGET PkgConfig::WUI_TK_YYJSON)
            set(WUI_TK_HAVE_JSON TRUE)
            set(WUI_TK_JSON_TARGET PkgConfig::WUI_TK_YYJSON)
        endif()
    endif()
    if(NOT WUI_TK_HAVE_JSON)
        message(FATAL_ERROR "WUI_TK_ENABLE_JSON is ON but yyjson was not found")
    endif()
    list(APPEND WUI_TK_PUBLIC_DEFINES WUI_TK_ENABLE_JSON=1)
endif()

# Math library on Unix.
set(WUI_TK_MATH_LIB "")
if(UNIX)
    find_library(WUI_TK_M_LIBRARY m)
    if(WUI_TK_M_LIBRARY)
        set(WUI_TK_MATH_LIB "${WUI_TK_M_LIBRARY}")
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
add_library(wui_tk_base STATIC
    src/base/arena.c
    src/base/color.c
    src/base/damage.c
    src/base/handle.c
    src/base/hash.c
    src/base/png.c
    src/base/str.c
    src/base/time.c
    src/base/unicode/scan.c
    src/base/unicode/uax29.c
    src/base/version.c
)
add_library(wui_tk::base ALIAS wui_tk_base)
set_source_files_properties(src/base/time.c PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE)
target_include_directories(wui_tk_base
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_definitions(wui_tk_base PUBLIC ${WUI_TK_PUBLIC_DEFINES})
target_link_libraries(wui_tk_base PUBLIC ${WUI_TK_MATH_LIB})
wui_tk_apply_strict_flags(wui_tk_base)

# ---------------------------------------------------------------------------
# 2. scene module
# ---------------------------------------------------------------------------
add_library(wui_tk_scene STATIC
    src/scene/anim.c
    src/scene/palette.c
    src/scene/scene.c
    src/scene/shadow.c
)
add_library(wui_tk::scene ALIAS wui_tk_scene)
target_include_directories(wui_tk_scene
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(wui_tk_scene PUBLIC wui_tk::base ${WUI_TK_MATH_LIB})
wui_tk_apply_strict_flags(wui_tk_scene)

# ---------------------------------------------------------------------------
# 3. font module
# ---------------------------------------------------------------------------
set(WUI_TK_FONT_SOURCES
    src/font/atlas.c
    src/font/font.c
    src/font/grid_cache.c
)
set(WUI_TK_FONT_DEPS Threads::Threads ${WUI_TK_MATH_LIB})
set(WUI_TK_FONT_DEFINES "")

if(WUI_TK_FONT_BACKEND_RESOLVED STREQUAL "coretext")
    if(NOT APPLE)
        message(FATAL_ERROR "CoreText font backend requires macOS")
    endif()
    list(APPEND WUI_TK_FONT_SOURCES src/font/backend_coretext.m)
    list(APPEND WUI_TK_FONT_DEFINES WUI_TK_USE_CORETEXT=1)
    find_package(harfbuzz QUIET)
    if(TARGET harfbuzz::harfbuzz)
        list(APPEND WUI_TK_FONT_DEPS harfbuzz::harfbuzz)
    elseif(PkgConfig_FOUND)
        pkg_check_modules(WUI_TK_HB REQUIRED IMPORTED_TARGET harfbuzz>=7.0.0)
        list(APPEND WUI_TK_FONT_DEPS PkgConfig::WUI_TK_HB)
    endif()
    list(APPEND WUI_TK_FONT_DEPS "-framework CoreText" "-framework CoreGraphics" "-framework CoreFoundation" "-framework Foundation")
elseif(WUI_TK_FONT_BACKEND_RESOLVED STREQUAL "directwrite")
    if(NOT WIN32)
        message(FATAL_ERROR "DirectWrite font backend requires Windows")
    endif()
    list(APPEND WUI_TK_FONT_SOURCES src/font/backend_dwrite.c)
    list(APPEND WUI_TK_FONT_DEFINES WUI_TK_USE_DIRECTWRITE=1)
    list(APPEND WUI_TK_FONT_DEPS dwrite)
else()
    list(APPEND WUI_TK_FONT_SOURCES src/font/backend_ft.c)
    set_source_files_properties(src/font/backend_ft.c PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE)
    find_package(Freetype QUIET)
    if(TARGET Freetype::Freetype)
        list(APPEND WUI_TK_FONT_DEPS Freetype::Freetype)
    elseif(PkgConfig_FOUND)
        pkg_check_modules(WUI_TK_FT REQUIRED IMPORTED_TARGET freetype2)
        list(APPEND WUI_TK_FONT_DEPS PkgConfig::WUI_TK_FT)
    else()
        message(FATAL_ERROR "Freetype was not found")
    endif()

    find_package(harfbuzz QUIET)
    if(TARGET harfbuzz::harfbuzz)
        list(APPEND WUI_TK_FONT_DEPS harfbuzz::harfbuzz)
    elseif(PkgConfig_FOUND)
        pkg_check_modules(WUI_TK_HB REQUIRED IMPORTED_TARGET harfbuzz>=7.0.0)
        list(APPEND WUI_TK_FONT_DEPS PkgConfig::WUI_TK_HB)
    else()
        message(FATAL_ERROR "HarfBuzz was not found")
    endif()

    if(WUI_TK_DL_LIB)
        list(APPEND WUI_TK_FONT_DEPS ${WUI_TK_DL_LIB})
    endif()
endif()

add_library(wui_tk_font STATIC ${WUI_TK_FONT_SOURCES})
add_library(wui_tk::font ALIAS wui_tk_font)
target_include_directories(wui_tk_font
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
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
    src/render/frame_wait.c
    src/render/render.c
    src/render/ui_texture.c
)
set_source_files_properties(src/render/frame_wait.c PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE)
set(WUI_TK_RENDER_DEPS Threads::Threads ${WUI_TK_MATH_LIB})
set(WUI_TK_RENDER_PRIVATE_INCLUDES "")

if(WUI_TK_ENABLE_CPU_RENDER)
    list(APPEND WUI_TK_RENDER_SOURCES
        src/render/cpu/isa.c
        src/render/cpu/kernels.c
        src/render/cpu/pair_lut.c
        src/render/cpu/scene_paint.c
        src/render/cpu/srgb_tables.c
    )
endif()

if(WUI_TK_ENABLE_CELL_GRID)
    list(APPEND WUI_TK_RENDER_SOURCES
        src/render/grid/plan.c
        src/render/grid/scratch.c
        src/render/grid/surface.c
    )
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
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_metal.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/render/gpu/metal/shaders.metal"
        COMMENT "Embedding Metal shader source"
        VERBATIM
    )
    list(APPEND WUI_TK_RENDER_SOURCES "${WUI_TK_METAL_HDR}" src/render/gpu/metal/render.m)
    list(APPEND WUI_TK_RENDER_PRIVATE_INCLUDES "${CMAKE_CURRENT_BINARY_DIR}/generated")
    list(APPEND WUI_TK_RENDER_DEPS "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework CoreGraphics")
elseif(WUI_TK_ENABLE_VULKAN)
    find_package(VulkanHeaders CONFIG QUIET)
    if(TARGET Vulkan::Headers)
        set(WUI_TK_VK_TARGET Vulkan::Headers)
    else()
        find_package(Vulkan QUIET)
        if(TARGET Vulkan::Headers)
            set(WUI_TK_VK_TARGET Vulkan::Headers)
        elseif(TARGET Vulkan::Vulkan)
            set(WUI_TK_VK_TARGET Vulkan::Vulkan)
        elseif(PkgConfig_FOUND)
            pkg_check_modules(WUI_TK_VK REQUIRED IMPORTED_TARGET vulkan>=1.3.0)
            set(WUI_TK_VK_TARGET PkgConfig::WUI_TK_VK)
        else()
            message(FATAL_ERROR "WUI_TK_ENABLE_VULKAN is ON but Vulkan headers were not found")
        endif()
    endif()

    find_program(WUI_TK_GLSLC_EXECUTABLE NAMES glslc HINTS "$ENV{VULKAN_SDK}/bin" REQUIRED)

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
    list(APPEND WUI_TK_RENDER_SOURCES
        "${WUI_TK_SPV_HDR}"
        src/render/gpu/vulkan/device.c
        src/render/gpu/vulkan/frame.c
        src/render/gpu/vulkan/swapchain.c
    )
    list(APPEND WUI_TK_RENDER_PRIVATE_INCLUDES "${CMAKE_CURRENT_BINARY_DIR}/generated")
    # Header-only Vulkan dependency (device.c loads libvulkan dynamically via dlopen/LoadLibrary).
    add_library(wui_tk_vk_headers INTERFACE)
    target_include_directories(wui_tk_vk_headers INTERFACE
        $<TARGET_PROPERTY:${WUI_TK_VK_TARGET},INTERFACE_INCLUDE_DIRECTORIES>
    )
    list(APPEND WUI_TK_RENDER_DEPS wui_tk_vk_headers ${WUI_TK_DL_LIB})
else()
    list(APPEND WUI_TK_RENDER_SOURCES src/render/gpu/none.c)
endif()

add_library(wui_tk_render STATIC ${WUI_TK_RENDER_SOURCES})
add_library(wui_tk::render ALIAS wui_tk_render)
target_include_directories(wui_tk_render
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${WUI_TK_RENDER_PRIVATE_INCLUDES}
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(wui_tk_render PUBLIC wui_tk::font wui_tk::scene wui_tk::base ${WUI_TK_RENDER_DEPS})
wui_tk_apply_strict_flags(wui_tk_render)

# ---------------------------------------------------------------------------
# 5. ui module
# ---------------------------------------------------------------------------
add_library(wui_tk_ui STATIC
    src/ui/audit.c
    src/ui/chrome.c
    src/ui/css.c
    src/ui/describe.c
    src/ui/imm_context.c
    src/ui/imm_slice.c
    src/ui/imm_widgets.c
    src/ui/layout.c
    src/ui/look.c
    src/ui/paint_controls.c
    src/ui/script.c
    src/ui/style_context.c
    src/ui/surface.c
    src/ui/widget.c
)
add_library(wui_tk::ui ALIAS wui_tk_ui)
set_source_files_properties(src/ui/script.c PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE)
target_include_directories(wui_tk_ui
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
set(WUI_TK_UI_DEPS ${WUI_TK_MATH_LIB})
if(WUI_TK_HAVE_JSON)
    list(APPEND WUI_TK_UI_DEPS ${WUI_TK_JSON_TARGET})
endif()
target_link_libraries(wui_tk_ui PUBLIC wui_tk::font wui_tk::scene wui_tk::base ${WUI_TK_UI_DEPS})
wui_tk_apply_strict_flags(wui_tk_ui)

# ---------------------------------------------------------------------------
# 6. host_sdl3 and host_yasl modules
# ---------------------------------------------------------------------------
set(WUI_TK_UMBRELLA_DEPS wui_tk::ui wui_tk::render wui_tk::font wui_tk::scene wui_tk::base)

if(WUI_TK_ENABLE_HOST_SDL3)
    find_package(SDL3 QUIET)
    if(TARGET SDL3::SDL3)
        set(WUI_TK_SDL3_TARGET SDL3::SDL3)
    elseif(PkgConfig_FOUND)
        pkg_check_modules(WUI_TK_SDL3 REQUIRED IMPORTED_TARGET sdl3)
        set(WUI_TK_SDL3_TARGET PkgConfig::WUI_TK_SDL3)
    else()
        message(FATAL_ERROR "WUI_TK_ENABLE_HOST_SDL3 is ON but SDL3 was not found")
    endif()

    add_library(wui_tk_host_sdl3 STATIC
        src/host/sdl3/chrome_sdl3.c
        src/host/sdl3/dialog_sdl3.c
        src/host/sdl3/host_sdl3.c
        src/host/sdl3/wayland_resize.c
    )
    add_library(wui_tk::host_sdl3 ALIAS wui_tk_host_sdl3)
    target_include_directories(wui_tk_host_sdl3
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    set(WUI_TK_HOST_SDL3_EXTRA "")
    if(TARGET wui_tk_vk_headers)
        list(APPEND WUI_TK_HOST_SDL3_EXTRA wui_tk_vk_headers)
    endif()
    target_link_libraries(wui_tk_host_sdl3
        PUBLIC ${WUI_TK_UMBRELLA_DEPS} ${WUI_TK_SDL3_TARGET} ${WUI_TK_HOST_SDL3_EXTRA}
    )
    wui_tk_apply_strict_flags(wui_tk_host_sdl3)
    list(APPEND WUI_TK_UMBRELLA_DEPS wui_tk::host_sdl3)
endif()

# host_yasl compiles as a full YASL adapter when WUI_TK_ENABLE_HOST_YASL=ON
# or as a lightweight WUI_TK_ERR_UNSUPPORTED stub when OFF.
add_library(wui_tk_host_yasl STATIC src/host/yasl/host_yasl.c)
add_library(wui_tk::host_yasl ALIAS wui_tk_host_yasl)
target_include_directories(wui_tk_host_yasl
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
set(WUI_TK_HOST_YASL_DEPS "")
if(WUI_TK_ENABLE_HOST_YASL)
    if(PkgConfig_FOUND)
        pkg_check_modules(WUI_TK_YASL REQUIRED IMPORTED_TARGET yasl)
        list(APPEND WUI_TK_HOST_YASL_DEPS PkgConfig::WUI_TK_YASL)
    else()
        find_package(yasl REQUIRED)
        list(APPEND WUI_TK_HOST_YASL_DEPS yasl::yasl)
    endif()
endif()
target_link_libraries(wui_tk_host_yasl
    PUBLIC ${WUI_TK_UMBRELLA_DEPS} ${WUI_TK_HOST_YASL_DEPS}
)
wui_tk_apply_strict_flags(wui_tk_host_yasl)
list(APPEND WUI_TK_UMBRELLA_DEPS wui_tk::host_yasl)

# ---------------------------------------------------------------------------
# 7. Umbrella target wui_tk::wui_tk
# ---------------------------------------------------------------------------
add_library(wui_tk INTERFACE)
add_library(wui_tk::wui_tk ALIAS wui_tk)
target_link_libraries(wui_tk INTERFACE ${WUI_TK_UMBRELLA_DEPS})

# ---------------------------------------------------------------------------
# 8. Install & CMake package config
# ---------------------------------------------------------------------------
install(DIRECTORY include/wui_tk DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")

set(WUI_TK_EXPORT_TARGETS wui_tk wui_tk_base wui_tk_scene wui_tk_font wui_tk_render wui_tk_ui wui_tk_host_yasl)
if(TARGET wui_tk_host_sdl3)
    list(APPEND WUI_TK_EXPORT_TARGETS wui_tk_host_sdl3)
endif()
if(TARGET wui_tk_vk_headers)
    list(APPEND WUI_TK_EXPORT_TARGETS wui_tk_vk_headers)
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

# ---------------------------------------------------------------------------
# 9. Tests
# ---------------------------------------------------------------------------
if(WUI_TK_BUILD_TESTS)
    enable_testing()

    add_executable(wui_tk_test_core tests/core/test_core.c)
    target_include_directories(wui_tk_test_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(wui_tk_test_core PRIVATE wui_tk::base)
    wui_tk_apply_strict_flags(wui_tk_test_core)
    add_test(NAME wui_tk_core COMMAND wui_tk_test_core)

    add_executable(wui_tk_test_scene tests/scene/test_scene.c)
    target_include_directories(wui_tk_test_scene PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(wui_tk_test_scene PRIVATE wui_tk::scene)
    wui_tk_apply_strict_flags(wui_tk_test_scene)
    add_test(NAME wui_tk_scene COMMAND wui_tk_test_scene)

    add_executable(wui_tk_test_font tests/font/test_font.c)
    target_include_directories(wui_tk_test_font PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(wui_tk_test_font PRIVATE wui_tk::font)
    wui_tk_apply_strict_flags(wui_tk_test_font)
    add_test(NAME wui_tk_font COMMAND wui_tk_test_font)

    add_executable(wui_tk_test_render tests/render/test_render.c)
    target_include_directories(wui_tk_test_render PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(wui_tk_test_render PRIVATE wui_tk::render)
    wui_tk_apply_strict_flags(wui_tk_test_render)
    add_test(NAME wui_tk_render COMMAND wui_tk_test_render)

    add_executable(wui_tk_test_ui tests/ui/test_ui.c)
    target_include_directories(wui_tk_test_ui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(wui_tk_test_ui PRIVATE wui_tk::wui_tk)
    wui_tk_apply_strict_flags(wui_tk_test_ui)
    add_test(NAME wui_tk_ui COMMAND wui_tk_test_ui)

    add_executable(wui_tk_test_cxx tests/ffi/test_cxx.cpp)
    target_link_libraries(wui_tk_test_cxx PRIVATE wui_tk::wui_tk)
    wui_tk_apply_strict_flags(wui_tk_test_cxx)
    add_test(NAME wui_tk_ffi_cxx COMMAND wui_tk_test_cxx)
endif()
