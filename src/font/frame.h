#ifndef WUI_TK_FONT_FRAME_H
#define WUI_TK_FONT_FRAME_H

/* Prepares the shared font system before any text is measured. The main thread creates
 * the system if needed, applies positive dpr, and discards stale fallback placeholders. */
void wui_tk_font_shared_begin_frame(float dpr);

#endif
