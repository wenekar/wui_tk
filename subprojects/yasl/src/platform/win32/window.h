#ifndef YASL_PRIVATE_WIN32_WINDOW_H
#define YASL_PRIVATE_WIN32_WINDOW_H

#include "common/backend.h"
#include <windows.h>

struct win32_surface {
    struct yasl_surface base;
    HWND hwnd;
    HCURSOR cursor;
    WINDOWPLACEMENT restored;
    LONG_PTR windowed_style;
    HDC canvas;
    HBITMAP bitmap;
    HGDIOBJ original;
    uint32_t *pixels;
    struct yasl_private_vector2i extent;
    bool valid;
    bool tracking;
    bool composing;
    bool active;
    /* The held key is a command, so the character that Windows derives from it is not text. */
    bool command_key;
    WCHAR high_surrogate;
    POINT click;
    DWORD click_ms;
    unsigned click_count;
    enum yasl_private_pointer_button click_button;
    char *preedit;
    int preedit_caret;
};

/* Converts a UTF-8 string into an owned, terminated UTF-16 string. */
WCHAR *win32_wide(const char *text);
/* Converts count UTF-16 units to an owned UTF-8 string. Pass -1 for a terminated string. */
char *win32_utf8(const WCHAR *text, int count);
/* Returns the message result and sets handled when DefWindowProc must be skipped. */
LRESULT win32_input(struct win32_surface *w, UINT message, WPARAM wp, LPARAM lp, bool *handled);
/* Updates the IME composition and candidate windows in client pixels. */
void win32_ime_caret(struct yasl_surface *s, struct yasl_private_rect2i caret);
/* Associates the system input context while the application accepts text. */
bool win32_text_input(struct yasl_surface *s);
/* Transfers a copy of text to the Windows clipboard. */
bool win32_copy(struct yasl_private_display *d, enum yasl_private_selection sel, const char *text);
/* Queues the clipboard result, including empty and unavailable selections. */
bool win32_paste(struct yasl_private_display *d, enum yasl_private_selection sel,
                 struct yasl_surface *target, uint64_t request_id);
/* Queues a file URI list and releases the drop handle. */
void win32_drop_files(struct yasl_surface *s, HANDLE drop);
/* Counts all monitors and fills up to capacity entries in virtual desktop coordinates. */
int win32_monitors(struct yasl_private_display *d, struct yasl_monitor_info *out, int capacity);

/* Releases the device context and the selected bitmap. */
void win32_frame_free(struct win32_surface *w);
/* Acquires a writable ARGB bitmap sized to the current client area. */
bool win32_frame_acquire(struct yasl_surface *s, struct yasl_private_framebuffer *out);
/* Invalidates the preserved contents after an abandoned frame. */
void win32_frame_discard(struct yasl_surface *s);
/* Presents a popup with per-pixel alpha or copies damaged rectangles to a
 * top-level window. Reports ESTALE after a resize. */
bool win32_frame_commit(struct yasl_surface *s, const struct yasl_private_framebuffer *fb,
                        const struct yasl_private_damage_list *damage);
/* Copies the most recent committed pixels when capacity permits. */
bool win32_read_pixels(struct yasl_surface *s, uint32_t *out, size_t capacity,
                       struct yasl_private_vector2i *size);
/* Restores exposed pixels or requests an application repaint. */
void win32_paint(struct win32_surface *w);

#endif
