/* Internal scene batch helpers shared across wui_tk subsystems. */

#ifndef WUI_TK_SCENE_INTERNAL_H
#define WUI_TK_SCENE_INTERNAL_H

#include "wui_tk/scene.h"

#ifdef __cplusplus
extern "C" {
#endif

wui_tk_status wui_tk_scene_add_instances(
    wui_tk_scene *scene,
    const wui_tk_instance *instances,
    uint32_t count);

wui_tk_status wui_tk_slice_add_instances(
    wui_tk_slice *slice,
    const wui_tk_instance *instances,
    uint32_t count);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_SCENE_INTERNAL_H */
