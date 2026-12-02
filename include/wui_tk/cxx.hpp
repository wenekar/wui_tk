/* Umbrella C++20 header-only ergonomics wrapper over the pure C17 wui_tk ABI. */

#ifndef WUI_TK_CXX_HPP
#define WUI_TK_CXX_HPP

#include "wui_tk/cxx/base.hpp"
#include "wui_tk/cxx/render.hpp"
#include "wui_tk/cxx/scene.hpp"
#include "wui_tk/cxx/ui.hpp"

#if defined(WUI_TK_ENABLE_SDL3) && WUI_TK_ENABLE_SDL3
#  if defined(__has_include)
#    if __has_include("wui_tk/host_sdl3.h") && __has_include("wui_tk/dialog.h")
#      include "wui_tk/cxx/sdl3.hpp"
#    endif
#  endif
#endif

#include "wui_tk/cxx/imm_dsl.hpp"

#endif /* WUI_TK_CXX_HPP */
