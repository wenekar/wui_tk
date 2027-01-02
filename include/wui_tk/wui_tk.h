/* Umbrella C11/C17/C++20 public header for wui_tk core, scene, UI, and audits. */

#ifndef WUI_TK_H
#define WUI_TK_H

#include "wui_tk/version.h"
#include "wui_tk/types.h"
#include "wui_tk/str.h"
#include "wui_tk/color.h"
#include "wui_tk/geom.h"
#include "wui_tk/arena.h"
#include "wui_tk/handle.h"
#include "wui_tk/damage.h"
#include "wui_tk/png.h"
#include "wui_tk/unicode.h"
#include "wui_tk/platform.h"
#include "wui_tk/session.h"
#include "wui_tk/file_dialog.h"
#include "wui_tk/input.h"
#include "wui_tk/palette.h"
#include "wui_tk/anim.h"
#include "wui_tk/scene.h"

#if defined(__has_include)
#  if __has_include("wui_tk/font.h")
#    include "wui_tk/font.h"
#  endif
#  if __has_include("wui_tk/cell_font.h")
#    include "wui_tk/cell_font.h"
#  endif
#  if __has_include("wui_tk/icons.h")
#    include "wui_tk/icons.h"
#  endif
#  if __has_include("wui_tk/gpu.h")
#    include "wui_tk/gpu.h"
#  endif
#  if __has_include("wui_tk/render.h")
#    include "wui_tk/render.h"
#  endif
#endif

#include "wui_tk/accessibility.h"
#include "wui_tk/ui.h"
#include "wui_tk/css.h"
#include "wui_tk/desktop.h"
#include "wui_tk/look.h"
#include "wui_tk/view.h"
#include "wui_tk/custom.h"
#include "wui_tk/widgets.h"
#include "wui_tk/chrome.h"
#include "wui_tk/audit.h"
#include "wui_tk/script.h"

#endif /* WUI_TK_H */
