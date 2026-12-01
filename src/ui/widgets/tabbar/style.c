/* Tabbar interned CSS sub-part style lookups. */

#include "ui/widgets/tabbar/internal.h"

static tb_parts parts;

const tb_parts *tb_part(void) {
    uint32_t epoch = wui_tk_part_epoch();
    if (parts.epoch == epoch) {
        return &parts;
    }
    parts.epoch = epoch;
    parts.bar = wui_tk_part_intern("tab-bar");
    parts.tab = wui_tk_part_intern("tab");
    parts.tab_active = wui_tk_part_intern("tab active");
    parts.tab_drop = wui_tk_part_intern("tab drop-preview");
    parts.drop_mark = wui_tk_part_intern("tab-drop-mark");
    parts.tab_close = wui_tk_part_intern("tab-close");
    parts.tab_new = wui_tk_part_intern("tab-new");
    parts.tab_sep = wui_tk_part_intern("tab-separator");
    parts.tab_preview = wui_tk_part_intern("tab-preview");
    return &parts;
}

wui_tk_css_style tb_style(
    const wui_tk_tabbar *tb,
    wui_tk_part_id part,
    unsigned pseudo) {
    return wui_tk_widget_part(&tb->widget, part, pseudo);
}

const wui_tk_css_style *tb_style_ptr(
    const wui_tk_tabbar *tb,
    wui_tk_part_id part,
    unsigned pseudo,
    wui_tk_css_style *fallback) {
    return wui_tk_widget_part_ref(&tb->widget, part, pseudo, fallback);
}

int32_t tb_css_height(const wui_tk_tabbar *tb) {
    if (!tb) {
        return 0;
    }
    wui_tk_css_style bar_fb;
    const wui_tk_css_style *bar = tb_style_ptr(tb, tb_part()->bar, WUI_TK_CSS_PSEUDO_NONE, &bar_fb);
    return wui_tk_css_ctx_size(tb_ctx(tb), bar->height, 0.0f);
}
