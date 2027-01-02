#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "common/backend.h"
#include "common/input.h"
#include "common/keyboard.h"
#include "common/scale.h"
#include "keymap.h"
#include "common/utf8.h"
#include "common/timing.h"
#include "platform/freedesktop/dbus.h"
#include "platform/linux/egl.h"
#include "platform/linux/xkb_compose.h"
#include "present.h"

#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
/* Xlibint.h supplies the request-building macros (LockDisplay, UnlockDisplay, SyncHandle,
 * XAllocID) and the wire event/reply types that Present and XFixes require; those macros do
 * not reference libX11 symbols. presenttokens.h contains only constants. */
#include <X11/Xlibint.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/presenttokens.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#if YASL_HAS_XRANDR
#include <X11/extensions/Xrandr.h>
#endif
#include <xkbcommon/xkbcommon.h>

#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>

struct x11_dl_entry {
    const char *name;
    size_t offset;
};

static bool dl_load_table(const char *soname, void **handle_out, void *base,
                          const struct x11_dl_entry *entries, size_t count)
{
    void *h = dlopen(soname, RTLD_LAZY | RTLD_LOCAL);
    if (!h)
        return false;
    for (size_t i = 0; i < count; i++) {
        void *sym = dlsym(h, entries[i].name);
        if (!sym) {
            dlclose(h);
            return false;
        }
        memcpy((char *)base + entries[i].offset, &sym, sizeof(sym));
    }
    *handle_out = h;
    return true;
}

#define X11_LIB_SYMS(X) \
    X(XChangeProperty) \
    X(XCloseDisplay) \
    X(XCloseIM) \
    X(XConvertSelection) \
    X(XCopyArea) \
    X(XCreateBitmapFromData) \
    X(XCreateColormap) \
    X(XCreateFontCursor) \
    X(XCreateGC) \
    X(XCreateIC) \
    X(XCreateImage) \
    X(XCreatePixmap) \
    X(XCreatePixmapCursor) \
    X(XCreateSimpleWindow) \
    X(XCreateWindow) \
    X(XDefineCursor) \
    X(XDeleteProperty) \
    X(XDestroyIC) \
    X(XDestroyWindow) \
    X(XESetWireToEvent) \
    X(XEventsQueued) \
    X(XFilterEvent) \
    X(XFlush) \
    X(XFree) \
    X(XFreeColormap) \
    X(XFreeCursor) \
    X(XFreeEventData) \
    X(XFreeGC) \
    X(XFreePixmap) \
    X(XGetAtomName) \
    X(XGetDefault) \
    X(XGetEventData) \
    X(XGetSelectionOwner) \
    X(XGetVisualInfo) \
    X(XGetWindowProperty) \
    X(XGrabPointer) \
    X(XIconifyWindow) \
    X(XInitThreads) \
    X(XInternAtom) \
    X(XLookupKeysym) \
    X(XLookupString) \
    X(XMapRaised) \
    X(XMapWindow) \
    X(XMatchVisualInfo) \
    X(XMaxRequestSize) \
    X(XMoveResizeWindow) \
    X(XMoveWindow) \
    X(XNextEvent) \
    X(XOpenDisplay) \
    X(XOpenIM) \
    X(XPeekEvent) \
    X(XPending) \
    X(XPutImage) \
    X(XQueryExtension) \
    X(XQueryPointer) \
    X(XRefreshKeyboardMapping) \
    X(XResizeWindow) \
    X(XSelectInput) \
    X(XSendEvent) \
    X(XSetClassHint) \
    X(XSetErrorHandler) \
    X(XSetICFocus) \
    X(XSetICValues) \
    X(XSetIOErrorExitHandler) \
    X(XSetIOErrorHandler) \
    X(XSetSelectionOwner) \
    X(XSetWMNormalHints) \
    X(XSetWMProtocols) \
    X(XSetWindowBackgroundPixmap) \
    X(XStoreName) \
    X(XSync) \
    X(XTranslateCoordinates) \
    X(XUngrabPointer) \
    X(XUnsetICFocus) \
    X(XVaCreateNestedList) \
    X(XkbFreeKeyboard) \
    X(XkbGetMap) \
    X(XkbGetNames) \
    X(XkbKeycodeToKeysym) \
    X(XkbLookupKeySym) \
    X(XkbRefreshKeyboardMapping) \
    X(XkbQueryExtension) \
    X(XkbSelectEvents) \
    X(Xutf8LookupString) \
    X(_XGetRequest) \
    X(_XReply) \
    X(_XSetLastRequestRead)

#define XI_LIB_SYMS(X) \
    X(XIFreeDeviceInfo) \
    X(XIGetClientPointer) \
    X(XIGetProperty) \
    X(XIGrabDevice) \
    X(XIQueryDevice) \
    X(XIQueryVersion) \
    X(XISelectEvents) \
    X(XIUngrabDevice)

#define XEXT_LIB_SYMS(X) \
    X(XShmAttach) \
    X(XShmCreateImage) \
    X(XShmCreatePixmap) \
    X(XShmDetach) \
    X(XShmPutImage) \
    X(XShmQueryExtension) \
    X(XShmQueryVersion)

#if YASL_HAS_XRANDR
#define XRANDR_LIB_SYMS(X) \
    X(XRRFreeCrtcInfo) \
    X(XRRFreeMonitors) \
    X(XRRFreeOutputInfo) \
    X(XRRFreeScreenResources) \
    X(XRRGetCrtcInfo) \
    X(XRRGetMonitors) \
    X(XRRGetOutputInfo) \
    X(XRRGetOutputPrimary) \
    X(XRRGetScreenResourcesCurrent) \
    X(XRRQueryExtension) \
    X(XRRSelectInput) \
    X(XRRUpdateConfiguration)
#endif

struct x11_dl_table {
    bool ready;
    bool xi_ready;
    bool xext_ready;
    bool xrandr_ready;
#define X11_FIELD(sym) __typeof__(sym) *fn_##sym;
    X11_LIB_SYMS(X11_FIELD)
    XI_LIB_SYMS(X11_FIELD)
    XEXT_LIB_SYMS(X11_FIELD)
#if YASL_HAS_XRANDR
    XRANDR_LIB_SYMS(X11_FIELD)
#endif
#undef X11_FIELD
};

static struct x11_dl_table x11_dl;
static pthread_mutex_t x11_dl_mutex = PTHREAD_MUTEX_INITIALIZER;

static bool x11_load_syms(void)
{
    if (__atomic_load_n(&x11_dl.ready, __ATOMIC_ACQUIRE))
        return true;
    pthread_mutex_lock(&x11_dl_mutex);
    if (x11_dl.ready) {
        pthread_mutex_unlock(&x11_dl_mutex);
        return true;
    }
#define X11_ENTRY(sym) { #sym, offsetof(struct x11_dl_table, fn_##sym) },
    static const struct x11_dl_entry x11_entries[] = { X11_LIB_SYMS(X11_ENTRY) };
    static const struct x11_dl_entry xi_entries[] = { XI_LIB_SYMS(X11_ENTRY) };
    static const struct x11_dl_entry xext_entries[] = { XEXT_LIB_SYMS(X11_ENTRY) };
#if YASL_HAS_XRANDR
    static const struct x11_dl_entry xrandr_entries[] = { XRANDR_LIB_SYMS(X11_ENTRY) };
#endif
#undef X11_ENTRY

    void *x11_handle = NULL;
    if (!dl_load_table("libX11.so.6", &x11_handle, &x11_dl,
                       x11_entries, sizeof(x11_entries) / sizeof(x11_entries[0]))) {
        memset(&x11_dl, 0, sizeof(x11_dl));
        pthread_mutex_unlock(&x11_dl_mutex);
        return false;
    }
    void *xi_handle = NULL;
    x11_dl.xi_ready = dl_load_table("libXi.so.6", &xi_handle, &x11_dl,
                                    xi_entries, sizeof(xi_entries) / sizeof(xi_entries[0]));
    void *xext_handle = NULL;
    x11_dl.xext_ready = dl_load_table("libXext.so.6", &xext_handle, &x11_dl,
                                      xext_entries, sizeof(xext_entries) / sizeof(xext_entries[0]));
#if YASL_HAS_XRANDR
    void *xrandr_handle = NULL;
    x11_dl.xrandr_ready = dl_load_table("libXrandr.so.2", &xrandr_handle, &x11_dl,
                                        xrandr_entries, sizeof(xrandr_entries) / sizeof(xrandr_entries[0]));
#endif
    __atomic_store_n(&x11_dl.ready, true, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&x11_dl_mutex);
    return true;
}

#ifndef likely
#define likely(x)   __builtin_expect(!!(x), 1)
#endif
#ifndef unlikely
#define unlikely(x) __builtin_expect(!!(x), 0)
#endif

static inline const struct x11_dl_table *x11_syms(void)
{
    if (unlikely(!__atomic_load_n(&x11_dl.ready, __ATOMIC_ACQUIRE)))
        x11_load_syms();
    return &x11_dl;
}

#ifndef XChangeProperty
#define XChangeProperty (x11_syms()->fn_XChangeProperty)
#endif
#ifndef XCloseDisplay
#define XCloseDisplay (x11_syms()->fn_XCloseDisplay)
#endif
#ifndef XCloseIM
#define XCloseIM (x11_syms()->fn_XCloseIM)
#endif
#ifndef XConvertSelection
#define XConvertSelection (x11_syms()->fn_XConvertSelection)
#endif
#ifndef XCopyArea
#define XCopyArea (x11_syms()->fn_XCopyArea)
#endif
#ifndef XCreateBitmapFromData
#define XCreateBitmapFromData (x11_syms()->fn_XCreateBitmapFromData)
#endif
#ifndef XCreateColormap
#define XCreateColormap (x11_syms()->fn_XCreateColormap)
#endif
#ifndef XCreateFontCursor
#define XCreateFontCursor (x11_syms()->fn_XCreateFontCursor)
#endif
#ifndef XCreateGC
#define XCreateGC (x11_syms()->fn_XCreateGC)
#endif
#ifndef XCreateIC
#define XCreateIC (x11_syms()->fn_XCreateIC)
#endif
#ifndef XCreateImage
#define XCreateImage (x11_syms()->fn_XCreateImage)
#endif
#ifndef XCreatePixmap
#define XCreatePixmap (x11_syms()->fn_XCreatePixmap)
#endif
#ifndef XCreatePixmapCursor
#define XCreatePixmapCursor (x11_syms()->fn_XCreatePixmapCursor)
#endif
#ifndef XCreateSimpleWindow
#define XCreateSimpleWindow (x11_syms()->fn_XCreateSimpleWindow)
#endif
#ifndef XCreateWindow
#define XCreateWindow (x11_syms()->fn_XCreateWindow)
#endif
#ifndef XDefineCursor
#define XDefineCursor (x11_syms()->fn_XDefineCursor)
#endif
#ifndef XDeleteProperty
#define XDeleteProperty (x11_syms()->fn_XDeleteProperty)
#endif
#ifndef XDestroyIC
#define XDestroyIC (x11_syms()->fn_XDestroyIC)
#endif
#ifndef XDestroyWindow
#define XDestroyWindow (x11_syms()->fn_XDestroyWindow)
#endif
#ifndef XESetWireToEvent
#define XESetWireToEvent (x11_syms()->fn_XESetWireToEvent)
#endif
#ifndef XEventsQueued
#define XEventsQueued (x11_syms()->fn_XEventsQueued)
#endif
#ifndef XFilterEvent
#define XFilterEvent (x11_syms()->fn_XFilterEvent)
#endif
#ifndef XFlush
#define XFlush (x11_syms()->fn_XFlush)
#endif
#ifndef XFree
#define XFree (x11_syms()->fn_XFree)
#endif
#ifndef XFreeColormap
#define XFreeColormap (x11_syms()->fn_XFreeColormap)
#endif
#ifndef XFreeCursor
#define XFreeCursor (x11_syms()->fn_XFreeCursor)
#endif
#ifndef XFreeEventData
#define XFreeEventData (x11_syms()->fn_XFreeEventData)
#endif
#ifndef XFreeGC
#define XFreeGC (x11_syms()->fn_XFreeGC)
#endif
#ifndef XFreePixmap
#define XFreePixmap (x11_syms()->fn_XFreePixmap)
#endif
#ifndef XGetAtomName
#define XGetAtomName (x11_syms()->fn_XGetAtomName)
#endif
#ifndef XGetDefault
#define XGetDefault (x11_syms()->fn_XGetDefault)
#endif
#ifndef XGetEventData
#define XGetEventData (x11_syms()->fn_XGetEventData)
#endif
#ifndef XGetSelectionOwner
#define XGetSelectionOwner (x11_syms()->fn_XGetSelectionOwner)
#endif
#ifndef XGetVisualInfo
#define XGetVisualInfo (x11_syms()->fn_XGetVisualInfo)
#endif
#ifndef XGetWindowProperty
#define XGetWindowProperty (x11_syms()->fn_XGetWindowProperty)
#endif
#ifndef XGrabPointer
#define XGrabPointer (x11_syms()->fn_XGrabPointer)
#endif
#ifndef XIconifyWindow
#define XIconifyWindow (x11_syms()->fn_XIconifyWindow)
#endif
#ifndef XInitThreads
#define XInitThreads (x11_syms()->fn_XInitThreads)
#endif
#ifndef XInternAtom
#define XInternAtom (x11_syms()->fn_XInternAtom)
#endif
#ifndef XLookupKeysym
#define XLookupKeysym (x11_syms()->fn_XLookupKeysym)
#endif
#ifndef XLookupString
#define XLookupString (x11_syms()->fn_XLookupString)
#endif
#ifndef XMapRaised
#define XMapRaised (x11_syms()->fn_XMapRaised)
#endif
#ifndef XMapWindow
#define XMapWindow (x11_syms()->fn_XMapWindow)
#endif
#ifndef XMatchVisualInfo
#define XMatchVisualInfo (x11_syms()->fn_XMatchVisualInfo)
#endif
#ifndef XMaxRequestSize
#define XMaxRequestSize (x11_syms()->fn_XMaxRequestSize)
#endif
#ifndef XMoveResizeWindow
#define XMoveResizeWindow (x11_syms()->fn_XMoveResizeWindow)
#endif
#ifndef XMoveWindow
#define XMoveWindow (x11_syms()->fn_XMoveWindow)
#endif
#ifndef XNextEvent
#define XNextEvent (x11_syms()->fn_XNextEvent)
#endif
#ifndef XOpenDisplay
#define XOpenDisplay (x11_syms()->fn_XOpenDisplay)
#endif
#ifndef XOpenIM
#define XOpenIM (x11_syms()->fn_XOpenIM)
#endif
#ifndef XPeekEvent
#define XPeekEvent (x11_syms()->fn_XPeekEvent)
#endif
#ifndef XPending
#define XPending (x11_syms()->fn_XPending)
#endif
#ifndef XPutImage
#define XPutImage (x11_syms()->fn_XPutImage)
#endif
#ifndef XQueryExtension
#define XQueryExtension (x11_syms()->fn_XQueryExtension)
#endif
#ifndef XQueryPointer
#define XQueryPointer (x11_syms()->fn_XQueryPointer)
#endif
#ifndef XRefreshKeyboardMapping
#define XRefreshKeyboardMapping (x11_syms()->fn_XRefreshKeyboardMapping)
#endif
#ifndef XResizeWindow
#define XResizeWindow (x11_syms()->fn_XResizeWindow)
#endif
#ifndef XSelectInput
#define XSelectInput (x11_syms()->fn_XSelectInput)
#endif
#ifndef XSendEvent
#define XSendEvent (x11_syms()->fn_XSendEvent)
#endif
#ifndef XSetClassHint
#define XSetClassHint (x11_syms()->fn_XSetClassHint)
#endif
#ifndef XSetErrorHandler
#define XSetErrorHandler (x11_syms()->fn_XSetErrorHandler)
#endif
#ifndef XSetICFocus
#define XSetICFocus (x11_syms()->fn_XSetICFocus)
#endif
#ifndef XSetICValues
#define XSetICValues (x11_syms()->fn_XSetICValues)
#endif
#ifndef XSetIOErrorExitHandler
#define XSetIOErrorExitHandler (x11_syms()->fn_XSetIOErrorExitHandler)
#endif
#ifndef XSetIOErrorHandler
#define XSetIOErrorHandler (x11_syms()->fn_XSetIOErrorHandler)
#endif
#ifndef XSetSelectionOwner
#define XSetSelectionOwner (x11_syms()->fn_XSetSelectionOwner)
#endif
#ifndef XSetWMNormalHints
#define XSetWMNormalHints (x11_syms()->fn_XSetWMNormalHints)
#endif
#ifndef XSetWMProtocols
#define XSetWMProtocols (x11_syms()->fn_XSetWMProtocols)
#endif
#ifndef XSetWindowBackgroundPixmap
#define XSetWindowBackgroundPixmap (x11_syms()->fn_XSetWindowBackgroundPixmap)
#endif
#ifndef XStoreName
#define XStoreName (x11_syms()->fn_XStoreName)
#endif
#ifndef XSync
#define XSync (x11_syms()->fn_XSync)
#endif
#ifndef XTranslateCoordinates
#define XTranslateCoordinates (x11_syms()->fn_XTranslateCoordinates)
#endif
#ifndef XUngrabPointer
#define XUngrabPointer (x11_syms()->fn_XUngrabPointer)
#endif
#ifndef XUnsetICFocus
#define XUnsetICFocus (x11_syms()->fn_XUnsetICFocus)
#endif
#ifndef XVaCreateNestedList
#define XVaCreateNestedList (x11_syms()->fn_XVaCreateNestedList)
#endif
#ifndef XkbFreeKeyboard
#define XkbFreeKeyboard (x11_syms()->fn_XkbFreeKeyboard)
#endif
#ifndef XkbGetMap
#define XkbGetMap (x11_syms()->fn_XkbGetMap)
#endif
#ifndef XkbGetNames
#define XkbGetNames (x11_syms()->fn_XkbGetNames)
#endif
#ifndef XkbKeycodeToKeysym
#define XkbKeycodeToKeysym (x11_syms()->fn_XkbKeycodeToKeysym)
#endif
#ifndef XkbLookupKeySym
#define XkbLookupKeySym (x11_syms()->fn_XkbLookupKeySym)
#endif
#ifndef XkbRefreshKeyboardMapping
#define XkbRefreshKeyboardMapping (x11_syms()->fn_XkbRefreshKeyboardMapping)
#endif
#ifndef XkbQueryExtension
#define XkbQueryExtension (x11_syms()->fn_XkbQueryExtension)
#endif
#ifndef XkbSelectEvents
#define XkbSelectEvents (x11_syms()->fn_XkbSelectEvents)
#endif
#ifndef Xutf8LookupString
#define Xutf8LookupString (x11_syms()->fn_Xutf8LookupString)
#endif
#ifndef _XGetRequest
#define _XGetRequest (x11_syms()->fn__XGetRequest)
#endif
#ifndef _XReply
#define _XReply (x11_syms()->fn__XReply)
#endif
#ifndef _XSetLastRequestRead
#define _XSetLastRequestRead (x11_syms()->fn__XSetLastRequestRead)
#endif

#ifndef XIFreeDeviceInfo
#define XIFreeDeviceInfo (x11_syms()->fn_XIFreeDeviceInfo)
#endif
#ifndef XIGetClientPointer
#define XIGetClientPointer (x11_syms()->fn_XIGetClientPointer)
#endif
#ifndef XIGetProperty
#define XIGetProperty (x11_syms()->fn_XIGetProperty)
#endif
#ifndef XIGrabDevice
#define XIGrabDevice (x11_syms()->fn_XIGrabDevice)
#endif
#ifndef XIQueryDevice
#define XIQueryDevice (x11_syms()->fn_XIQueryDevice)
#endif
#ifndef XIQueryVersion
#define XIQueryVersion (x11_syms()->fn_XIQueryVersion)
#endif
#ifndef XISelectEvents
#define XISelectEvents (x11_syms()->fn_XISelectEvents)
#endif
#ifndef XIUngrabDevice
#define XIUngrabDevice (x11_syms()->fn_XIUngrabDevice)
#endif

#ifndef XShmAttach
#define XShmAttach (x11_syms()->fn_XShmAttach)
#endif
#ifndef XShmCreateImage
#define XShmCreateImage (x11_syms()->fn_XShmCreateImage)
#endif
#ifndef XShmCreatePixmap
#define XShmCreatePixmap (x11_syms()->fn_XShmCreatePixmap)
#endif
#ifndef XShmDetach
#define XShmDetach (x11_syms()->fn_XShmDetach)
#endif
#ifndef XShmPutImage
#define XShmPutImage (x11_syms()->fn_XShmPutImage)
#endif
#ifndef XShmQueryExtension
#define XShmQueryExtension (x11_syms()->fn_XShmQueryExtension)
#endif
#ifndef XShmQueryVersion
#define XShmQueryVersion (x11_syms()->fn_XShmQueryVersion)
#endif

#if YASL_HAS_XRANDR
#ifndef XRRFreeCrtcInfo
#define XRRFreeCrtcInfo (x11_syms()->fn_XRRFreeCrtcInfo)
#endif
#ifndef XRRFreeMonitors
#define XRRFreeMonitors (x11_syms()->fn_XRRFreeMonitors)
#endif
#ifndef XRRFreeOutputInfo
#define XRRFreeOutputInfo (x11_syms()->fn_XRRFreeOutputInfo)
#endif
#ifndef XRRFreeScreenResources
#define XRRFreeScreenResources (x11_syms()->fn_XRRFreeScreenResources)
#endif
#ifndef XRRGetCrtcInfo
#define XRRGetCrtcInfo (x11_syms()->fn_XRRGetCrtcInfo)
#endif
#ifndef XRRGetMonitors
#define XRRGetMonitors (x11_syms()->fn_XRRGetMonitors)
#endif
#ifndef XRRGetOutputInfo
#define XRRGetOutputInfo (x11_syms()->fn_XRRGetOutputInfo)
#endif
#ifndef XRRGetOutputPrimary
#define XRRGetOutputPrimary (x11_syms()->fn_XRRGetOutputPrimary)
#endif
#ifndef XRRGetScreenResourcesCurrent
#define XRRGetScreenResourcesCurrent (x11_syms()->fn_XRRGetScreenResourcesCurrent)
#endif
#ifndef XRRQueryExtension
#define XRRQueryExtension (x11_syms()->fn_XRRQueryExtension)
#endif
#ifndef XRRSelectInput
#define XRRSelectInput (x11_syms()->fn_XRRSelectInput)
#endif
#ifndef XRRUpdateConfiguration
#define XRRUpdateConfiguration (x11_syms()->fn_XRRUpdateConfiguration)
#endif
#endif

#define TEXT_LIMIT (16 * 1024 * 1024)
/* Largest drop payload, of any type. */
#define DROP_LIMIT (64 * 1024 * 1024)
/* Maximum number of offered types that one XdndEnter keeps. */
#define XDND_MAX_TYPES 32
#define PASTE_TIMEOUT_NS YASL_PRIVATE_MS_TO_NS(30000)

/* A shared-memory pixmap buffer for double-buffered CPU PresentPixmap commits. */
struct x11_shm_buf {
    XShmSegmentInfo shm_info;
    Pixmap pixmap;
    uint32_t *pixels;
    uint32_t serial;
    struct yasl_private_damage_list damage;
    bool busy;
};

struct x11_surface {
    struct yasl_surface base;
    struct x11_surface *next;
    struct x11_surface *dead_next;
    struct x11_surface *parent;
    Window window;
    GC gc;
    Colormap colormap;
    Visual *visual;
    XIC ic;
#if YASL_HAS_EGL
    EGLContext gl_context;
    EGLSurface gl_surface;
    struct yasl_private_gl_options gl_options;
#endif
    XImage *image;
    uint32_t *pixels;
    char *ime_preedit;
    struct input_queue input;
    struct yasl_private_frame_clock clock;
    XShmSegmentInfo shm_info;
    struct x11_shm_buf shm_bufs[2];
    /* Damage from skipped PresentPixmap commits, folded into the next update region. */
    struct yasl_private_damage_list skipped_damage;
    /* Persistent XFixes region updated per CPU commit, or 0 when XFixes < 2. */
    uint32_t present_region;
    struct yasl_private_vector2i size;
    struct yasl_private_vector2i content_offset;
    struct yasl_private_rect2i ime_caret;
    int visual_depth;
    int acquired_idx;
    int last_committed;
    int last_presented;
#if YASL_HAS_EGL
    int swap_interval; /* Requested interval; applied when this surface becomes current. */
    int applied_swap_interval; /* Interval last applied to EGL for this surface. */
    /* The config's swap interval range, to which EGL clamps applied_swap_interval. */
    EGLint swap_min, swap_max;
#endif
    int ime_cursor_begin;
    int ime_cursor_end;
    /* Cursor shape selected by the app, so leaving relative mode restores it. */
    enum yasl_private_cursor cursor_shape;
    /* Frozen surface position during YASL_PRIVATE_POINTER_RELATIVE. */
    struct yasl_private_vector2i relative_pos;
    /* Present completions of GL swaps and CPU PresentPixmap commits. GL swaps run on the
     * presenting thread and CPU commits and completions on the loop thread, serialized by
     * present_lock; a thread that holds present_lock does not take egl_mutex or the Xlib
     * lock. present_eid is the Present event context, or 0 before selection. The loop
     * thread reads the atomic mirrors without the lock to pace frame requests and arm the
     * no-feedback check; present_synced is true when the newest present waited for a
     * refresh. */
    struct x11_present_track present;
    pthread_mutex_t present_lock;
    _Atomic uint32_t present_eid;
    atomic_bool present_selected;
    _Atomic uint32_t present_outstanding;
    _Atomic uint64_t present_wait_ns;
    _Atomic uint64_t present_oldest_ns;
    atomic_bool present_seen;
    atomic_bool present_none;
    atomic_bool present_no_feedback_pending;
    atomic_bool present_synced;
    /* One-shot timer that answers a frame request waiting on a completion past
     * present_guard_ns(). */
    yasl_private_timer_id present_guard;
    /* One-shot timer that resolves waiting tokens UNTRACKED on no-feedback surfaces and
     * releases hung double-buffered CPU pixmaps if completions stop arriving. */
    yasl_private_timer_id present_no_feedback;
    bool shm_active;
    bool shm_present;
    bool window_valid;
    bool tearing;
    bool want_draw, presented, destroyed;
    bool direct_acquired, direct_stale;
    bool focused;
    bool is_popup;
    bool relative;
};

/* A selection receive: a clipboard paste, or the data of an XDND drop. Both
 * accept INCR chunks and share one timeout. */
struct paste_request {
    struct paste_request *next;
    struct x11_display *display;
    struct x11_surface *target;
    Window window;
    Atom selection;
    uint64_t id;
    yasl_private_timer_id timeout;
    Atom incr_type;
    char *buf;
    size_t buf_len;
    Window source;
    /* Surface-relative device-pixel position of the XdndPosition. */
    struct yasl_private_vector2i pos;
    char mime[YASL_PRIVATE_DROP_MIME_MAX];
    /* INCR receive: chunks accumulate in buf until a zero-length chunk arrives. */
    bool incr;
    /* XDND drop: the data goes out as a DROP event of type mime, and the
     * source gets XdndFinished. */
    bool drop;
};

/* An INCR transfer this backend sends to a requestor. data is a private copy, so
 * clipboard changes do not affect a transfer in progress. */
struct incr_send {
    struct incr_send *next;
    struct x11_display *display;
    Window requestor;
    Atom property, target;
    char *data;
    size_t length, offset;
    bool finishing;
    yasl_private_timer_id timeout;
};

struct tablet_axis {
    double min, max, value;
    int number;
    bool valid;
};

struct x11_scroll_axis {
    double increment, value;
    int number;
    int type;
    bool valid, initialized;
};

struct x11_pointer {
    struct x11_pointer *next;
    int id;
    enum yasl_private_pointer_device device;
    unsigned tool;
    uint32_t buttons;
    struct tablet_axis pressure, tilt_x, tilt_y, rotation, distance, tangential, wheel;
    struct x11_scroll_axis scroll_x, scroll_y;
    bool finger_scroll;
};

struct x11_display {
    struct yasl_private_display base;
    struct x11_display *next_open;
    Display *native;
    struct yasl_loop *loop;
    struct x11_surface *surfaces, *dead;
    /* 32-bit TrueColor visual for CPU windows, when the server has one. */
    Visual *argb_visual;
    XIM im;
    Window selection_window;
    /* Server time of the latest key or button event, and the time each selection was taken. */
    Time last_time, selection_time[2];
    struct incr_send *incr_sends;
    Atom protocols, delete_window, utf8, clipboard, targets, paste_property, incr;
    Atom timestamp, multiple, pair;
    Atom net_name, net_state, fullscreen, maximized_h, maximized_v, motif_hints, hidden;
    Atom net_moveresize, net_supported;
    Atom net_workarea;
    Atom xdnd_aware, xdnd_enter, xdnd_position, xdnd_status, xdnd_leave, xdnd_drop, xdnd_finished;
    Atom xdnd_selection, xdnd_action_copy, xdnd_type_list;
    char *selection[2];
    struct paste_request *pastes;
    char *app_id;
    Atom abs_pressure, abs_tilt_x, abs_tilt_y, abs_rotation, abs_distance, abs_tangential, abs_wheel;
    Atom tool_type, eraser;
    Atom brush, airbrush, pencil;
    struct x11_pointer *pointers;
#if YASL_HAS_EGL
    struct yasl_linux_egl_display egl;
    /* Serializes EGL use: a render thread swaps while the display thread
     * resizes, destroys a surface, or closes the display. */
    pthread_mutex_t egl_mutex;
#endif
    Cursor cursors[16];
    struct {
        struct x11_surface *origin;
        struct x11_surface *carried;
        struct yasl_private_vector2i carry_offset;
        struct yasl_private_drag_listener listener;
        void *ud;
        struct x11_surface *hover;
        struct yasl_private_vector2i hover_pos;
        Window icon_window;
        Pixmap icon_pixmap;
        struct yasl_private_vector2i hotspot;
        bool active;
    } drag;
    /* One external drag. XdndEnter picks the type; accepts is true only with a pick. */
    struct {
        Window source;
        Atom picked; /* The picked type, by atom. */
        struct x11_surface *surface;
        Time time;
        struct yasl_private_vector2i pos;
        int version;
        bool accepts;
        char mime[YASL_PRIVATE_DROP_MIME_MAX]; /* The picked type, by name. */
    } xdnd;
    uint16_t keys[256];
    /* Text ownership of the key press for the matching release. */
    enum yasl_key_text key_text[256];
    uint32_t key_consumed[256];
    uint64_t text_key_id;
    struct xkb_context *xkb_context;
    struct yasl_linux_xkb_compose compose;
    struct x11_surface *compose_surface;
    char compose_preedit[64];
    size_t compose_len;
    bool composing;
    bool compose_attempted;
    int screen;
    int watch;
    int depth;
    int argb_depth;
    /* Device scale numerator from Xft.dpi, with 120 representing 1x. */
    uint32_t scale_120;
    /* Frame interval of the display that shows the windows. */
    double refresh_ns;
    /* refresh_ns in whole nanoseconds, for presentation reports that GL threads resolve. */
    _Atomic uint64_t refresh_atomic;
    uint32_t mods;
    int xi_opcode;
    /* Present major opcode, or zero when the server has no Present extension. */
    int present_opcode;
    /* XFixes major opcode and negotiated major version; region requests require version 2. */
    int xfixes_opcode;
    uint32_t xfixes_major;
    /* The server is Xwayland, whose Present times are frame steps, not display times. */
    bool xwayland;
    /* True once the loop thread resolved every waiting Present token UNTRACKED after the
     * display loss. */
    bool present_drained;
    /* RandR event code base, or zero when the server has no RandR. */
    int randr_event_base;
    int popup_device; /* XI2 device holding the popup grab. */
    int xkb_event;
    bool owns_loop;
    bool xi2;
    bool has_shm;
    /* True when MIT-SHM supports shared pixmaps (XShmQueryVersion). */
    bool shm_pixmaps;
    bool has_xkb;
    bool lost;
    bool popup_grab; /* The pointer is grabbed for the topmost popup. */
    bool vulkan_probed, vulkan_ready;
    /* Latest unaccelerated pointer delta, attached to the next motion. */
    struct yasl_private_vector2d raw_delta;
    bool raw_valid;
};

/* EGL calls on one display are not safe from two threads at once. A render
 * thread might swap buffers while the display thread resizes or destroys a
 * surface. Returns true when the caller holds the lock. */
static bool egl_enter(struct x11_display *d, const struct yasl_surface *s)
{
#if YASL_HAS_EGL
    if (!d->egl.initialized || !s || s->presenter != YASL_PRIVATE_PRESENTER_GL) return false;
    pthread_mutex_lock(&d->egl_mutex);
    return true;
#else
    (void)d;
    (void)s;
    return false;
#endif
}

static void egl_leave(struct x11_display *d, bool entered)
{
#if YASL_HAS_EGL
    if (entered) pthread_mutex_unlock(&d->egl_mutex);
#else
    (void)d;
    (void)entered;
#endif
}

/* A Present CompleteNotify decoded into an XEvent. The header has the cookie layout with
 * cookie 0 and data NULL: Xlib treats a GenericEvent as a cookie only when its cookie is
 * nonzero, so Xlib neither stores nor frees these events, and present_decoded() can tell
 * them apart from the cookies of a converter that another library registers for Present. */
struct x11_present_xevent {
    XGenericEventCookie header; /* type GenericEvent, extension, evtype */
    uint8_t kind, mode;
    uint32_t eid, serial;
    uint64_t ust, msc;
};
_Static_assert(sizeof(struct x11_present_xevent) <= sizeof(XEvent), "fits an XEvent");

/* Xlib converts wire events per Display, and YASL opens one display at a time, so file
 * statics hold the Present opcode and the converter that present_wire_to_event()
 * replaced. */
static int present_wire_opcode;
static Bool (*previous_generic_converter)(Display *, XEvent *, xEvent *);

/* Runs under the Xlib display lock on whichever thread reads the connection, so it
 * touches only the event. The server sends events in client byte order, and Xlib passes
 * GenericEvents with their wire layout: evtype at byte 8, kind 10, mode 11, eid 12,
 * serial 20, ust 24, msc 32. */
static Bool present_wire_to_event(Display *dpy, XEvent *re, xEvent *wire)
{
    const unsigned char *b = (const unsigned char *)wire;
    if (b[1] != present_wire_opcode)
        return previous_generic_converter ? previous_generic_converter(dpy, re, wire) : False;
    uint16_t evtype;
    memcpy(&evtype, b + 8, sizeof(evtype));
    struct x11_present_xevent pe = {
        .header = {.type = GenericEvent, .display = dpy, .extension = b[1],
                   .send_event = (b[0] & 0x80) != 0, .evtype = evtype,
                   .serial = _XSetLastRequestRead(dpy, (xGenericReply *)wire)},
    };
    if (evtype == PresentCompleteNotify) {
        pe.kind = b[10];
        pe.mode = b[11];
        memcpy(&pe.eid, b + 12, sizeof(pe.eid));
        memcpy(&pe.serial, b + 20, sizeof(pe.serial));
        memcpy(&pe.ust, b + 24, sizeof(pe.ust));
        memcpy(&pe.msc, b + 32, sizeof(pe.msc));
    }
    memcpy(re, &pe, sizeof(pe));
    return True;
}

/* True for an event that present_wire_to_event() decoded. Xlib gives a cookie converter
 * precedence, so when another library registers one for Present on the Display, Present
 * events arrive as cookies with a nonzero cookie and bypass YASL; the frame-request guard
 * bounds the effect. */
static bool present_decoded(const struct x11_display *d, const XEvent *event)
{
    return event->type == GenericEvent && d->present_opcode &&
           event->xcookie.extension == d->present_opcode && !event->xcookie.cookie;
}

/* XFixes minor opcodes (fixesproto / xfixeswire.h) built directly over libX11 to avoid
 * linking libXfixes. */
enum {
    YASL_XFIXES_QUERY_VERSION = 0,
    YASL_XFIXES_CREATE_REGION = 5,
    YASL_XFIXES_DESTROY_REGION = 10,
    YASL_XFIXES_SET_REGION = 11,
};

struct x11_wire_rect {
    int16_t x, y;
    uint16_t width, height;
};
_Static_assert(sizeof(struct x11_wire_rect) == 8, "xRectangle is 8 bytes");

struct x11_xfixes_query_version_req {
    uint8_t major, minor;
    uint16_t length;
    uint32_t major_version;
    uint32_t minor_version;
};
_Static_assert(sizeof(struct x11_xfixes_query_version_req) == 12,
               "XFixesQueryVersion request is 12 bytes");

struct x11_xfixes_region_req {
    uint8_t major, minor;
    uint16_t length;
    uint32_t region;
};
_Static_assert(sizeof(struct x11_xfixes_region_req) == 8, "XFixes region request is 8 bytes");

/* Wire layout of xPresentPixmapReq (presentproto.h); hand-built because presentproto.h
 * defines Window as CARD32, which collides with Xlib.h's unsigned long Window. */
struct x11_present_pixmap_req {
    uint8_t major, minor;
    uint16_t length;
    uint32_t window;
    uint32_t pixmap;
    uint32_t serial;
    uint32_t valid;
    uint32_t update;
    int16_t x_off, y_off;
    uint32_t target_crtc;
    uint32_t wait_fence;
    uint32_t idle_fence;
    uint32_t options;
    uint32_t pad1;
    uint64_t target_msc;
    uint64_t divisor;
    uint64_t remainder;
};
_Static_assert(sizeof(struct x11_present_pixmap_req) == 72, "PresentPixmap request is 72 bytes");
_Static_assert(offsetof(struct x11_present_pixmap_req, options) == 40, "PresentPixmap options offset");
_Static_assert(offsetof(struct x11_present_pixmap_req, target_msc) == 48, "PresentPixmap target_msc offset");

/* Negotiates the XFixes protocol version so the server permits Version 2 region requests. */
static bool xfixes_query_version(Display *dpy, int opcode, uint32_t req_major, uint32_t req_minor,
                                 uint32_t *out_major, uint32_t *out_minor)
{
    if (!dpy || opcode <= 0) return false;
    struct x11_xfixes_query_version_req *req;
    xReply rep = {0};
    LockDisplay(dpy);
    req = _XGetRequest(dpy, (CARD8)opcode, sizeof(*req));
    bool ok = false;
    if (req) {
        req->minor = YASL_XFIXES_QUERY_VERSION;
        req->major_version = req_major;
        req->minor_version = req_minor;
        ok = _XReply(dpy, &rep, 0, xTrue) != 0;
    }
    UnlockDisplay(dpy);
    SyncHandle();
    if (!ok) return false;
    const unsigned char *b = (const unsigned char *)&rep;
    uint32_t maj = 0, min = 0;
    memcpy(&maj, b + 8, sizeof(maj));
    memcpy(&min, b + 12, sizeof(min));
    if (out_major) *out_major = maj;
    if (out_minor) *out_minor = min;
    return true;
}

/* Creates an empty persistent XFixes region and returns its XID, or 0 on failure. */
static uint32_t xfixes_create_region(Display *dpy, int opcode)
{
    if (!dpy || opcode <= 0) return 0;
    LockDisplay(dpy);
    uint32_t region = (uint32_t)XAllocID(dpy);
    struct x11_xfixes_region_req *req = _XGetRequest(dpy, (CARD8)opcode, sizeof(*req));
    if (req) {
        req->minor = YASL_XFIXES_CREATE_REGION;
        req->region = region;
    }
    UnlockDisplay(dpy);
    SyncHandle();
    return req ? region : 0;
}

static void xfixes_destroy_region(Display *dpy, int opcode, uint32_t region)
{
    if (!dpy || opcode <= 0 || !region) return;
    LockDisplay(dpy);
    struct x11_xfixes_region_req *req = _XGetRequest(dpy, (CARD8)opcode, sizeof(*req));
    if (req) {
        req->minor = YASL_XFIXES_DESTROY_REGION;
        req->region = region;
    }
    UnlockDisplay(dpy);
    SyncHandle();
}

/* Replaces region with count wire rectangles. Returns false when the request exceeds the
 * server request limit or Xlib buffer, so callers can fall back to update = None. */
static bool xfixes_set_region(Display *dpy, int opcode, uint32_t region,
                              const struct x11_wire_rect *rects, int count)
{
    if (!dpy || opcode <= 0 || !region || count < 0 || count > YASL_PRIVATE_DAMAGE_MAX)
        return false;
    size_t total_bytes = sizeof(struct x11_xfixes_region_req) +
                         (size_t)count * sizeof(struct x11_wire_rect);
    long max_words = XMaxRequestSize(dpy);
    if (max_words > 0 && total_bytes / 4 > (size_t)max_words)
        return false;
    LockDisplay(dpy);
    unsigned char *raw = NULL;
    if (!dpy->buffer || !dpy->bufmax || (size_t)(dpy->bufmax - dpy->buffer) >= total_bytes)
        raw = _XGetRequest(dpy, (CARD8)opcode, total_bytes);
    if (raw) {
        raw[1] = YASL_XFIXES_SET_REGION;
        memcpy(raw + 4, &region, sizeof(region));
        if (count > 0)
            memcpy(raw + 8, rects, (size_t)count * sizeof(*rects));
    }
    UnlockDisplay(dpy);
    SyncHandle();
    return raw != NULL;
}

/* Selects CompleteNotify on window in a new Present event context and returns its ID, or
 * 0 when the request could not be queued. libX11 does not export PresentSelectInput, so
 * the request is built by hand: major opcode, minor opcode, length in words, event context,
 * window, and event mask. */
static uint32_t present_select(Display *dpy, Window window)
{
    struct { uint8_t major, minor; uint16_t length; uint32_t eid, window, mask; } *req;
    LockDisplay(dpy);
    uint32_t eid = (uint32_t)XAllocID(dpy);
    /* _XGetRequest writes the major opcode and the length. */
    req = _XGetRequest(dpy, (CARD8)present_wire_opcode, sizeof(*req));
    if (req) {
        req->minor = X_PresentSelectInput;
        req->eid = eid;
        req->window = (uint32_t)window;
        req->mask = PresentCompleteNotifyMask;
    }
    UnlockDisplay(dpy);
    SyncHandle();
    /* Mesa sends its PresentPixmap requests through xcb, so Xlib's buffer must reach the
     * server before the next swap does. */
    XFlush(dpy);
    return req ? eid : 0;
}

/* Selects the surface's Present event context at creation (CPU) or at its first tagged
 * swap (GL), so idle and untracked GL surfaces do not receive completions. */
static void present_listen(struct x11_display *d, struct x11_surface *s)
{
    if (atomic_load(&s->present_eid) || atomic_exchange(&s->present_selected, true))
        return;
    atomic_store(&s->present_eid, present_select(d->native, s->window));
}

/* Queues a PresentPixmap request for pixmap onto window with target_msc = 0. */
static bool present_pixmap(Display *dpy, int opcode, Window window, Pixmap pixmap,
                           uint32_t serial, uint32_t valid, uint32_t update, uint32_t options)
{
    if (!dpy || opcode <= 0) return false;
    LockDisplay(dpy);
    unsigned char *raw = _XGetRequest(dpy, (CARD8)opcode,
                                      sizeof(struct x11_present_pixmap_req));
    if (raw) {
        /* _XGetRequest returns Xlib's 4-byte-aligned request buffer, whereas
         * x11_present_pixmap_req contains 8-byte fields; assemble on the stack and copy
         * to avoid misaligned member access. */
        struct x11_present_pixmap_req req = {0};
        req.major = raw[0];
        req.minor = X_PresentPixmap;
        memcpy(&req.length, raw + 2, sizeof(req.length));
        req.window = (uint32_t)window;
        req.pixmap = (uint32_t)pixmap;
        req.serial = serial;
        req.valid = valid;
        req.update = update;
        req.options = options;
        memcpy(raw, &req, sizeof(req));
    }
    UnlockDisplay(dpy);
    SyncHandle();
    return raw != NULL;
}

static void damage_merge(struct yasl_private_damage_list *dst,
                         const struct yasl_private_damage_list *src)
{
    if (dst->n < 0 || src->n == 0) return;
    if (src->n < 0) {
        dst->n = -1;
        return;
    }
    yasl_private_damage_union(dst, src->rects, src->n);
}

/* Copies the tracker state that frame requests and the no-feedback timer read without
 * present_lock. The caller holds present_lock. */
static void present_mirror(struct x11_surface *s)
{
    atomic_store(&s->present_outstanding, x11_present_outstanding(&s->present));
    atomic_store(&s->present_wait_ns, s->present.wait_ns);
    atomic_store(&s->present_seen, s->present.seen);
    atomic_store(&s->present_none, s->present.none);
    bool waiting_nf = !s->present.seen && !s->present.none &&
                      s->present.unanswered >= X11_PRESENT_UNANSWERED;
    atomic_store(&s->present_oldest_ns, s->present.oldest_ns);
    atomic_store(&s->present_no_feedback_pending, waiting_nf);
}

/* Queues the resolutions as PRESENTED events with the current display refresh, because
 * the per-surface refresh is copied only when the surface is created. Call it without
 * present_lock. */
static void present_push(struct x11_surface *s, const struct x11_present_resolution *r, int n)
{
    const struct x11_display *d = (const struct x11_display *)s->base.display;
    uint64_t refresh = atomic_load(&d->refresh_atomic);
    for (int i = 0; i < n; i++)
        yasl_private_surface_notify_presented(&s->base, r[i].token, r[i].outcome,
                                              r[i].presented_ns, refresh, r[i].flags);
}

/* Returns the longest wait of a frame request on a present without a completion, and the
 * minimum elapsed wait before the tracker declares a surface without feedback: a swap
 * without new drawing, a stalled server, or another Present converter on the Display can
 * withhold completions. */
static uint64_t present_guard_ns(const struct x11_display *d)
{
    uint64_t guard = 4 * atomic_load(&d->refresh_atomic);
    return guard > YASL_PRIVATE_MS_TO_NS(100) ? guard : YASL_PRIVATE_MS_TO_NS(100);
}

/* Returns the longest wait before a double-buffered CPU surface that already saw
 * completions releases two stuck buffers: at least 1100 ms so a 1 Hz occluded fake CRTC
 * with scheduling jitter is not interrupted early, and at least present_guard_ns(). */
static uint64_t present_hung_ns(const struct x11_display *d)
{
    uint64_t guard = present_guard_ns(d);
    uint64_t min_hung = YASL_PRIVATE_MS_TO_NS(1100);
    return guard > min_hung ? guard : min_hung;
}

static bool present_in_flight(const struct yasl_surface *base);

static uint64_t present_guard_done(void *ud, yasl_private_timer_id id, uint64_t interval_ns)
{
    (void)id; (void)interval_ns;
    struct x11_surface *s = ud;
    s->present_guard = 0;
    if (!present_in_flight(&s->base))
        yasl_private_surface_notify_frame_shown(&s->base);
    return 0;
}

enum x11_present_timeout_kind {
    X11_PRESENT_TIMEOUT_NONE = 0,
    X11_PRESENT_TIMEOUT_NO_FEEDBACK,
    X11_PRESENT_TIMEOUT_CPU_NO_FEEDBACK,
    X11_PRESENT_TIMEOUT_CPU_HUNG,
};

static enum x11_present_timeout_kind present_timeout_target(const struct x11_display *d,
                                                            const struct x11_surface *s,
                                                            uint64_t *origin_ns,
                                                            uint64_t *bound_ns)
{
    if (atomic_load(&s->present_no_feedback_pending)) {
        *origin_ns = atomic_load(&s->present_oldest_ns);
        *bound_ns = present_guard_ns(d);
        return X11_PRESENT_TIMEOUT_NO_FEEDBACK;
    }
    if (s->shm_present && s->shm_bufs[0].busy && s->shm_bufs[1].busy &&
        !atomic_load(&s->present_none)) {
        *origin_ns = atomic_load(&s->present_wait_ns);
        if (!atomic_load(&s->present_seen)) {
            *bound_ns = present_guard_ns(d);
            return X11_PRESENT_TIMEOUT_CPU_NO_FEEDBACK;
        }
        *bound_ns = present_hung_ns(d);
        return X11_PRESENT_TIMEOUT_CPU_HUNG;
    }
    return X11_PRESENT_TIMEOUT_NONE;
}

static void present_expire_timeout(struct x11_surface *s,
                                   enum x11_present_timeout_kind kind, uint64_t now,
                                   uint64_t bound_ns)
{
    struct x11_present_resolution out[X11_PRESENT_RING];
    int n = 0;
    bool clear_shm = false;
    bool notify_shown = false;
    pthread_mutex_lock(&s->present_lock);
    if (kind == X11_PRESENT_TIMEOUT_NO_FEEDBACK) {
        n = x11_present_check_no_feedback(&s->present, now, bound_ns, out);
        clear_shm = s->present.none && s->shm_present;
    } else if (kind == X11_PRESENT_TIMEOUT_CPU_NO_FEEDBACK) {
        n = x11_present_mark_no_feedback(&s->present, out);
        clear_shm = s->present.none && s->shm_present;
    } else if (kind == X11_PRESENT_TIMEOUT_CPU_HUNG) {
        n = x11_present_reset_hung(&s->present, now, out);
        clear_shm = s->shm_present && s->present.seen && !s->present.none;
        notify_shown = clear_shm;
    }
    present_mirror(s);
    pthread_mutex_unlock(&s->present_lock);
    if (clear_shm) {
        s->shm_bufs[0].busy = false;
        s->shm_bufs[1].busy = false;
        s->window_valid = false;
        s->skipped_damage = (struct yasl_private_damage_list){0};
    }
    present_push(s, out, n);
    if (notify_shown) {
        if (s->present_guard) {
            yasl_private_surface_del_timer(&s->base, s->present_guard);
            s->present_guard = 0;
        }
        yasl_private_surface_notify_frame_shown(&s->base);
    }
}

static void present_update_no_feedback(struct x11_display *d, struct x11_surface *s);

static uint64_t present_no_feedback_done(void *ud, yasl_private_timer_id id, uint64_t interval_ns)
{
    (void)id; (void)interval_ns;
    struct x11_surface *s = ud;
    s->present_no_feedback = 0;
    struct x11_display *d = (struct x11_display *)s->base.display;
    if (!d || d->lost || s->destroyed) return 0;
    present_update_no_feedback(d, s);
    return 0;
}

static void present_update_no_feedback(struct x11_display *d, struct x11_surface *s)
{
    uint64_t origin = 0, bound = 0;
    enum x11_present_timeout_kind kind = present_timeout_target(d, s, &origin, &bound);
    if (kind == X11_PRESENT_TIMEOUT_NONE) {
        if (s->present_no_feedback) {
            yasl_private_surface_del_timer(&s->base, s->present_no_feedback);
            s->present_no_feedback = 0;
        }
        return;
    }
    uint64_t now = yasl_private_loop_now_ns();
    uint64_t elapsed = now > origin ? now - origin : 0;
    if (elapsed >= bound) {
        if (s->present_no_feedback) {
            yasl_private_surface_del_timer(&s->base, s->present_no_feedback);
            s->present_no_feedback = 0;
        }
        present_expire_timeout(s, kind, now, bound);
    } else if (!yasl_private_loop_timer_armed(d->loop, s->present_no_feedback)) {
        s->present_no_feedback = yasl_private_surface_add_timer(
            &s->base, bound - elapsed, present_no_feedback_done, s);
    }
}

/* Arms a one-shot timer on the loop thread only while a surface waits on unanswered
 * presents (X11_PRESENT_UNANSWERED GL/CPU tagged presents, or both CPU SHM buffers busy),
 * never while idle. */
static void present_arm_no_feedback(struct x11_display *d)
{
    if (d->lost || !d->loop) return;
    for (struct x11_surface *s = d->surfaces; s; s = s->next) {
        if (s->destroyed) continue;
        present_update_no_feedback(d, s);
    }
}

/* True while a frame request waits for the completion of a synced present (GL swap or CPU
 * PresentPixmap), for at most present_guard_ns() from the start of the wait. The refresh
 * interval paces requests before the first completion of the surface, for surfaces without
 * Present feedback, and after an unsynced present (interval 0, vblank_mode=0, or tearing),
 * because the server can complete such a present as soon as it executes it.
 * resolve_frame_request() calls present_in_flight() on the loop thread, which owns the
 * guard timer, so the guard is armed through a cast of the const surface. */
static bool present_in_flight(const struct yasl_surface *base)
{
    struct x11_surface *s = (struct x11_surface *)base;
    if (!atomic_load(&s->present_outstanding) || !atomic_load(&s->present_synced))
        return false;
    const struct x11_display *d = (const struct x11_display *)base->display;
    uint64_t guard = present_guard_ns(d);
    uint64_t wait = atomic_load(&s->present_wait_ns);
    uint64_t now = yasl_private_loop_now_ns();
    uint64_t waited = now > wait ? now - wait : 0;
    if (waited >= guard)
        return false;
    if (!yasl_private_loop_timer_armed(d->loop, s->present_guard))
        s->present_guard = yasl_private_surface_add_timer(&s->base, guard - waited,
                                                          present_guard_done, s);
    /* Without a guard timer, an early frame is better than none. */
    return s->present_guard != 0;
}

/* Matches a CompleteNotify on the loop thread after XNextEvent returned, so the Xlib lock
 * is free. NotifyMSC completions, which Mesa requests for its own waits, do not belong to
 * a present. */
static void present_complete(struct x11_display *d, const struct x11_present_xevent *pe)
{
    if (pe->header.evtype != PresentCompleteNotify || pe->kind != PresentCompleteKindPixmap ||
        !pe->eid)
        return;
    struct x11_surface *s = d->surfaces;
    while (s && atomic_load(&s->present_eid) != pe->eid) s = s->next;
    if (!s) return;
    struct x11_present_complete c = {.serial = pe->serial, .ust_us = pe->ust, .mode = pe->mode};
    struct x11_present_resolution out[X11_PRESENT_RING];
    bool late;
    bool estimated = d->xwayland || s->base.presenter == YASL_PRIVATE_PRESENTER_CPU;
    pthread_mutex_lock(&s->present_lock);
    int n = x11_present_complete(&s->present, &c, estimated, yasl_private_loop_now_ns(),
                                 &late, out);
    present_mirror(s);
    pthread_mutex_unlock(&s->present_lock);
    /* A completion that arrives after a newer one does not mark the newest frame or a new
     * refresh, so it neither moves the frame clock nor answers a frame request. */
    if (late)
        return;
    if (s->shm_present) {
        int matched = -1;
        for (int i = 0; i < 2; i++) {
            struct x11_shm_buf *b = &s->shm_bufs[i];
            if (!b->busy) continue;
            int32_t diff = (int32_t)(b->serial - pe->serial);
            if (diff == 0) {
                b->busy = false;
                matched = i;
            } else if (diff < 0) {
                /* Release older in-flight buffers swept past by a newer serial, preserving
                 * their uncopied damage when the newer completion was a Skip. */
                b->busy = false;
                if (pe->mode == PresentCompleteModeSkip)
                    damage_merge(&s->skipped_damage, &b->damage);
            }
        }
        if (matched >= 0) {
            if (pe->mode == PresentCompleteModeSkip) {
                damage_merge(&s->skipped_damage, &s->shm_bufs[matched].damage);
            } else {
                s->last_presented = matched;
                s->window_valid = true;
                s->skipped_damage = (struct yasl_private_damage_list){0};
            }
        }
    }
    if (pe->ust && pe->mode != PresentCompleteModeSkip) {
        s->clock.last_present_ns = pe->ust * 1000u;
        s->clock.source = YASL_PRIVATE_TIMING_PRESENTATION;
    }
    present_push(s, out, n);
    if (s->present_no_feedback) {
        yasl_private_surface_del_timer(&s->base, s->present_no_feedback);
        s->present_no_feedback = 0;
    }
    if (s->present_guard) {
        yasl_private_surface_del_timer(&s->base, s->present_guard);
        s->present_guard = 0;
    }
    /* The completion of a present that did not wait for a refresh does not mark a refresh. */
    if (atomic_load(&s->present_synced))
        yasl_private_surface_notify_frame_shown(&s->base);
}

/* Display loss is final on X11, and display_lost() can run on a GL thread, so the loop
 * thread resolves every waiting token once after it sees the loss. The drain waits for the
 * offline flag, which producers check under present_lock before tagging a present, so a
 * present that starts after the drain does not claim a token. */
static void present_drain_lost(struct x11_display *d)
{
    if (d->present_drained || !atomic_load(&d->base.offline)) return;
    d->present_drained = true;
    for (struct x11_surface *s = d->surfaces; s; s = s->next) {
        if (s->base.presenter != YASL_PRIVATE_PRESENTER_GL &&
            s->base.presenter != YASL_PRIVATE_PRESENTER_CPU)
            continue;
        if (s->present_no_feedback) {
            yasl_private_surface_del_timer(&s->base, s->present_no_feedback);
            s->present_no_feedback = 0;
        }
        if (s->present_guard) {
            yasl_private_surface_del_timer(&s->base, s->present_guard);
            s->present_guard = 0;
        }
        struct x11_present_resolution out[X11_PRESENT_RING];
        pthread_mutex_lock(&s->present_lock);
        int n = x11_present_drain(&s->present, YASL_PRESENTED_UNTRACKED, out);
        present_mirror(s);
        pthread_mutex_unlock(&s->present_lock);
        if (s->shm_present) {
            s->shm_bufs[0].busy = false;
            s->shm_bufs[1].busy = false;
        }
        present_push(s, out, n);
    }
}

static bool place(struct yasl_surface *base, struct yasl_private_vector2i at);
static double display_refresh_ns(struct x11_display *d);
static void drag_end(struct x11_display *d, enum yasl_private_drag_end how);
static void drag_cancel(struct yasl_private_display *base);
static void schedule_redraw(struct yasl_surface *base);
static uint64_t paste_timeout(void *ud, yasl_private_timer_id id, uint64_t interval_ns);

static void leave(struct x11_display *d)
{
    if (--d->depth) return;
    while (d->dead) {
        struct x11_surface *s = d->dead;
        d->dead = s->dead_next;
        free(s);
    }
}

static void push(struct x11_surface *s, struct yasl_private_event event,
                 const char *text, size_t len)
{
    if (s->destroyed) return;
    if (text) {
        event.text.data = text;
        event.text.len = len;
    }
    event.surface = &s->base;
    input_queue_push(&s->input, &event);
}

static void note_time(struct x11_display *d, Time time)
{
    if (time != CurrentTime) d->last_time = time;
}

/* Xft.dpi of 96 is 1x. The scale is clamped to 1x through 4x; unset is 1x. */
static uint32_t scale_from_xft_dpi(Display *native)
{
    const char *value = XGetDefault(native, "Xft", "dpi");
    char *end = NULL;
    double dpi = value ? strtod(value, &end) : 0;
    if (!value || end == value || !isfinite(dpi) || dpi <= 0) return YASL_PRIVATE_SCALE_UNIT;
    double factor = dpi / 96.0;
    if (factor > 4.0) factor = 4.0;
    return yasl_scale_from_double(factor);
}

static unsigned long component(uint32_t color, unsigned long mask)
{
    if (unlikely(!mask)) return 0;
    unsigned shift = (unsigned)__builtin_ctzl(mask);
    unsigned long m = mask >> shift;
    return (((unsigned long)color * m + 127) / 255) << shift;
}

static void drag_set_hover(struct x11_display *d, struct x11_surface *s, struct yasl_private_vector2i pos)
{
    if (!d->drag.active) return;
    if (d->drag.hover && d->drag.hover != s) {
        struct x11_surface *old = d->drag.hover;
        struct yasl_private_vector2i old_pos = d->drag.hover_pos;
        d->drag.hover = NULL;
        if (!old->destroyed)
            yasl_private_surface_notify_drag(&old->base, YASL_PRIVATE_DRAG_LEAVE, old_pos);
        if (!d->drag.active || (s && s->destroyed)) return;
    }
    if (s && s->destroyed) return;
    d->drag.hover = s;
    d->drag.hover_pos = pos;
    if (s && !s->destroyed)
        yasl_private_surface_notify_drag(&s->base, YASL_PRIVATE_DRAG_OVER, pos);
}

static void drag_leave_hover(struct x11_display *d, struct x11_surface *s, struct yasl_private_vector2i pos)
{
    if (!d->drag.active || d->drag.hover != s) return;
    d->drag.hover = NULL;
    if (s && !s->destroyed)
        yasl_private_surface_notify_drag(&s->base, YASL_PRIVATE_DRAG_LEAVE, pos);
}

static void drag_drop_hover(struct x11_display *d)
{
    if (!d->drag.active) return;
    drag_end(d, YASL_PRIVATE_DRAG_DROPPED);
}

/* Xlib's error and IO handlers are process-wide. Open YASL displays are linked
 * here so the handlers can recognize their own errors and pass others on. */
static struct x11_display *open_displays;
static XErrorHandler previous_error_handler;
static XIOErrorHandler previous_io_handler;
static Display *shm_probe; /* Set while an MIT-SHM attach or pixmap creation awaits its result. */
static bool shm_probe_failed;
static unsigned char shm_probe_error;
static int yasl_private_x11_error_handler(Display *native, XErrorEvent *event);
static int yasl_private_x11_io_error_handler(Display *native);

static struct x11_display *display_for_native(Display *native)
{
    for (struct x11_display *d = open_displays; d; d = d->next_open)
        if (d->native == native) return d;
    return NULL;
}

static void display_register(struct x11_display *d)
{
    if (!open_displays) {
        previous_error_handler = XSetErrorHandler(yasl_private_x11_error_handler);
        previous_io_handler = XSetIOErrorHandler(yasl_private_x11_io_error_handler);
    }
    d->next_open = open_displays;
    open_displays = d;
}

static void display_unregister(struct x11_display *d)
{
    for (struct x11_display **p = &open_displays; *p; p = &(*p)->next_open) {
        if (*p != d) continue;
        *p = d->next_open;
        break;
    }
    d->next_open = NULL;
    if (open_displays) return;
    XSetErrorHandler(previous_error_handler);
    XSetIOErrorHandler(previous_io_handler);
    previous_error_handler = NULL;
    previous_io_handler = NULL;
}

/* Ignores asynchronous errors (BadWindow, BadDrawable, BadMatch) on a YASL
 * display. Close, destruction races, and speculative queries provoke them. */
static int yasl_private_x11_error_handler(Display *native, XErrorEvent *event)
{
    if (!display_for_native(event->display))
        return previous_error_handler ? previous_error_handler(native, event) : 0;
    if (event->display == shm_probe) {
        shm_probe_failed = true;
        shm_probe_error = event->error_code;
    }
    return 0;
}

/* Marks the display lost once and queues DISPLAY_LOST. The poll watch is removed
 * by prepare() or check(), on the thread that owns the loop, because this can run
 * on a GL thread. */
static void display_lost(struct x11_display *d)
{
    if (d->lost) return;
    d->lost = true;
    atomic_store(&d->base.offline, true);
    yasl_private_display_notify_event(&d->base, YASL_PRIVATE_EVENT_DISPLAY_LOST);
}

/* Xlib's default IO handler prints and exits before consulting the exit handler.
 * Returning here makes Xlib call the exit handler below, which returns to the caller. */
static int yasl_private_x11_io_error_handler(Display *native)
{
    if (display_for_native(native)) return 0;
    return previous_io_handler ? previous_io_handler(native) : 0;
}

static void yasl_private_x11_io_exit_handler(Display *native, void *user_data)
{
    (void)native;
    display_lost(user_data);
}

static struct x11_surface *surface_at_root_pos(struct x11_display *d, int rx, int ry, struct yasl_private_vector2i *out_pos)
{
    if (!d->native) return NULL;
    Window ignore_icon = d->drag.icon_window;
    Window ignore_carried = d->drag.carried ? d->drag.carried->window : None;

    for (struct x11_surface *s = d->surfaces; s; s = s->next) {
        if (s->destroyed || s->window == ignore_icon || s->window == ignore_carried) continue;
        int tx = 0, ty = 0;
        Window sub = None;
        if (XTranslateCoordinates(d->native, RootWindow(d->native, d->screen),
                                  s->window, rx, ry, &tx, &ty, &sub)) {
            if (tx >= 0 && ty >= 0 && tx < s->size.x && ty < s->size.y) {
                if (out_pos) *out_pos = (struct yasl_private_vector2i){tx, ty};
                return s;
            }
        }
    }
    return NULL;
}

/* Popups are prepended to the list, so the first live one is the topmost. */
static struct x11_surface *topmost_popup(struct x11_display *d)
{
    for (struct x11_surface *p = d->surfaces; p; p = p->next)
        if (p->is_popup && !p->destroyed) return p;
    return NULL;
}

#define POPUP_GRAB_MASK (ButtonPressMask | ButtonReleaseMask | PointerMotionMask | \
                         EnterWindowMask | LeaveWindowMask)

/* XI2 clients get their presses through an XI2 device grab; a core grab does not
 * deliver XI2 events to the grabbing client. */
static bool popup_grab_begin(struct x11_display *d, Window window)
{
    if (!d->xi2)
        return XGrabPointer(d->native, window, True, POPUP_GRAB_MASK, GrabModeAsync, GrabModeAsync,
                None, None, CurrentTime) == GrabSuccess;
    int device = 0;
    if (!XIGetClientPointer(d->native, window, &device)) return false;
    unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {0};
    XISetMask(bits, XI_ButtonPress);
    XISetMask(bits, XI_ButtonRelease);
    XISetMask(bits, XI_Motion);
    XISetMask(bits, XI_Enter);
    XISetMask(bits, XI_Leave);
    XIEventMask mask = {device, sizeof(bits), bits};
    if (XIGrabDevice(d->native, device, window, CurrentTime, None, GrabModeAsync, GrabModeAsync,
            True, &mask) != GrabSuccess)
        return false;
    d->popup_device = device;
    return true;
}

static void popup_grab_end(struct x11_display *d)
{
    if (d->xi2) XIUngrabDevice(d->native, d->popup_device, CurrentTime);
    else XUngrabPointer(d->native, CurrentTime);
}

/* Grabs the pointer for the topmost popup, so presses outside YASL windows reach it. */
static void popup_grab_update(struct x11_display *d)
{
    struct x11_surface *top = topmost_popup(d);
    if (!d->native || d->lost) return;
    if (d->popup_grab) popup_grab_end(d);
    d->popup_grab = top && popup_grab_begin(d, top->window);
    XFlush(d->native);
}

static void popup_dismiss_outside(struct x11_display *d, int root_x, int root_y)
{
    if (!d->popup_grab || surface_at_root_pos(d, root_x, root_y, NULL)) return;
    struct x11_surface *top = topmost_popup(d);
    if (top) yasl_private_surface_notify_close(&top->base);
}

/* The lowest pointer button held now, 1 to 5, or 0. Also returns the root position. */
static unsigned held_button(struct x11_display *d, Window window, int *root_x, int *root_y)
{
    Window root, child;
    int rx, ry, x, y;
    unsigned mask = 0;
    if (!d->native || !XQueryPointer(d->native, window, &root, &child, &rx, &ry, &x, &y, &mask))
        return 0;
    if (root_x) *root_x = rx;
    if (root_y) *root_y = ry;
    for (unsigned b = 1; b <= 5; b++)
        if (mask & (Button1Mask << (b - 1))) return b;
    return 0;
}

/* Whether the window manager lists want in _NET_SUPPORTED on the root. Reads a
 * bounded number of chunks so a malformed property cannot loop forever. */
static bool wm_supports(struct x11_display *d, Atom want)
{
    enum { WM_SUPPORTED_CHUNK = 1024, WM_SUPPORTED_PAGES = 4 };
    if (!d->native || !d->net_supported || !want) return false;
    Window root = RootWindow(d->native, d->screen);
    for (int page = 0; page < WM_SUPPORTED_PAGES; page++) {
        Atom actual;
        int format;
        unsigned long count = 0, left = 0;
        unsigned char *data = NULL;
        if (XGetWindowProperty(d->native, root, d->net_supported,
                (long)page * WM_SUPPORTED_CHUNK, WM_SUPPORTED_CHUNK, False, XA_ATOM,
                &actual, &format, &count, &left, &data) != Success) {
            if (data) XFree(data);
            return false;
        }
        bool valid = actual == XA_ATOM && format == 32;
        bool found = false;
        if (valid && data) {
            const Atom *atoms = (const Atom *)data;
            for (unsigned long i = 0; i < count && !found; i++)
                found = atoms[i] == want;
        }
        if (data) XFree(data);
        if (found) return true;
        if (!valid || !left || count == 0) return false;
    }
    return false;
}

static uint32_t modifiers(unsigned state)
{
    return ((state & ShiftMask) ? YASL_PRIVATE_MOD_SHIFT : 0) |
           ((state & ControlMask) ? YASL_PRIVATE_MOD_CTRL : 0) |
           ((state & Mod1Mask) ? YASL_PRIVATE_MOD_ALT : 0) |
           ((state & Mod4Mask) ? YASL_PRIVATE_MOD_SUPER : 0) |
           ((state & LockMask) ? YASL_PRIVATE_MOD_CAPS : 0) |
           ((state & Mod2Mask) ? YASL_PRIVATE_MOD_NUM_LOCK : 0);
}

static void pointer_info(struct x11_display *d, struct x11_pointer *p,
                         const XIDeviceInfo *info)
{
    p->id = info->deviceid;
    p->device = YASL_PRIVATE_PTR_DEV_MOUSE;
    p->tool = 0;
    p->buttons = 0;
    p->pressure.number = p->tilt_x.number = p->tilt_y.number = -1;
    p->rotation.number = p->distance.number = p->tangential.number = p->wheel.number = -1;
    p->scroll_x.number = p->scroll_y.number = -1;
    if (info->name) {
        for (const char *s = info->name; *s; s++) {
            if (!strncasecmp(s, "touchpad", 8) || !strncasecmp(s, "trackpad", 8)) {
                p->finger_scroll = true;
                break;
            }
        }
    }
    bool touch = false;
    for (int i = 0; i < info->num_classes; i++) {
        XIAnyClassInfo *c = info->classes[i];
        if (c->type == XITouchClass) touch = true;
        if (c->type != XIValuatorClass) continue;
        XIValuatorClassInfo *v = (XIValuatorClassInfo *)c;
        if (v->mode != XIModeAbsolute) continue;
        struct tablet_axis *axis = v->label == d->abs_pressure ? &p->pressure :
            v->label == d->abs_tilt_x ? &p->tilt_x :
            v->label == d->abs_tilt_y ? &p->tilt_y :
            v->label == d->abs_rotation ? &p->rotation :
            v->label == d->abs_distance ? &p->distance :
            v->label == d->abs_tangential ? &p->tangential :
            v->label == d->abs_wheel ? &p->wheel : NULL;
        if (axis) *axis = (struct tablet_axis){
            .number = v->number, .min = v->min, .max = v->max, .value = v->value, .valid = true};
    }
    for (int i = 0; i < info->num_classes; i++) {
        XIAnyClassInfo *c = info->classes[i];
        if (c->type != XIScrollClass) continue;
        XIScrollClassInfo *scroll = (XIScrollClassInfo *)c;
        struct x11_scroll_axis *axis = scroll->scroll_type == XIScrollTypeVertical ?
            &p->scroll_y : scroll->scroll_type == XIScrollTypeHorizontal ? &p->scroll_x : NULL;
        if (!axis) continue;
        *axis = (struct x11_scroll_axis){.number = scroll->number,
            .increment = scroll->increment, .type = scroll->scroll_type};
        for (int j = 0; j < info->num_classes; j++) {
            XIAnyClassInfo *vclass = info->classes[j];
            if (vclass->type != XIValuatorClass) continue;
            XIValuatorClassInfo *v = (XIValuatorClassInfo *)vclass;
            if (v->number == scroll->number) {
                axis->value = v->value;
                axis->initialized = axis->valid = true;
                break;
            }
        }
    }
    if (!touch && p->pressure.number >= 0) {
        p->device = YASL_PRIVATE_PTR_DEV_PEN;
        p->tool = 1;
        /* Xorg's Wacom and libinput drivers expose separate eraser devices.
         * Use the tool property when available, with the device name as a
         * fallback for servers (including Xwayland) without that property. */
        if (info->name) {
            for (const char *s = info->name; *s; s++)
                if (!strncasecmp(s, "eraser", 6)) { p->device = YASL_PRIVATE_PTR_DEV_ERASER; break; }
        }
    }
}

static struct x11_pointer *pointer_for(struct x11_display *d, int id)
{
    for (struct x11_pointer *p = d->pointers; p; p = p->next)
        if (p->id == id) return p;
    if (!d->native) return NULL;
    int count = 0;
    XIDeviceInfo *info = XIQueryDevice(d->native, id, &count);
    if (!info) return NULL;
    struct x11_pointer *p = count ? calloc(1, sizeof(*p)) : NULL;
    if (p) {
        pointer_info(d, p, info);
        if (p->device == YASL_PRIVATE_PTR_DEV_PEN || p->device == YASL_PRIVATE_PTR_DEV_ERASER) {
            Atom type;
            int format;
            unsigned long n, after;
            unsigned char *value = NULL;
            if (XIGetProperty(d->native, id, d->tool_type, 0, 1, False,
                    XA_ATOM, &type, &format, &n, &after, &value) == Success &&
                    type == XA_ATOM && format == 32 && n == 1 && value) {
                /* XIGetProperty packs format-32 values as uint32_t, unlike
                 * XGetWindowProperty's array of native-sized longs. */
                if (*(uint32_t *)value == d->eraser) p->device = YASL_PRIVATE_PTR_DEV_ERASER;
                else if (d->brush && *(uint32_t *)value == d->brush) p->tool = 3;
                else if (d->airbrush && *(uint32_t *)value == d->airbrush) p->tool = 4;
                else if (d->pencil && *(uint32_t *)value == d->pencil) p->tool = 5;
            }
            if (value) XFree(value);
        }
        p->next = d->pointers;
        d->pointers = p;
    }
    XIFreeDeviceInfo(info);
    return p;
}

static void clear_pointers(struct x11_display *d)
{
    while (d->pointers) {
        struct x11_pointer *p = d->pointers;
        d->pointers = p->next;
        free(p);
    }
}

static uint32_t update_axes(struct x11_pointer *p, const XIValuatorState *state)
{
    uint32_t changed = 0;
    const double *value = state->values;
    for (int i = 0; i < state->mask_len * 8; i++) {
        if (!XIMaskIsSet(state->mask, i)) continue;
        struct tablet_axis *axes[] = {&p->pressure, &p->tilt_x, &p->tilt_y, &p->rotation,
            &p->distance, &p->tangential, &p->wheel};
        const uint32_t bits[] = {YASL_PRIVATE_PEN_PRESSURE, YASL_PRIVATE_PEN_TILT,
            YASL_PRIVATE_PEN_TILT, YASL_PRIVATE_PEN_ROTATION, YASL_PRIVATE_PEN_DISTANCE,
            YASL_PRIVATE_PEN_TANGENTIAL, YASL_PRIVATE_PEN_WHEEL};
        for (unsigned a = 0; a < sizeof(axes) / sizeof(axes[0]); a++)
            if (axes[a]->number == i && isfinite(*value)) {
                axes[a]->value = *value;
                axes[a]->valid = true;
                changed |= bits[a];
            }
        value++;
    }
    return changed;
}

static void update_scroll(struct x11_pointer *p, const XIValuatorState *state,
                          struct yasl_private_pointer_event *out)
{
    const double *value = state->values;
    for (int i = 0; i < state->mask_len * 8; i++) {
        if (!XIMaskIsSet(state->mask, i)) continue;
        struct x11_scroll_axis *axes[] = {&p->scroll_x, &p->scroll_y};
        for (unsigned a = 0; a < 2; a++) {
            struct x11_scroll_axis *axis = axes[a];
            if (axis->number != i || !isfinite(*value)) continue;
            if (axis->initialized) {
                double delta = *value - axis->value;
                if (axis->increment != 0 && isfinite(delta)) {
                    double lines = delta / axis->increment;
                    if (a == 0) out->scroll.x += lines;
                    else out->scroll.y += lines;
                    if (lines != 0) {
                        out->scroll_valid |= 1u;
                        out->scroll_source = p->finger_scroll ? 2u : 1u;
                        out->scroll_phase = 2u;
                    }
                }
            }
            axis->value = *value;
            axis->initialized = true;
        }
        value++;
    }
}

static uint16_t pressure_value(const struct tablet_axis *a)
{
    if (a->number < 0 || !(a->max > a->min) || !a->valid || !isfinite(a->value)) return 0;
    double v = (a->value - a->min) / (a->max - a->min);
    return (uint16_t)lround(fmax(0, fmin(1, v)) * 65535);
}

static int8_t tilt_value(const struct tablet_axis *a)
{
    /* Xorg tablet tilt valuators are already in degrees. */
    return a->number < 0 || !a->valid || !isfinite(a->value) ? 0 :
        (int8_t)lround(fmax(-90, fmin(90, a->value)));
}

static enum yasl_private_pointer_button pointer_button(unsigned button)
{
    return button == 1 ? YASL_PRIVATE_BUTTON_PRIMARY :
           button == 2 ? YASL_PRIVATE_BUTTON_MIDDLE :
           button == 3 ? YASL_PRIVATE_BUTTON_SECONDARY :
           button >= 8 && button <= INT16_MAX ? (enum yasl_private_pointer_button)(button - 5) :
           YASL_PRIVATE_BUTTON_BACK;
}

static uint32_t pen_axes_valid(const struct x11_pointer *p)
{
    return (p->pressure.valid ? YASL_PRIVATE_PEN_PRESSURE : 0) |
           (p->tilt_x.valid || p->tilt_y.valid ? YASL_PRIVATE_PEN_TILT : 0) |
           (p->rotation.valid ? YASL_PRIVATE_PEN_ROTATION : 0) |
           (p->distance.valid ? YASL_PRIVATE_PEN_DISTANCE : 0) |
           (p->tangential.valid ? YASL_PRIVATE_PEN_TANGENTIAL : 0) |
           (p->wheel.valid ? YASL_PRIVATE_PEN_WHEEL : 0);
}

static double axis_normalized(const struct tablet_axis *axis)
{
    return axis->valid && axis->max > axis->min && isfinite(axis->value) ?
        fmax(0, fmin(1, (axis->value - axis->min) / (axis->max - axis->min))) : 0;
}

static void push_pen_sample(struct x11_surface *s, struct x11_pointer *p,
        unsigned action, double x, double y, uint32_t changed, unsigned changed_button)
{
    if (!p || (p->device != YASL_PRIVATE_PTR_DEV_PEN && p->device != YASL_PRIVATE_PTR_DEV_ERASER)) return;
    push(s, (struct yasl_private_event){.type = YASL_PRIVATE_EVENT_PEN,
        .pen = {
            .device_id = (uint64_t)(unsigned)p->id,
            .tool_id = 0, /* XI2 exposes source IDs, but not a stable per-tool serial. */
            .x = x, .y = y,
            .pressure = p->pressure.valid && p->pressure.max > p->pressure.min ?
                fmax(0, fmin(1, (p->pressure.value - p->pressure.min) /
                                     (p->pressure.max - p->pressure.min))) : 0,
            .tilt_x = p->tilt_x.valid ? fmax(-90, fmin(90, p->tilt_x.value)) : 0,
            .tilt_y = p->tilt_y.valid ? fmax(-90, fmin(90, p->tilt_y.value)) : 0,
            .rotation = p->rotation.valid ? p->rotation.value : 0,
            .distance = axis_normalized(&p->distance),
            .tangential = p->tangential.valid && p->tangential.max > p->tangential.min ?
                fmax(-1, fmin(1, 2 * axis_normalized(&p->tangential) - 1)) : 0,
            .wheel_degrees = p->wheel.valid ? p->wheel.value : 0,
            .axes_valid = pen_axes_valid(p), .axes_changed = changed,
            .buttons = p->buttons, .changed_button = changed_button,
            .in_contact = (p->buttons & YASL_PRIVATE_BUTTON_BIT(YASL_PRIVATE_BUTTON_PRIMARY)) != 0,
            .tool = p->device == YASL_PRIVATE_PTR_DEV_ERASER ? 2u : p->tool,
            .action = action,
        }}, NULL, 0);
}

static void xi_pointer_event(struct x11_surface *s, const XIDeviceEvent *ev)
{
    struct x11_display *d = (struct x11_display *)s->base.display;
    struct x11_pointer *p = pointer_for(d, ev->sourceid);
    struct yasl_private_event event = {
        .pointer = {
            .pos = {yasl_private_scale_to_device(ev->event_x, YASL_PRIVATE_SCALE_UNIT),
                    yasl_private_scale_to_device(ev->event_y, YASL_PRIVATE_SCALE_UNIT)},
            .device = p ? p->device : YASL_PRIVATE_PTR_DEV_MOUSE,
            .mods = modifiers(ev->mods.effective),
        },
    };
    uint32_t pen_changed = 0;
    if (p && (p->device == YASL_PRIVATE_PTR_DEV_PEN || p->device == YASL_PRIVATE_PTR_DEV_ERASER)) {
        pen_changed = update_axes(p, &ev->valuators);
        if (ev->evtype == XI_ButtonRelease && ev->detail == 1) {
            p->pressure.value = p->pressure.min;
            pen_changed |= p->pressure.valid ? YASL_PRIVATE_PEN_PRESSURE : 0;
        }
        if (ev->evtype == XI_ButtonPress || ev->evtype == XI_ButtonRelease) {
            enum yasl_private_pointer_button button = pointer_button(ev->detail);
            uint32_t mask = YASL_PRIVATE_BUTTON_BIT(button);
            if (ev->evtype == XI_ButtonPress) p->buttons |= mask;
            else p->buttons &= ~mask;
        }
        event.pointer.pen = (struct yasl_private_pointer_pen){
            pressure_value(&p->pressure), tilt_value(&p->tilt_x), tilt_value(&p->tilt_y)};
    }
    if (p) update_scroll(p, &ev->valuators, &event.pointer);
    if (ev->evtype == XI_Motion) {
        event.type = YASL_PRIVATE_EVENT_POINTER_MOTION;
        /* A locked pointer keeps its position; the app reads the raw delta. */
        if (s->relative) event.pointer.pos = s->relative_pos;
        if (d->raw_valid) {
            event.pointer.unaccel = d->raw_delta;
            if (s->relative) event.pointer.delta = d->raw_delta;
            d->raw_valid = false;
        }
    }
    else if (ev->detail >= 4 && ev->detail <= 7) {
        if (ev->evtype == XI_ButtonRelease) return;
        event.type = YASL_PRIVATE_EVENT_POINTER_SCROLL;
        if (ev->detail <= 5) event.pointer.scroll.y = ev->detail == 4 ? -1 : 1;
        else event.pointer.scroll.x = ev->detail == 6 ? -1 : 1;
        event.pointer.scroll_valid = 1u;
        event.pointer.scroll_source = p && p->finger_scroll ? 2u : 1u;
        event.pointer.scroll_phase = 2u;
    } else {
        event.type = ev->evtype == XI_ButtonPress ? YASL_PRIVATE_EVENT_POINTER_DOWN : YASL_PRIVATE_EVENT_POINTER_UP;
        event.pointer.button = pointer_button(ev->detail);
    }
    d->mods = event.pointer.mods;
    if (p && (p->device == YASL_PRIVATE_PTR_DEV_PEN || p->device == YASL_PRIVATE_PTR_DEV_ERASER) &&
        ev->detail != 4 && ev->detail != 5 && ev->detail != 6 && ev->detail != 7) {
        unsigned action = ev->evtype == XI_Motion ? YASL_PRIVATE_PEN_MOVE :
            ev->evtype == XI_ButtonPress ? (ev->detail == 1 ? YASL_PRIVATE_PEN_DOWN : YASL_PRIVATE_PEN_BUTTON) :
            (ev->detail == 1 ? YASL_PRIVATE_PEN_UP : YASL_PRIVATE_PEN_BUTTON);
        push_pen_sample(s, p, action, ev->event_x, ev->event_y, pen_changed,
                        ev->evtype == XI_Motion ? 0u : (unsigned)ev->detail);
    }
    push(s, event, NULL, 0);
    if (event.type == YASL_PRIVATE_EVENT_POINTER_MOTION && event.pointer.scroll_valid) {
        event.type = YASL_PRIVATE_EVENT_POINTER_SCROLL;
        event.pointer.pos = (struct yasl_private_vector2i){
            yasl_private_scale_to_device(ev->event_x, YASL_PRIVATE_SCALE_UNIT),
            yasl_private_scale_to_device(ev->event_y, YASL_PRIVATE_SCALE_UNIT)};
        push(s, event, NULL, 0);
    }
}

static void xi_event(struct x11_display *d, XGenericEventCookie *cookie)
{
    if (cookie->evtype == XI_ButtonPress || cookie->evtype == XI_ButtonRelease)
        note_time(d, ((const XIDeviceEvent *)cookie->data)->time);
    if (cookie->evtype == XI_HierarchyChanged || cookie->evtype == XI_DeviceChanged) {
        if (cookie->evtype == XI_DeviceChanged &&
            ((XIDeviceChangedEvent *)cookie->data)->reason == XISlaveSwitch) return;
        for (struct x11_pointer *p = d->pointers; p; p = p->next) {
            if (!p->buttons) continue;
            for (struct x11_surface *s = d->surfaces; s; s = s->next)
                push_pen_sample(s, p, YASL_PRIVATE_PEN_CANCEL, 0, 0, 0, 0);
        }
        clear_pointers(d);
        if (cookie->evtype == XI_HierarchyChanged &&
            (((XIHierarchyEvent *)cookie->data)->flags &
             (XISlaveRemoved | XIDeviceDisabled | XISlaveDetached | XIMasterRemoved))) {
            /* Removal/disable may interrupt a drag before a release arrives. */
            if (d->drag.active)
                drag_end(d, YASL_PRIVATE_DRAG_CANCELLED);
            d->raw_valid = false;
            for (struct x11_surface *s = d->surfaces; s; s = s->next)
                push(s, (struct yasl_private_event){.type = YASL_PRIVATE_EVENT_INPUT_RESET}, NULL, 0);
        }
        return;
    }
    if (cookie->evtype == XI_RawMotion) {
        const XIRawEvent *raw = cookie->data;
        double axes[2] = {0, 0};
        int axis_count = 0;
        /* A device may report one axis alone. raw_values holds only the set
         * bits, so count every set bit but keep only the two motion axes. */
        for (int i = 0, index = 0; i < raw->valuators.mask_len * 8; i++) {
            if (!XIMaskIsSet(raw->valuators.mask, i)) continue;
            if (i < 2) {
                double value = raw->raw_values[index];
                if (isfinite(value)) {
                    axes[i] = value;
                    axis_count++;
                }
            }
            index++;
        }
        if (axis_count) {
            d->raw_delta = (struct yasl_private_vector2d){axes[0], axes[1]};
            d->raw_valid = true;
        }
        return;
    }
    bool crossing = cookie->evtype == XI_Enter || cookie->evtype == XI_Leave;
    if (!crossing && cookie->evtype != XI_Motion && cookie->evtype != XI_ButtonPress &&
        cookie->evtype != XI_ButtonRelease) return;
    Window window = crossing ? ((XIEnterEvent *)cookie->data)->event :
                                ((XIDeviceEvent *)cookie->data)->event;
    struct x11_surface *s = d->surfaces;
    while (s && s->window != window) s = s->next;
    if (cookie->evtype == XI_ButtonPress && d->popup_grab) {
        const XIDeviceEvent *press = cookie->data;
        if (press->detail < 4 || press->detail > 7)  /* Wheel clicks are not presses. */
            popup_dismiss_outside(d, (int)round(press->root_x), (int)round(press->root_y));
    }
    if (cookie->evtype == XI_Motion && d->drag.active) {
        const XIDeviceEvent *mev = cookie->data;
        if (d->drag.carried)
            place(&d->drag.carried->base, d->drag.carry_offset);
        else if (d->drag.icon_window && d->native)
            XMoveWindow(d->native, d->drag.icon_window,
                        (int)round(mev->root_x) - d->drag.hotspot.x,
                        (int)round(mev->root_y) - d->drag.hotspot.y);
        struct yasl_private_vector2i hpos = {yasl_private_scale_to_device(mev->event_x, YASL_PRIVATE_SCALE_UNIT),
                                     yasl_private_scale_to_device(mev->event_y, YASL_PRIVATE_SCALE_UNIT)};
        struct x11_surface *hsurf = d->native ?
            surface_at_root_pos(d, (int)round(mev->root_x), (int)round(mev->root_y), &hpos) : s;
        drag_set_hover(d, hsurf, hpos);
    } else if (cookie->evtype == XI_Enter && d->drag.active) {
        const XIEnterEvent *eev = cookie->data;
        struct yasl_private_vector2i hpos = {yasl_private_scale_to_device(eev->event_x, YASL_PRIVATE_SCALE_UNIT),
                                     yasl_private_scale_to_device(eev->event_y, YASL_PRIVATE_SCALE_UNIT)};
        struct x11_surface *hsurf = d->native ?
            surface_at_root_pos(d, (int)round(eev->root_x), (int)round(eev->root_y), &hpos) : s;
        drag_set_hover(d, hsurf, hpos);
    } else if (cookie->evtype == XI_Leave && d->drag.active) {
        const XIEnterEvent *lev = cookie->data;
        struct yasl_private_vector2i lpos = {yasl_private_scale_to_device(lev->event_x, YASL_PRIVATE_SCALE_UNIT),
                                     yasl_private_scale_to_device(lev->event_y, YASL_PRIVATE_SCALE_UNIT)};
        drag_leave_hover(d, s, lpos);
    } else if (cookie->evtype == XI_ButtonRelease && d->drag.active) {
        drag_drop_hover(d);
    }
    if (!s || s->destroyed) return;
    if (!crossing) xi_pointer_event(s, cookie->data);
    else {
        const XIEnterEvent *ev = cookie->data;
        struct x11_pointer *p = pointer_for(d, ev->sourceid);
        if (p && cookie->evtype == XI_Leave) {
            p->pressure.value = p->pressure.min;
            if (p->pressure.valid) push_pen_sample(s, p, YASL_PRIVATE_PEN_LEAVE,
                    ev->event_x, ev->event_y, YASL_PRIVATE_PEN_PRESSURE, 0);
        } else if (p && (p->device == YASL_PRIVATE_PTR_DEV_PEN || p->device == YASL_PRIVATE_PTR_DEV_ERASER)) {
            push_pen_sample(s, p, YASL_PRIVATE_PEN_ENTER, ev->event_x, ev->event_y, 0, 0);
        }
        push(s, (struct yasl_private_event){
            .type = cookie->evtype == XI_Leave ? YASL_PRIVATE_EVENT_POINTER_LEAVE : YASL_PRIVATE_EVENT_POINTER_MOTION,
            .pointer = {
                .pos = {yasl_private_scale_to_device(ev->event_x, YASL_PRIVATE_SCALE_UNIT),
                        yasl_private_scale_to_device(ev->event_y, YASL_PRIVATE_SCALE_UNIT)},
                .device = p ? p->device : YASL_PRIVATE_PTR_DEV_MOUSE,
                .mods = modifiers(ev->mods.effective),
            },
        }, NULL, 0);
    }
}

static bool size_valid(struct yasl_private_vector2i size)
{
    return size.x > 0 && size.y > 0 && size.x <= 32767 && size.y <= 32767 &&
           (size_t)size.x <= SIZE_MAX / sizeof(uint32_t) / (size_t)size.y;
}

/* A shared image is written in place, so only 32-bit TrueColor 0xAARRGGBB layouts
 * qualify; other visuals take the converting XPutImage path. */
static bool shm_format_direct(const XImage *image, const Visual *visual)
{
    return visual->class == TrueColor && image->bits_per_pixel == 32 &&
           image->red_mask == 0xff0000 && image->green_mask == 0xff00 && image->blue_mask == 0xff;
}

/* Checks client-side ZPixmap format and row stride before allocating shared pixmaps. */
static bool shm_visual_direct(struct x11_display *d, const struct x11_surface *s,
                              struct yasl_private_vector2i size)
{
    if (!d->native || !s->visual || s->visual->class != TrueColor) return false;
    XShmSegmentInfo probe_info = {0};
    XImage *probe = XShmCreateImage(d->native, s->visual, (unsigned)s->visual_depth, ZPixmap,
                                    NULL, &probe_info, (unsigned)size.x, (unsigned)size.y);
    if (!probe) return false;
    bool direct = shm_format_direct(probe, s->visual) &&
                  probe->bytes_per_line == (int)((size_t)size.x * sizeof(uint32_t));
    probe->data = NULL;
    XDestroyImage(probe);
    return direct;
}

/* XShmAttach only queues the request, so the server's refusal arrives later as an
 * error. Sync around the attach to catch it here; on failure, detach and stop using SHM.
 * The sync after the detach consumes its error while the probe is disarmed. */
static bool shm_attach(struct x11_display *d, XShmSegmentInfo *info)
{
    XSync(d->native, False);
    shm_probe = d->native;
    shm_probe_failed = false;
    shm_probe_error = 0;
    bool queued = XShmAttach(d->native, info);
    XSync(d->native, False);
    shm_probe = NULL;
    if (queued && !shm_probe_failed && !d->lost) return true;
    if (!d->lost) {
        XShmDetach(d->native, info);
        XSync(d->native, False);
    }
    d->has_shm = false;
    return false;
}

static void shm_buf_free(struct x11_display *d, struct x11_shm_buf *buf)
{
    /* Free the pixmap before detaching SHM so the server drops its pixmap reference first;
     * any in-flight PresentPixmap retains its own server-side reference until completion. */
    if (buf->pixmap && d->native && !d->lost)
        XFreePixmap(d->native, buf->pixmap);
    if (buf->shm_info.shmaddr) {
        if (d->native && !d->lost)
            XShmDetach(d->native, &buf->shm_info);
        shmdt(buf->shm_info.shmaddr);
    }
    memset(buf, 0, sizeof(*buf));
    buf->shm_info.shmid = -1;
}

static bool shm_buf_alloc(struct x11_display *d, Window window, int depth,
                          struct yasl_private_vector2i size, struct x11_shm_buf *buf)
{
    memset(buf, 0, sizeof(*buf));
    buf->shm_info.shmid = -1;
    size_t bytes = (size_t)size.x * (size_t)size.y * sizeof(uint32_t);
    int shmid = shmget(IPC_PRIVATE, bytes, IPC_CREAT | 0600);
    if (shmid < 0) return false;
    void *addr = shmat(shmid, NULL, 0);
    /* Mark for kernel removal immediately so process exit or errors never leak the segment;
     * on Linux the server can still attach while this process retains its mapping. */
    shmctl(shmid, IPC_RMID, NULL);
    if (addr == (void *)-1) return false;
    buf->shm_info.shmid = shmid;
    buf->shm_info.shmaddr = (char *)addr;
    buf->shm_info.readOnly = False;
    if (!shm_attach(d, &buf->shm_info)) {
        shmdt(addr);
        memset(buf, 0, sizeof(*buf));
        buf->shm_info.shmid = -1;
        return false;
    }
    XSync(d->native, False);
    shm_probe = d->native;
    shm_probe_failed = false;
    shm_probe_error = 0;
    Pixmap pm = XShmCreatePixmap(d->native, window, buf->shm_info.shmaddr, &buf->shm_info,
                                 (unsigned)size.x, (unsigned)size.y, (unsigned)depth);
    XSync(d->native, False);
    shm_probe = NULL;
    if (!pm || shm_probe_failed || d->lost) {
        if (pm && !shm_probe_failed && !d->lost) XFreePixmap(d->native, pm);
        if (!d->lost) {
            XShmDetach(d->native, &buf->shm_info);
            XSync(d->native, False);
        }
        shmdt(addr);
        memset(buf, 0, sizeof(*buf));
        buf->shm_info.shmid = -1;
        if (shm_probe_failed && shm_probe_error != BadAlloc)
            d->shm_pixmaps = false;
        return false;
    }
    memset(addr, 0, bytes);
    buf->pixmap = pm;
    buf->pixels = (uint32_t *)addr;
    return true;
}

static bool resize(struct x11_surface *s, struct yasl_private_vector2i size)
{
    if (!size_valid(size))
        return false;
    if (s->base.presenter != YASL_PRIVATE_PRESENTER_CPU) {
        s->size = size;
        s->base.size = size;
        return true;
    }
    if ((s->shm_present || s->image) && size.x == s->size.x && size.y == s->size.y) return true;
    struct x11_display *d = (struct x11_display *)s->base.display;
    if (!d->native || d->lost) {
        s->size = size;
        s->base.size = size;
        return true;
    }
    uint64_t start = yasl_private_loop_now_ns();
    /* The presented frame goes with the old pixels. */
    s->presented = false;
    s->last_committed = -1;
    s->last_presented = -1;
    s->window_valid = false;
    s->skipped_damage = (struct yasl_private_damage_list){0};
    if (s->direct_acquired) {
        s->direct_stale = true;
        s->direct_acquired = false;
        s->acquired_idx = -1;
    }

    if (s->shm_present) {
        for (int i = 0; i < 2; i++) shm_buf_free(d, &s->shm_bufs[i]);
        s->shm_present = false;
        if (s->present_no_feedback && !atomic_load(&s->present_no_feedback_pending)) {
            yasl_private_surface_del_timer(&s->base, s->present_no_feedback);
            s->present_no_feedback = 0;
        }
    } else if (s->shm_active) {
        XShmDetach(d->native, &s->shm_info);
        if (s->image) XDestroyImage(s->image);
        if (s->shm_info.shmaddr) shmdt(s->shm_info.shmaddr);
        s->image = NULL;
        s->pixels = NULL;
        s->shm_active = false;
    } else {
        if (s->image) XDestroyImage(s->image);
        free(s->pixels);
        s->image = NULL;
        s->pixels = NULL;
    }

    if (d->present_opcode && atomic_load(&s->present_eid) && d->has_shm && d->shm_pixmaps &&
        s->window && shm_visual_direct(d, s, size)) {
        struct x11_shm_buf bufs[2];
        if (shm_buf_alloc(d, s->window, s->visual_depth, size, &bufs[0])) {
            if (shm_buf_alloc(d, s->window, s->visual_depth, size, &bufs[1])) {
                s->shm_bufs[0] = bufs[0];
                s->shm_bufs[1] = bufs[1];
                s->shm_present = true;
                s->size = size;
                s->base.size = size;
                s->base.scale_120 = d->scale_120;
                yasl_private_clock_note_resize(&s->clock, yasl_private_loop_now_ns() - start);
                return true;
            }
            shm_buf_free(d, &bufs[0]);
        }
        if (d->lost) return false;
    }

    XImage *image = NULL;
    uint32_t *pixels = NULL;
    bool shm_ok = false;
    if (d->has_shm) {
        size_t bytes = (size_t)size.x * (size_t)size.y * sizeof(uint32_t);
        s->shm_info.shmid = shmget(IPC_PRIVATE, bytes, IPC_CREAT | 0600);
        if (s->shm_info.shmid >= 0) {
            s->shm_info.shmaddr = (char *)shmat(s->shm_info.shmid, NULL, 0);
            if (s->shm_info.shmaddr != (char *)-1) {
                s->shm_info.readOnly = False;
                image = XShmCreateImage(d->native, s->visual,
                        (unsigned)s->visual_depth, ZPixmap,
                        s->shm_info.shmaddr, &s->shm_info,
                        (unsigned)size.x, (unsigned)size.y);
                if (image) {
                    shmctl(s->shm_info.shmid, IPC_RMID, NULL);
                    if (shm_format_direct(image, s->visual) &&
                            shm_attach(d, &s->shm_info)) {
                        pixels = (uint32_t *)s->shm_info.shmaddr;
                        memset(pixels, 0, bytes);
                        shm_ok = true;
                    } else {
                        XDestroyImage(image);
                        image = NULL;
                        shmdt(s->shm_info.shmaddr);
                        s->shm_info.shmaddr = NULL;
                    }
                } else {
                    shmdt(s->shm_info.shmaddr);
                    s->shm_info.shmaddr = NULL;
                    shmctl(s->shm_info.shmid, IPC_RMID, NULL);
                }
            } else {
                s->shm_info.shmaddr = NULL;
                shmctl(s->shm_info.shmid, IPC_RMID, NULL);
            }
        }
    }
    if (!shm_ok) {
        image = XCreateImage(d->native, s->visual,
                (unsigned)s->visual_depth, ZPixmap, 0, NULL,
                (unsigned)size.x, (unsigned)size.y, 32, 0);
        pixels = calloc((size_t)size.x * (size_t)size.y, sizeof(*pixels));
        if (!image || !pixels) {
            if (image) XDestroyImage(image);
            free(pixels);
            return false;
        }
        image->data = calloc((size_t)image->bytes_per_line, (size_t)size.y);
        if (!image->data) {
            XDestroyImage(image);
            free(pixels);
            return false;
        }
    }
    s->shm_active = shm_ok;
    s->image = image;
    s->pixels = pixels;
    s->size = size;
    s->base.size = size;
    s->base.scale_120 = d->scale_120;
    yasl_private_clock_note_resize(&s->clock, yasl_private_loop_now_ns() - start);
    return true;
}

/* Tells an XDND source how its drop ended. Call it once for each XdndDrop.
 * target is the window that took the data, or None. */
static void xdnd_finish(struct x11_display *d, Window source, Window target, bool success)
{
    if (!source || d->lost) return;
    XEvent finished = {0};
    finished.xclient = (XClientMessageEvent){
        .type = ClientMessage,
        .display = d->native,
        .window = source,
        .message_type = d->xdnd_finished,
        .format = 32,
        .data.l = {
            target,
            success ? 1 : 0,
            success ? d->xdnd_action_copy : None,
        },
    };
    XSendEvent(d->native, source, False, NoEventMask, &finished);
    XFlush(d->native);
}

/* True when a drop type carries text. Its data must be valid UTF-8. Other
 * drop types are delivered as bytes, unchecked. */
static bool drop_is_text(const char *mime)
{
    return !strcasecmp(mime, "UTF8_STRING") || !strncasecmp(mime, "text/", 5);
}

/* The most bytes that one receive may hold. */
static size_t receive_limit(const struct paste_request *r)
{
    return r->drop ? DROP_LIMIT : TEXT_LIMIT;
}

/* True when a property type and format fit this receive. A paste takes UTF-8 or
 * Latin-1 text. A drop takes any 8-bit data. */
static bool receive_format_ok(const struct paste_request *r, Atom actual, int format)
{
    if (format != 8) return false;
    return r->drop || actual == r->display->utf8 || actual == XA_STRING;
}

/* True when a complete payload may be delivered. Clipboard text and text drops
 * must be valid UTF-8. */
static bool receive_payload_ok(const struct paste_request *r, const char *data, size_t len)
{
    if (r->drop && !drop_is_text(r->mime)) return true;
    return !data || yasl_private_utf8_validate(data, len);
}

/* Ends an XDND drop. It delivers the data as a DROP event when the surface is
 * alive and the transfer worked. Then it answers the source. */
static void drop_complete(struct x11_display *d, struct paste_request *r,
        enum yasl_private_transfer_status status, const char *data, size_t len)
{
    struct x11_surface *s = r->target && !r->target->destroyed ? r->target : NULL;
    bool ok = s && status == YASL_PRIVATE_TRANSFER_OK && len > 0;
    if (ok) {
        struct yasl_private_event event = {.type = YASL_PRIVATE_EVENT_DROP};
        event.text.pos = r->pos;
        snprintf(event.text.mime, sizeof(event.text.mime), "%s", r->mime);
        push(s, event, data, len);
    }
    xdnd_finish(d, r->source, s ? s->window : None, ok);
}

static void cancel_pastes(struct x11_display *d, struct x11_surface *target)
{
    for (struct paste_request **p = &d->pastes; *p;) {
        struct paste_request *r = *p;
        if (target && r->target == target && !r->incr) {
            /* Keep the requestor window alive until the selection owner replies.
             * Some INCR owners write to it after the original surface is gone. */
            r->target = NULL;
            r->id = 0;
            p = &r->next;
        } else if (!target || r->target == target) {
            /* An INCR transfer in progress is abandoned; its owner times out.
             * An abandoned drop still tells its source that it failed. */
            *p = r->next;
            if (r->timeout) yasl_loop_del_timer(d->loop, r->timeout);
            if (r->drop && target) xdnd_finish(d, r->source, None, false);
            if (!d->lost) XDestroyWindow(d->native, r->window);
            free(r->buf);
            free(r);
        } else {
            p = &r->next;
        }
    }
}

/* Unlink a receive at *link and report its outcome. A paste completes its
 * request id on a live surface. A drop delivers its DROP event, then answers
 * its source. */
static void paste_complete(struct x11_display *d, struct paste_request **link,
        enum yasl_private_transfer_status status, const char *text, size_t len)
{
    struct paste_request *r = *link;
    *link = r->next;
    if (r->timeout) yasl_loop_del_timer(d->loop, r->timeout);
    XDestroyWindow(d->native, r->window);
    if (r->drop) drop_complete(d, r, status, text, len);
    else if (r->target && !r->target->destroyed)
        yasl_private_surface_complete_paste(&r->target->base, r->id, status, text, len);
    free(r->buf);
    free(r);
}

static uint64_t paste_timeout(void *ud, yasl_private_timer_id id, uint64_t interval_ns)
{
    (void)id;
    (void)interval_ns;
    struct paste_request *r = ud;
    struct x11_display *d = r->display;
    struct paste_request **p = &d->pastes;
    while (*p && *p != r) p = &(*p)->next;
    r->timeout = 0; /* The loop retires this one-shot timer after the callback. */
    if (*p) paste_complete(d, p, YASL_PRIVATE_TRANSFER_FAILED, NULL, 0);
    return 0;
}

/* Restart the stall timeout; an INCR transfer gets a fresh allowance per chunk. */
static void paste_rearm(struct paste_request *r)
{
    struct x11_display *d = r->display;
    if (r->timeout) yasl_loop_del_timer(d->loop, r->timeout);
    r->timeout = yasl_loop_add_timer(d->loop, PASTE_TIMEOUT_NS, paste_timeout, r);
}

/* Starts a receive on a new window that takes the data of a selection. The
 * window takes INCR chunks as PropertyNotify events. The request joins
 * d->pastes with a stall timeout. Returns NULL with errno set on failure. */
static struct paste_request *receive_new(struct x11_display *d, Atom selection,
        struct x11_surface *target, uint64_t id)
{
    struct paste_request *r = calloc(1, sizeof(*r));
    if (!r) { errno = ENOMEM; return NULL; }
    r->window = XCreateSimpleWindow(d->native, RootWindow(d->native, d->screen),
                                    0, 0, 1, 1, 0, 0, 0);
    if (!r->window) { free(r); errno = EIO; return NULL; }
    XSelectInput(d->native, r->window, PropertyChangeMask);
    r->display = d;
    r->target = target;
    r->selection = selection;
    r->id = id;
    errno = 0;
    r->timeout = yasl_loop_add_timer(d->loop, PASTE_TIMEOUT_NS, paste_timeout, r);
    if (!r->timeout) {
        XDestroyWindow(d->native, r->window);
        free(r);
        if (!errno) errno = ENOMEM;
        return NULL;
    }
    r->next = d->pastes;
    d->pastes = r;
    return r;
}

static void surface_destroy(struct yasl_surface *base)
{
    struct x11_surface *s = (struct x11_surface *)base;
    if (s->destroyed) return;
    struct x11_display *d = (struct x11_display *)base->display;
    if (d->drag.active) {
        if (d->drag.origin == s || d->drag.carried == s)
            drag_end(d, YASL_PRIVATE_DRAG_CANCELLED);
        else if (d->drag.hover == s)
            d->drag.hover = NULL;
    }
    if (d->xdnd.surface == s)
        d->xdnd.surface = NULL;
    if (d->compose_surface == s) {
        d->compose_surface = NULL;
        d->composing = false;
        d->compose_len = 0;
        d->compose_preedit[0] = '\0';
    }
    for (struct x11_surface *p = d->surfaces; p; p = p->next) {
        if (p->parent == s) p->parent = NULL;
    }
    s->destroyed = true;
    for (struct x11_surface **p = &d->surfaces; *p; p = &(*p)->next) {
        if (*p == s) { *p = s->next; break; }
    }
    if (s->is_popup) popup_grab_update(d);
    cancel_pastes(d, s);
    free(s->ime_preedit);
    s->ime_preedit = NULL;
    if (s->ic) XDestroyIC(s->ic);
#if YASL_HAS_EGL
    if (s->gl_context != EGL_NO_CONTEXT || s->gl_surface != EGL_NO_SURFACE) {
        pthread_mutex_lock(&d->egl_mutex);
        yasl_linux_egl_destroy_surface_context(&d->egl, &s->gl_surface, &s->gl_context,
                                               &s->gl_options);
        pthread_mutex_unlock(&d->egl_mutex);
    }
#endif
    /* Destroy the window before freeing SHM pixmaps so the server immediately aborts
     * pending PresentPixmap operations and drops its pixmap references before XShmDetach;
     * the server also frees the Present event context with the window. */
    if (d->native && !d->lost && s->window) {
        XDestroyWindow(d->native, s->window);
        s->window = None;
    }
    if (s->shm_present) {
        for (int i = 0; i < 2; i++) shm_buf_free(d, &s->shm_bufs[i]);
        s->shm_present = false;
    } else if (s->shm_active) {
        if (!d->lost) XShmDetach(d->native, &s->shm_info);
        if (s->image) XDestroyImage(s->image);
        if (s->shm_info.shmaddr) shmdt(s->shm_info.shmaddr);
        s->image = NULL;
        s->pixels = NULL;
        s->shm_active = false;
    } else {
        if (s->image) XDestroyImage(s->image);
        free(s->pixels);
        s->image = NULL;
        s->pixels = NULL;
    }
    if (d->native && !d->lost) {
        if (s->present_region) {
            xfixes_destroy_region(d->native, d->xfixes_opcode, s->present_region);
            s->present_region = 0;
        }
        if (s->gc) XFreeGC(d->native, s->gc);
        if (s->colormap) XFreeColormap(d->native, s->colormap);
    }
    s->present_region = 0;
    /* The waiting tokens do not yield events, because the common layer unregistered the
     * surface's events before surface_destroy() runs. */
    if (s->present_no_feedback) yasl_private_surface_del_timer(&s->base, s->present_no_feedback);
    s->present_no_feedback = 0;
    if (s->present_guard) yasl_private_surface_del_timer(&s->base, s->present_guard);
    s->present_guard = 0;
    pthread_mutex_destroy(&s->present_lock);
    input_queue_clear(&s->input);
    if (d->depth) {
        s->dead_next = d->dead;
        d->dead = s;
    } else free(s);
}

static void set_title(struct yasl_surface *base, const char *title)
{
    struct x11_surface *s = (struct x11_surface *)base;
    if (s->destroyed || !title) return;
    struct x11_display *d = (struct x11_display *)base->display;
    XStoreName(d->native, s->window, title);
    XChangeProperty(d->native, s->window, d->net_name, d->utf8, 8,
                    PropModeReplace, (const unsigned char *)title, (int)strlen(title));
}

static bool net_message(struct x11_surface *s, Atom type,
                        long a, long b, long c, long e, long f)
{
    struct x11_display *d = (struct x11_display *)s->base.display;
    XEvent event = {0};
    event.xclient = (XClientMessageEvent){
        .type = ClientMessage, .display = d->native, .window = s->window,
        .message_type = type, .format = 32, .data.l = {a, b, c, e, f},
    };
    return XSendEvent(d->native, RootWindow(d->native, d->screen), False,
                      SubstructureRedirectMask | SubstructureNotifyMask, &event) != 0;
}

/* A fixed-size window tells the window manager that its size is exact. */
static void set_fixed_size_hints(struct x11_display *d, Window window, struct yasl_private_vector2i size)
{
    XSizeHints size_hints = {.flags = PMinSize | PMaxSize,
        .min_width = size.x, .max_width = size.x,
        .min_height = size.y, .max_height = size.y};
    XSetWMNormalHints(d->native, window, &size_hints);
}

static bool surface_set_size(struct yasl_surface *base, struct yasl_private_vector2i size)
{
    struct x11_surface *s = (struct x11_surface *)base;
    struct x11_display *d = (struct x11_display *)base->display;
    /* The request is logical; the window is sized in device pixels. */
    struct yasl_private_vector2i px = {yasl_scale_device_px(size.x, s->base.scale_120),
                                       yasl_scale_device_px(size.y, s->base.scale_120)};
    if (s->destroyed || s->is_popup || px.x <= 0 || px.y <= 0 ||
        px.x > 32767 || px.y > 32767) {
        errno = EINVAL;
        return false;
    }
    if (!d->native || !s->window) { errno = ENODEV; return false; }
    /* Wait for an in-flight swap: an EGL window surface must not change size
     * while another thread draws into it. */
    bool locked = egl_enter(d, base);
    XResizeWindow(d->native, s->window, (unsigned)px.x, (unsigned)px.y);
    if (s->base.creation_flags & YASL_PRIVATE_SURFACE_FIXED_SIZE)
        set_fixed_size_hints(d, s->window, px);
    XFlush(d->native);
    egl_leave(d, locked);
    return true;
}

static bool surface_set_fullscreen(struct yasl_surface *base, bool enabled)
{
    struct x11_surface *s = (struct x11_surface *)base;
    struct x11_display *d = (struct x11_display *)base->display;
    if (s->destroyed || s->is_popup) { errno = EINVAL; return false; }
    if (!d->native || !s->window) { errno = ENODEV; return false; }
    if (!net_message(s, d->net_state, enabled ? 1 : 0, d->fullscreen, 0, 1, 0)) {
        errno = ENOTSUP;
        return false;
    }
    XFlush(d->native);
    return true;
}

static bool surface_set_maximized(struct yasl_surface *base, bool enabled)
{
    struct x11_surface *s = (struct x11_surface *)base;
    struct x11_display *d = (struct x11_display *)base->display;
    if (s->destroyed || s->is_popup) { errno = EINVAL; return false; }
    if (!d->native || !s->window) { errno = ENODEV; return false; }
    long action = enabled ? 1 : 0;
    if (!net_message(s, d->net_state, action, d->maximized_v, d->maximized_h, 1, 0)) {
        errno = ENOTSUP;
        return false;
    }
    XFlush(d->native);
    return true;
}

static bool surface_minimize(struct yasl_surface *base)
{
    struct x11_surface *s = (struct x11_surface *)base;
    struct x11_display *d = (struct x11_display *)base->display;
    if (s->destroyed || s->is_popup) { errno = EINVAL; return false; }
    if (!d->native || !s->window) { errno = ENODEV; return false; }
    if (!XIconifyWindow(d->native, s->window, d->screen)) { errno = ENOTSUP; return false; }
    XFlush(d->native);
    return true;
}

static bool movable_toplevel(struct yasl_surface *base, struct x11_surface **out,
                             struct x11_display **display)
{
    struct x11_surface *s = (struct x11_surface *)base;
    struct x11_display *d = (struct x11_display *)base->display;
    if (s->destroyed || s->is_popup) { errno = EINVAL; return false; }
    if (!d->native || !s->window) { errno = ENODEV; return false; }
    *out = s;
    *display = d;
    return true;
}

/* Sends _NET_WM_MOVERESIZE with the EWMH direction for a YASL_EDGE_* mask, or
 * 8 for a move when edges is 0. */
static bool surface_start_interactive_move_resize(struct yasl_surface *base, unsigned edges)
{
    struct x11_surface *s;
    struct x11_display *d;
    if (!movable_toplevel(base, &s, &d)) return false;
    long dir;
    switch (edges) {
    case 0:                                  dir = 8; break;
    case YASL_EDGE_TOP | YASL_EDGE_LEFT:     dir = 0; break;
    case YASL_EDGE_TOP:                      dir = 1; break;
    case YASL_EDGE_TOP | YASL_EDGE_RIGHT:    dir = 2; break;
    case YASL_EDGE_RIGHT:                    dir = 3; break;
    case YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT: dir = 4; break;
    case YASL_EDGE_BOTTOM:                   dir = 5; break;
    case YASL_EDGE_BOTTOM | YASL_EDGE_LEFT:  dir = 6; break;
    case YASL_EDGE_LEFT:                     dir = 7; break;
    default: errno = EINVAL; return false;
    }
    int rx, ry;
    unsigned button = held_button(d, s->window, &rx, &ry);
    if (!button) { errno = ESTALE; return false; }
    if (!wm_supports(d, d->net_moveresize)) { errno = ENOTSUP; return false; }
    XUngrabPointer(d->native, CurrentTime);
    if (!net_message(s, d->net_moveresize, rx, ry, dir, button, 1)) { errno = ENOTSUP; return false; }
    XFlush(d->native);
    return true;
}

static bool surface_get_position(const struct yasl_surface *base, struct yasl_private_vector2i *out)
{
    struct x11_surface *s = (struct x11_surface *)base;
    struct x11_display *d = (struct x11_display *)base->display;
    if (!out || s->destroyed || !d->native || !s->window) { errno = EINVAL; return false; }
    Window child = None;
    int x = 0, y = 0;
    if (!XTranslateCoordinates(d->native, s->window, RootWindow(d->native, d->screen),
                               0, 0, &x, &y, &child)) {
        errno = ENOTSUP;
        return false;
    }
    out->x = yasl_scale_logical_px(x, s->base.scale_120);
    out->y = yasl_scale_logical_px(y, s->base.scale_120);
    return true;
}

static size_t utf8_offset_for_chars(const char *text, size_t len, int chars)
{
    size_t at = 0;
    while (at < len && chars-- > 0) {
        unsigned char c = (unsigned char)text[at];
        size_t step = c < 0x80 ? 1 : (c < 0xe0 ? 2 : (c < 0xf0 ? 3 : 4));
        if (step > len - at) step = 1;
        at += step;
    }
    return at;
}

static size_t utf8_encode(char *out, uint32_t cp)
{
    if (!cp || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) cp = 0xfffd;
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xc0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3f));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xe0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
        out[2] = (char)(0x80 | (cp & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
    out[3] = (char)(0x80 | (cp & 0x3f));
    return 4;
}

static char *xim_text_dup(const XIMText *text, size_t *len)
{
    *len = 0;
    if (!text) return NULL;
    const void *source = text->encoding_is_wchar
            ? (const void *)text->string.wide_char
            : (const void *)text->string.multi_byte;
    if (!source) return NULL;
    /* XIMText.length is an unsigned short, so four bytes per scalar cannot
     * overflow size_t on the supported X11 targets. */
    size_t cap = (size_t)text->length * 4 + 1;
    char *out = malloc(cap);
    if (!out) return NULL;
    size_t used = 0;
    if (text->encoding_is_wchar) {
        const wchar_t *src = text->string.wide_char;
        for (unsigned i = 0; i < text->length; i++) {
            uint32_t cp = (uint32_t)src[i];
            used += utf8_encode(out + used, cp);
        }
    } else {
        const char *src = text->string.multi_byte;
        mbstate_t state = {0};
        size_t consumed_bytes = 0;
        size_t max_bytes = (size_t)text->length * MB_LEN_MAX;
        unsigned converted = 0;
        while (converted < text->length && consumed_bytes < max_bytes) {
            wchar_t wc = 0;
            size_t result = mbrtowc(&wc, src + consumed_bytes, 1, &state);
            if (result == (size_t)-1) { free(out); return NULL; }
            consumed_bytes++;
            if (result == (size_t)-2) continue;
            if (result == 0) {
                /* The public UTF-8 event payload cannot contain an embedded NUL. */
                wc = (wchar_t)0xfffd;
                state = (mbstate_t){0};
            }
            used += utf8_encode(out + used, (uint32_t)wc);
            converted++;
        }
        if (converted != text->length) { free(out); return NULL; }
    }
    out[used] = '\0';
    if (!yasl_private_utf8_validate(out, used)) { free(out); return NULL; }
    *len = used;
    return out;
}

static void xim_preedit_done(XIM im, XPointer client_data, XPointer call_data)
{
    (void)im;
    (void)call_data;
    struct x11_surface *s = (struct x11_surface *)client_data;
    if (s->destroyed) return;
    free(s->ime_preedit);
    s->ime_preedit = NULL;
    s->ime_cursor_begin = s->ime_cursor_end = -1;
    yasl_private_surface_notify_composition(&s->base, NULL, -1, -1);
}

static int xim_preedit_start(XIM im, XPointer client_data, XPointer call_data)
{
    (void)im;
    (void)client_data;
    (void)call_data;
    return -1; /* Accept preedit strings of any length. */
}

static void xim_preedit_draw(XIM im, XPointer client_data, XPointer call_data)
{
    (void)im;
    struct x11_surface *s = (struct x11_surface *)client_data;
    XIMPreeditDrawCallbackStruct *draw = (XIMPreeditDrawCallbackStruct *)call_data;
    if (s->destroyed || !draw || draw->chg_first < 0 || draw->chg_length < 0) return;
    size_t old_len = s->ime_preedit ? strlen(s->ime_preedit) : 0;
    size_t new_len = old_len;
    bool has_string = draw->text && (draw->text->encoding_is_wchar
            ? draw->text->string.wide_char != NULL
            : draw->text->string.multi_byte != NULL);
    if (has_string) {
        const char *old_text = s->ime_preedit ? s->ime_preedit : "";
        size_t first = utf8_offset_for_chars(old_text, old_len, draw->chg_first);
        size_t after = first + utf8_offset_for_chars(old_text + first,
                old_len - first, draw->chg_length);
        size_t insert_len = 0;
        char *insert = xim_text_dup(draw->text, &insert_len);
        if (!insert) return;
        if (insert_len > SIZE_MAX - (old_len - (after - first)) - 1) {
            free(insert);
            return;
        }
        new_len = old_len - (after - first) + insert_len;
        char *updated = malloc(new_len + 1);
        if (!updated) { free(insert); return; }
        if (first) memcpy(updated, old_text, first);
        if (insert_len) memcpy(updated + first, insert, insert_len);
        if (old_len > after) memcpy(updated + first + insert_len, old_text + after,
                                     old_len - after);
        updated[new_len] = '\0';
        free(insert);
        free(s->ime_preedit);
        s->ime_preedit = new_len ? updated : (free(updated), NULL);
    }
    int caret = draw->caret < 0 ? -1 : (int)utf8_offset_for_chars(
            s->ime_preedit ? s->ime_preedit : "", new_len, draw->caret);
    s->ime_cursor_begin = s->ime_cursor_end = caret;
    yasl_private_surface_notify_composition(&s->base, s->ime_preedit, caret, caret);
}

static void xim_preedit_caret(XIM im, XPointer client_data, XPointer call_data)
{
    (void)im;
    struct x11_surface *s = (struct x11_surface *)client_data;
    XIMPreeditCaretCallbackStruct *caret = (XIMPreeditCaretCallbackStruct *)call_data;
    if (s->destroyed || !caret || !s->ime_preedit) return;
    int offset = caret->position < 0 ? -1 : (int)utf8_offset_for_chars(
            s->ime_preedit, strlen(s->ime_preedit), caret->position);
    s->ime_cursor_begin = s->ime_cursor_end = offset;
    yasl_private_surface_notify_composition(&s->base, s->ime_preedit, offset, offset);
}

static XIC create_ic(struct x11_display *d, struct x11_surface *s)
{
    if (!d->im) return NULL;
    union {
        int (*start)(XIM, XPointer, XPointer);
        XIMProc proc;
    } start_proc = {.start = xim_preedit_start};
    XIMCallback start = {.client_data = (XPointer)s,
        .callback = start_proc.proc};
    XIMCallback done = {.client_data = (XPointer)s, .callback = xim_preedit_done};
    XIMCallback draw = {.client_data = (XPointer)s, .callback = xim_preedit_draw};
    XIMCallback caret = {.client_data = (XPointer)s, .callback = xim_preedit_caret};
    XVaNestedList preedit = XVaCreateNestedList(0,
            XNPreeditStartCallback, &start,
            XNPreeditDoneCallback, &done,
            XNPreeditDrawCallback, &draw,
            XNPreeditCaretCallback, &caret, NULL);
    XIC ic = preedit ? XCreateIC(d->im,
            XNInputStyle, XIMPreeditCallbacks | XIMStatusNothing,
            XNPreeditAttributes, preedit,
            XNClientWindow, s->window, XNFocusWindow, s->window, NULL) : NULL;
    if (preedit) XFree(preedit);
    if (!ic)
        ic = XCreateIC(d->im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                XNClientWindow, s->window, XNFocusWindow, s->window, NULL);
    return ic;
}

static void cpu_present_setup(struct x11_display *d, struct x11_surface *s,
                              struct yasl_private_vector2i px)
{
    if (s->base.presenter != YASL_PRIVATE_PRESENTER_CPU || !d->native || !s->window)
        return;
    if (!d->present_opcode || !d->has_shm || !d->shm_pixmaps || !shm_visual_direct(d, s, px))
        return;
    present_listen(d, s);
    if (atomic_load(&s->present_eid) && d->xfixes_opcode && d->xfixes_major >= 2)
        s->present_region = xfixes_create_region(d->native, d->xfixes_opcode);
}

static struct yasl_surface *create_toplevel_visual(struct yasl_private_display *base,
        const struct yasl_private_window_spec *spec, Visual *visual, int depth,
        enum yasl_private_presenter presenter)
{
    if (!spec) return NULL;
    struct x11_display *d = (struct x11_display *)base;
    /* Logical creation sizes become device pixels. */
    struct yasl_private_vector2i px = {yasl_scale_device_px(spec->size.x, d->scale_120),
                                       yasl_scale_device_px(spec->size.y, d->scale_120)};
    if (!size_valid(px)) return NULL;
    struct x11_surface *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    if (pthread_mutex_init(&s->present_lock, NULL)) { free(s); return NULL; }
    s->acquired_idx = -1;
    s->last_committed = -1;
    s->last_presented = -1;
    s->base.display = base;
    s->base.creation_flags = spec->flags | (spec->external_gpu ? 0u : YASL_PRIVATE_SURFACE_CPU);
    s->base.presenter = presenter;
    s->tearing = spec->tearing;
    s->clock.refresh_ns = d->refresh_ns;
    s->base.state = (spec->flags & YASL_PRIVATE_SURFACE_UNDECORATED) ? YASL_PRIVATE_STATE_CSD : 0;
    if (spec->flags & YASL_PRIVATE_SURFACE_HIDDEN) s->base.state |= YASL_PRIVATE_STATE_SUSPENDED;
    if (!visual) visual = DefaultVisual(d->native, d->screen);
    if (!depth) depth = DefaultDepth(d->native, d->screen);
    s->visual = visual;
    s->visual_depth = depth;
    s->colormap = XCreateColormap(d->native, RootWindow(d->native, d->screen), visual, AllocNone);
    XSetWindowAttributes attrs = {.colormap = s->colormap, .border_pixel = 0, .background_pixel = 0};
    s->window = XCreateWindow(d->native, RootWindow(d->native, d->screen), 0, 0,
            (unsigned)px.x, (unsigned)px.y, 0, depth, InputOutput,
            visual, CWBorderPixel | CWBackPixel | CWColormap, &attrs);
    if (!s->window) {
        surface_destroy(&s->base);
        errno = ENODEV;
        return NULL;
    }
    cpu_present_setup(d, s, px);
    if (!resize(s, px)) {
        surface_destroy(&s->base);
        return NULL;
    }
    s->base.native_handle = (void *)(uintptr_t)s->window;
    s->base.size = s->size;
    s->base.scale_120 = d->scale_120;
    XGCValues gcv = {.graphics_exposures = False};
    s->gc = XCreateGC(d->native, s->window, GCGraphicsExposures, &gcv);
    XSelectInput(d->native, s->window, ExposureMask | StructureNotifyMask |
            FocusChangeMask | KeyPressMask | KeyReleaseMask | PropertyChangeMask |
            (d->xi2 ? 0 : ButtonPressMask | ButtonReleaseMask |
                           PointerMotionMask | LeaveWindowMask | EnterWindowMask));
    if (d->xi2) {
        unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {0};
        XISetMask(bits, XI_Motion);
        XISetMask(bits, XI_ButtonPress);
        XISetMask(bits, XI_ButtonRelease);
        XISetMask(bits, XI_Enter);
        XISetMask(bits, XI_Leave);
        XIEventMask mask = {XIAllMasterDevices, sizeof(bits), bits};
        XISelectEvents(d->native, s->window, &mask, 1);
    }
    XSetWMProtocols(d->native, s->window, &d->delete_window, 1);
    if (spec->flags & YASL_PRIVATE_SURFACE_UNDECORATED) {
        /* MWM_HINTS_DECORATIONS: only the decorations field is set, so the
         * functions stay enabled. */
        struct { unsigned long flags, functions, decorations; long input_mode; unsigned long status; } hints = {
            .flags = 2, .decorations = 0,
        };
        XChangeProperty(d->native, s->window, d->motif_hints, d->motif_hints, 32,
                        PropModeReplace, (unsigned char *)&hints, 5);
    }
    if (spec->flags & YASL_PRIVATE_SURFACE_FIXED_SIZE) set_fixed_size_hints(d, s->window, px);
    XClassHint hint = { .res_name = d->app_id, .res_class = d->app_id };
    XSetClassHint(d->native, s->window, &hint);
    Atom xdnd_version = 5;
    XChangeProperty(d->native, s->window, d->xdnd_aware, XA_ATOM, 32,
                    PropModeReplace, (unsigned char *)&xdnd_version, 1);
    s->ic = create_ic(d, s);
    s->next = d->surfaces;
    d->surfaces = s;
    set_title(&s->base, spec->title ? spec->title : "YASL");
    if (spec->fullscreen) {
        XChangeProperty(d->native, s->window, d->net_state, XA_ATOM, 32,
                PropModeReplace, (unsigned char *)&d->fullscreen, 1);
        s->base.state |= YASL_PRIVATE_STATE_FULLSCREEN;
    } else if (spec->maximized) {
        Atom states[2] = {d->maximized_v, d->maximized_h};
        XChangeProperty(d->native, s->window, d->net_state, XA_ATOM, 32,
                PropModeReplace, (unsigned char *)states, 2);
        s->base.state |= YASL_PRIVATE_STATE_MAXIMIZED;
    }
    if (!(spec->flags & YASL_PRIVATE_SURFACE_HIDDEN)) XMapWindow(d->native, s->window);
    XFlush(d->native);
    return &s->base;
}

static struct yasl_surface *create_toplevel(struct yasl_private_display *base,
        const struct yasl_private_window_spec *spec, void *graphics_device)
{
    if (!spec) return NULL;
    if (graphics_device) { errno = ENOTSUP; return NULL; }
    struct x11_display *d = (struct x11_display *)base;
    /* CPU windows keep alpha when the server has a 32-bit visual. */
    Visual *visual = !spec->external_gpu && d->argb_visual ? d->argb_visual : NULL;
    int depth = visual ? d->argb_depth : 0;
    return create_toplevel_visual(base, spec, visual, depth,
        spec->external_gpu ? YASL_PRIVATE_PRESENTER_NONE : YASL_PRIVATE_PRESENTER_CPU);
}

#if YASL_HAS_EGL
static bool egl_open(struct x11_display *d)
{
    pthread_mutex_lock(&d->egl_mutex);
    bool ok = d->egl.initialized;
    if (!ok) {
#ifdef EGL_PLATFORM_X11_KHR
        EGLenum platform = EGL_PLATFORM_X11_KHR;
#elif defined(EGL_PLATFORM_X11_EXT)
        EGLenum platform = EGL_PLATFORM_X11_EXT;
#else
        EGLenum platform = 0;
#endif
        ok = yasl_linux_egl_display_open(&d->egl, platform, d->native);
        if (!ok) errno = ENOTSUP;
    }
    pthread_mutex_unlock(&d->egl_mutex);
    return ok;
}

/* The caller holds d->egl_mutex, so no other thread can use EGL until the
 * surface is complete. Release it before surface_destroy(), which takes it. */
static struct yasl_surface *create_gl_surface_locked(struct yasl_private_display *base,
        const struct yasl_private_window_spec *spec, const int *attrs,
        struct yasl_surface *share)
{
    struct x11_display *d = (struct x11_display *)base;
    struct yasl_private_gl_options options;
    struct yasl_surface *base_surface = NULL;
    if (!yasl_private_gl_parse_options(attrs, &options)) { errno = EINVAL; goto fail; }
    if (options.srgb && !yasl_linux_egl_has_extension(&d->egl, "EGL_KHR_gl_colorspace")) {
        errno = ENOTSUP;
        goto fail;
    }
    EGLContext share_context = EGL_NO_CONTEXT;
    if (share) {
        struct x11_surface *shared = (struct x11_surface *)share;
        if (share->display != base || shared->base.presenter != YASL_PRIVATE_PRESENTER_GL ||
            shared->gl_context == EGL_NO_CONTEXT) {
            errno = EINVAL;
            goto fail;
        }
        share_context = shared->gl_context;
    }
    EGLConfig config = NULL;
    EGLint visual_id = 0;
    if (!yasl_linux_egl_choose_config(&d->egl, &options, &config, &visual_id)) {
        errno = ENOTSUP;
        goto fail;
    }
    XVisualInfo visual_query = {.visualid = (VisualID)visual_id};
    int visual_count = 0;
    XVisualInfo *visual_info = XGetVisualInfo(d->native, VisualIDMask, &visual_query, &visual_count);
    if (!visual_info || !visual_count) {
        if (visual_info) XFree(visual_info);
        errno = ENODEV;
        goto fail;
    }
    Visual *visual = visual_info[0].visual;
    int depth = visual_info[0].depth;
    struct yasl_private_window_spec gl_spec = *spec;
    gl_spec.external_gpu = true;
    gl_spec.flags &= ~YASL_PRIVATE_SURFACE_CPU;
    base_surface = create_toplevel_visual(base, &gl_spec, visual, depth,
                                          YASL_PRIVATE_PRESENTER_GL);
    XFree(visual_info);
    if (!base_surface) {
        errno = ENODEV;
        goto fail;
    }
    struct x11_surface *s = (struct x11_surface *)base_surface;
    s->gl_options = options;
    /* Tearing bypasses the refresh, so it asks EGL for immediate swaps; EGL initializes new
     * window surfaces to swap interval 1 until gl_make_current() applies s->swap_interval. */
    s->swap_interval = spec->tearing ? 0 : 1;
    s->applied_swap_interval = 1;
    s->swap_min = 0;
    s->swap_max = INT_MAX;
    yasl_linux_egl_config_swap_range(&d->egl, config, &s->swap_min, &s->swap_max);
    errno = 0;
    s->gl_surface = yasl_linux_egl_create_window_surface(
        &d->egl, config, &options, (void *)(uintptr_t)s->window);
    if (s->gl_surface == EGL_NO_SURFACE) {
        if (!errno) errno = ENODEV;
        goto fail;
    }
    s->gl_context = yasl_linux_egl_create_context(&d->egl, config, &options, share_context);
    if (s->gl_context == EGL_NO_CONTEXT) {
        errno = ENOTSUP;
        goto fail;
    }
    pthread_mutex_unlock(&d->egl_mutex);
    return base_surface;

fail:
    pthread_mutex_unlock(&d->egl_mutex);
    if (base_surface) surface_destroy(base_surface);
    return NULL;
}

static struct yasl_surface *create_gl_surface(struct yasl_private_display *base,
        const struct yasl_private_window_spec *spec, const int *attrs,
        struct yasl_surface *share)
{
    if (!spec) { errno = EINVAL; return NULL; }
    struct x11_display *d = (struct x11_display *)base;
    if (!egl_open(d)) return NULL;
    pthread_mutex_lock(&d->egl_mutex);
    if (!d->egl.initialized) {
        pthread_mutex_unlock(&d->egl_mutex);
        errno = ENOTSUP;
        return NULL;
    }
    return create_gl_surface_locked(base, spec, attrs, share);
}

static bool gl_make_current(struct yasl_private_display *base, struct yasl_surface *surface)
{
    struct x11_display *d = (struct x11_display *)base;
    pthread_mutex_lock(&d->egl_mutex);
    bool ok = false;
    if (!surface) {
        /* Without EGL there is no context to detach. */
        ok = yasl_linux_egl_make_current(&d->egl, EGL_NO_SURFACE, EGL_NO_CONTEXT, NULL);
    } else {
        struct x11_surface *s = (struct x11_surface *)surface;
        if (!d->egl.initialized) {
            errno = ENOTSUP;
        } else if (surface->display != base || s->base.presenter != YASL_PRIVATE_PRESENTER_GL ||
                   s->gl_context == EGL_NO_CONTEXT) {
            errno = EINVAL;
        } else if (yasl_linux_egl_make_current(&d->egl, s->gl_surface, s->gl_context,
                                               &s->gl_options)) {
            if (yasl_linux_egl_swap_interval(&d->egl, s->swap_interval))
                s->applied_swap_interval = s->swap_interval;
            ok = true;
        }
    }
    pthread_mutex_unlock(&d->egl_mutex);
    return ok;
}

static yasl_private_gl_proc gl_get_proc_address(struct yasl_private_display *base, const char *name)
{
    struct x11_display *d = (struct x11_display *)base;
    if (!name || !d) return NULL;
    pthread_mutex_lock(&d->egl_mutex);
    bool ready = d->egl.initialized;
    pthread_mutex_unlock(&d->egl_mutex);
    if (!ready) return NULL;
    return yasl_linux_egl_get_proc_address(name);
}

static bool gl_swap_interval(struct yasl_private_display *base, struct yasl_surface *surface, int interval)
{
    struct x11_display *d = (struct x11_display *)base;
    struct x11_surface *s = (struct x11_surface *)surface;
    if (!surface || surface->display != base || s->base.presenter != YASL_PRIVATE_PRESENTER_GL) {
        errno = EINVAL;
        return false;
    }
    pthread_mutex_lock(&d->egl_mutex);
    if (!d->egl.initialized) {
        pthread_mutex_unlock(&d->egl_mutex);
        errno = ENOTSUP;
        return false;
    }
    s->swap_interval = interval;
    /* EGL applies the interval to the calling thread's draw surface, so apply it now
     * only when this surface is current here; otherwise gl_make_current applies it. */
    bool ok = true;
    if (yasl_linux_egl_is_current_surface(s->gl_surface)) {
        ok = yasl_linux_egl_swap_interval(&d->egl, interval);
        if (ok) s->applied_swap_interval = interval;
    }
    pthread_mutex_unlock(&d->egl_mutex);
    return ok;
}

/* Mesa's DRI3 loader numbers the swaps of an EGL drawable 1, 2, 3, ... as Present serials.
 * Zink presents through Mesa's Vulkan X11 WSI, which restarts the serials with each
 * swapchain, and other EGL implementations number them in unknown ways, so only Mesa DRI
 * drivers other than zink are tracked. */
static bool present_trackable(const struct x11_display *d)
{
    return d->present_opcode && d->egl.mesa_dri;
}

/* True when a swap of the surface waits for a refresh. EGL clamps applied_swap_interval
 * to the config's range, so under vblank_mode=0 Mesa sends interval 1 swaps with
 * PresentOptionAsync. The caller holds egl_mutex. */
static bool swap_synced(const struct x11_surface *s)
{
    int interval = s->applied_swap_interval;
    if (interval > s->swap_max) interval = s->swap_max;
    if (interval < s->swap_min) interval = s->swap_min;
    return interval >= 1;
}

static bool gl_swap_buffers(struct yasl_private_display *base, struct yasl_surface *surface,
                            uint64_t token, bool *claimed)
{
    struct x11_display *d = (struct x11_display *)base;
    struct x11_surface *s = (struct x11_surface *)surface;
    if (!surface || surface->display != base || s->base.presenter != YASL_PRIVATE_PRESENTER_GL) {
        errno = EINVAL;
        return false;
    }
    /* mesa_dri changes only while no GL surface exists, so it can be read before egl_mutex.
     * The selection takes the Xlib lock and flushes, so it runs before egl_mutex, which the
     * swaps of other surfaces wait for. */
    if (token && present_trackable(d) && !atomic_load(&base->offline))
        present_listen(d, s);
    struct x11_present_resolution out[X11_PRESENT_RING + 1];
    int n = 0;
    bool listening = false, tagged = false, settled = false;
    pthread_mutex_lock(&d->egl_mutex);
    bool ready = d->egl.initialized;
    bool track = ready && present_trackable(d);
    bool synced = swap_synced(s);
    if (track) {
        /* The note comes before the swap, because the loop thread can read the completion
         * before eglSwapBuffers returns. Every swap counts toward the serials; a token
         * enters the tracker only while completions can arrive. */
        uint64_t now = yasl_private_loop_now_ns();
        uint64_t no_feedback_ns = present_guard_ns(d);
        pthread_mutex_lock(&s->present_lock);
        listening = atomic_load(&s->present_eid) && !atomic_load(&base->offline);
        n = x11_present_note(&s->present, listening ? token : 0, synced, now, no_feedback_ns,
                             &tagged, out);
        pthread_mutex_unlock(&s->present_lock);
    }
    bool ok = ready && yasl_linux_egl_swap_buffers(&d->egl, s->gl_surface);
    int swap_errno = errno;
    if (track) {
        pthread_mutex_lock(&s->present_lock);
        n += x11_present_settle(&s->present, ok, yasl_private_loop_now_ns(), &settled, out + n);
        if (ok) atomic_store(&s->present_synced, synced);
        present_mirror(s);
        pthread_mutex_unlock(&s->present_lock);
    }
    pthread_mutex_unlock(&d->egl_mutex);
    present_push(s, out, n);
    if (!ok) {
        errno = ready ? swap_errno : ENOTSUP;
        return false;
    }
    *claimed = settled;
    /* While Mesa's swap waits for an earlier completion, or when Mesa's DRI3 loader reads
     * the socket during framebuffer validation (loader_dri3_get_buffers), the loader can
     * buffer YASL's completion into xcb's queue where the loop's poll does not see it. A
     * validation-time read waits at most until the next swap's wake or X event. */
    if (listening)
        yasl_private_loop_wake(d->loop);
    /* A rendering thread can call gl_swap_buffers, so the frame clock and presented flag,
     * which timing() and Expose read on the loop thread, must not be written here;
     * yasl_gl_present records the swap time in the atomic presented_ns. */
    return true;
}
#endif

static bool popup_spec_valid(const struct x11_surface *parent,
                             const struct yasl_private_popup_spec *spec)
{
    if (!parent || !spec) return false;
    if (spec->anchor_edges > 8 || spec->gravity > 8 ||
            (spec->constraints & ~63u)) return false;
    int parent_cx = parent->is_popup ? parent->content_offset.x : 0;
    int parent_cy = parent->is_popup ? parent->content_offset.y : 0;
    int64_t x = (int64_t)spec->anchor.x - parent_cx;
    int64_t y = (int64_t)spec->anchor.y - parent_cy;
    return x >= -32768 && x <= 32767 && y >= -32768 && y <= 32767 &&
           spec->anchor.width >= 0 && spec->anchor.height >= 0 &&
           spec->size.x > 0 && spec->size.y > 0 &&
           spec->size.x <= 32767 && spec->size.y <= 32767 &&
           spec->content_offset.x >= 0 && spec->content_offset.y >= 0 &&
           spec->content_size.x >= 0 && spec->content_size.y >= 0 &&
           (int64_t)spec->content_offset.x + spec->content_size.x <= spec->size.x &&
           (int64_t)spec->content_offset.y + spec->content_size.y <= spec->size.y;
}

enum { X11_ANCHOR_NONE, X11_ANCHOR_TOP, X11_ANCHOR_BOTTOM, X11_ANCHOR_LEFT,
       X11_ANCHOR_RIGHT, X11_ANCHOR_TOP_LEFT, X11_ANCHOR_BOTTOM_LEFT,
       X11_ANCHOR_TOP_RIGHT, X11_ANCHOR_BOTTOM_RIGHT };
enum { X11_CONSTRAINT_SLIDE_X = 1u, X11_CONSTRAINT_SLIDE_Y = 2u,
       X11_CONSTRAINT_FLIP_X = 4u, X11_CONSTRAINT_FLIP_Y = 8u,
       X11_CONSTRAINT_RESIZE_X = 16u, X11_CONSTRAINT_RESIZE_Y = 32u };

static void popup_anchor_point(const struct yasl_private_popup_spec *spec, int *x, int *y)
{
    switch (spec->anchor_edges) {
    case X11_ANCHOR_TOP: *x = spec->anchor.x + spec->anchor.width / 2; *y = spec->anchor.y; break;
    case X11_ANCHOR_BOTTOM: *x = spec->anchor.x + spec->anchor.width / 2; *y = spec->anchor.y + spec->anchor.height; break;
    case X11_ANCHOR_LEFT: *x = spec->anchor.x; *y = spec->anchor.y + spec->anchor.height / 2; break;
    case X11_ANCHOR_RIGHT: *x = spec->anchor.x + spec->anchor.width; *y = spec->anchor.y + spec->anchor.height / 2; break;
    case X11_ANCHOR_TOP_LEFT: *x = spec->anchor.x; *y = spec->anchor.y; break;
    case X11_ANCHOR_BOTTOM_LEFT: *x = spec->anchor.x; *y = spec->anchor.y + spec->anchor.height; break;
    case X11_ANCHOR_TOP_RIGHT: *x = spec->anchor.x + spec->anchor.width; *y = spec->anchor.y; break;
    case X11_ANCHOR_BOTTOM_RIGHT: *x = spec->anchor.x + spec->anchor.width; *y = spec->anchor.y + spec->anchor.height; break;
    default: *x = spec->anchor.x + spec->anchor.width / 2; *y = spec->anchor.y + spec->anchor.height / 2; break;
    }
}

static unsigned popup_flip_x(unsigned gravity)
{
    switch (gravity) {
    case X11_ANCHOR_LEFT: return X11_ANCHOR_RIGHT;
    case X11_ANCHOR_RIGHT: return X11_ANCHOR_LEFT;
    case X11_ANCHOR_TOP_LEFT: return X11_ANCHOR_TOP_RIGHT;
    case X11_ANCHOR_BOTTOM_LEFT: return X11_ANCHOR_BOTTOM_RIGHT;
    case X11_ANCHOR_TOP_RIGHT: return X11_ANCHOR_TOP_LEFT;
    case X11_ANCHOR_BOTTOM_RIGHT: return X11_ANCHOR_BOTTOM_LEFT;
    default: return gravity;
    }
}

static unsigned popup_flip_y(unsigned gravity)
{
    switch (gravity) {
    case X11_ANCHOR_TOP: return X11_ANCHOR_BOTTOM;
    case X11_ANCHOR_BOTTOM: return X11_ANCHOR_TOP;
    case X11_ANCHOR_TOP_LEFT: return X11_ANCHOR_BOTTOM_LEFT;
    case X11_ANCHOR_TOP_RIGHT: return X11_ANCHOR_BOTTOM_RIGHT;
    case X11_ANCHOR_BOTTOM_LEFT: return X11_ANCHOR_TOP_LEFT;
    case X11_ANCHOR_BOTTOM_RIGHT: return X11_ANCHOR_TOP_RIGHT;
    default: return gravity;
    }
}

static void popup_position_at(const struct yasl_private_popup_spec *spec, int ax, int ay,
        unsigned gravity, struct yasl_private_vector2i size, int *x, int *y)
{
    int content_w = spec->content_size.x ? spec->content_size.x : size.x - spec->content_offset.x;
    int content_h = spec->content_size.y ? spec->content_size.y : size.y - spec->content_offset.y;
    switch (gravity) {
    case X11_ANCHOR_LEFT: case X11_ANCHOR_TOP_LEFT: case X11_ANCHOR_BOTTOM_LEFT:
        *x = ax - content_w - spec->content_offset.x; break;
    case X11_ANCHOR_RIGHT: case X11_ANCHOR_TOP_RIGHT: case X11_ANCHOR_BOTTOM_RIGHT:
        *x = ax - spec->content_offset.x; break;
    default: *x = ax - content_w / 2 - spec->content_offset.x; break;
    }
    switch (gravity) {
    case X11_ANCHOR_TOP: case X11_ANCHOR_TOP_LEFT: case X11_ANCHOR_TOP_RIGHT:
        *y = ay - content_h - spec->content_offset.y; break;
    case X11_ANCHOR_BOTTOM: case X11_ANCHOR_BOTTOM_LEFT: case X11_ANCHOR_BOTTOM_RIGHT:
        *y = ay - spec->content_offset.y; break;
    default: *y = ay - content_h / 2 - spec->content_offset.y; break;
    }
}

static int popup_overflow(int pos, int extent, int low, int high)
{
    int64_t end = (int64_t)pos + extent;
    int64_t overflow = (pos < low ? (int64_t)low - pos : 0) + (end > high ? end - high : 0);
    return overflow > INT_MAX ? INT_MAX : (int)overflow;
}

static void popup_calculate_position(struct x11_display *d,
                                     struct x11_surface *parent,
                                     const struct yasl_private_popup_spec *spec,
                                     int *out_x, int *out_y,
                                     struct yasl_private_vector2i *out_size)
{
    int parent_rx = 0, parent_ry = 0;
    if (d->native) {
        Window child;
        XTranslateCoordinates(d->native, parent->window,
                             RootWindow(d->native, d->screen),
                             0, 0, &parent_rx, &parent_ry, &child);
    }
    int parent_cx = parent->is_popup ? parent->content_offset.x : 0;
    int parent_cy = parent->is_popup ? parent->content_offset.y : 0;

    struct yasl_private_vector2i size = spec->size;
    int anchor_x, anchor_y, root_x, root_y;
    popup_anchor_point(spec, &anchor_x, &anchor_y);
    anchor_x += parent_rx - parent_cx;
    anchor_y += parent_ry - parent_cy;
    popup_position_at(spec, anchor_x, anchor_y, spec->gravity, size, &root_x, &root_y);

    int mon_x = 0, mon_y = 0;
    int mon_w = d->native ? DisplayWidth(d->native, d->screen) : 1920;
    int mon_h = d->native ? DisplayHeight(d->native, d->screen) : 1080;

#if YASL_HAS_XRANDR
    if (d->native && x11_syms()->xrandr_ready) {
        int nmonitors = 0;
        XRRMonitorInfo *monitors = XRRGetMonitors(d->native, RootWindow(d->native, d->screen), True, &nmonitors);
        if (monitors && nmonitors > 0) {
            for (int i = 0; i < nmonitors; i++) {
                if (anchor_x >= monitors[i].x && anchor_x < monitors[i].x + monitors[i].width &&
                    anchor_y >= monitors[i].y && anchor_y < monitors[i].y + monitors[i].height) {
                    mon_x = monitors[i].x;
                    mon_y = monitors[i].y;
                    mon_w = monitors[i].width;
                    mon_h = monitors[i].height;
                    break;
                }
            }
            XRRFreeMonitors(monitors);
        }
    }
#endif

    if (spec->constraints & X11_CONSTRAINT_FLIP_X) {
        int flip_x, flip_y;
        /* Reflect the selected anchor edge across the anchor rectangle center. */
        int anchor_origin_x = parent_rx - parent_cx + spec->anchor.x;
        int flipped_anchor_x = 2 * anchor_origin_x + spec->anchor.width - anchor_x;
        popup_position_at(spec, flipped_anchor_x, anchor_y, popup_flip_x(spec->gravity), size, &flip_x, &flip_y);
        if (popup_overflow(flip_x, size.x, mon_x, mon_x + mon_w) <
            popup_overflow(root_x, size.x, mon_x, mon_x + mon_w)) root_x = flip_x;
    }
    if (spec->constraints & X11_CONSTRAINT_FLIP_Y) {
        int flip_x, flip_y;
        int anchor_origin_y = parent_ry - parent_cy + spec->anchor.y;
        int flipped_anchor_y = 2 * anchor_origin_y + spec->anchor.height - anchor_y;
        popup_position_at(spec, anchor_x, flipped_anchor_y, popup_flip_y(spec->gravity), size, &flip_x, &flip_y);
        if (popup_overflow(flip_y, size.y, mon_y, mon_y + mon_h) <
            popup_overflow(root_y, size.y, mon_y, mon_y + mon_h)) root_y = flip_y;
    }
    if (spec->constraints & X11_CONSTRAINT_SLIDE_X) {
        if (root_x < mon_x) root_x = mon_x;
        if (root_x + size.x > mon_x + mon_w) root_x = mon_x + mon_w - size.x;
    }
    if (spec->constraints & X11_CONSTRAINT_SLIDE_Y) {
        if (root_y < mon_y) root_y = mon_y;
        if (root_y + size.y > mon_y + mon_h) root_y = mon_y + mon_h - size.y;
    }
    if ((spec->constraints & X11_CONSTRAINT_RESIZE_X) &&
        popup_overflow(root_x, size.x, mon_x, mon_x + mon_w)) {
        if (root_x >= mon_x + mon_w) root_x = mon_x + mon_w - 1;
        if (root_x < mon_x) { size.x -= mon_x - root_x; root_x = mon_x; }
        if (root_x + size.x > mon_x + mon_w) size.x = mon_x + mon_w - root_x;
        if (size.x < 1) size.x = 1;
    }
    if ((spec->constraints & X11_CONSTRAINT_RESIZE_Y) &&
        popup_overflow(root_y, size.y, mon_y, mon_y + mon_h)) {
        if (root_y >= mon_y + mon_h) root_y = mon_y + mon_h - 1;
        if (root_y < mon_y) { size.y -= mon_y - root_y; root_y = mon_y; }
        if (root_y + size.y > mon_y + mon_h) size.y = mon_y + mon_h - root_y;
        if (size.y < 1) size.y = 1;
    }

    *out_x = root_x;
    *out_y = root_y;
    if (out_size) *out_size = size;
}

static struct yasl_surface *surface_create_popup(struct yasl_surface *parent_base,
                                                 const struct yasl_private_popup_spec *spec)
{
    struct x11_surface *parent = (struct x11_surface *)parent_base;
    if (!parent || parent->destroyed || !popup_spec_valid(parent, spec))
        return NULL;
    struct x11_display *d = (struct x11_display *)parent_base->display;
    struct x11_surface *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    if (pthread_mutex_init(&s->present_lock, NULL)) { free(s); return NULL; }
    s->acquired_idx = -1;
    s->last_committed = -1;
    s->last_presented = -1;
    s->base.display = parent_base->display;
    s->base.creation_flags = parent_base->creation_flags;
    s->base.presenter = YASL_PRIVATE_PRESENTER_CPU;
    s->base.scale_120 = d->scale_120;
    s->base.state = YASL_PRIVATE_STATE_CSD;
    s->parent = parent;
    s->is_popup = true;
    s->content_offset = spec->content_offset;
    s->clock.refresh_ns = parent->clock.refresh_ns;
    bool argb = s->base.presenter == YASL_PRIVATE_PRESENTER_CPU && d->argb_visual;
    if (argb) {
        s->visual = d->argb_visual;
        s->visual_depth = d->argb_depth;
    } else if (d->native) {
        s->visual = DefaultVisual(d->native, d->screen);
        s->visual_depth = DefaultDepth(d->native, d->screen);
    }
    int root_x = 0, root_y = 0;
    struct yasl_private_vector2i actual_size;
    popup_calculate_position(d, parent, spec, &root_x, &root_y, &actual_size);
    if (!size_valid(actual_size)) {
        pthread_mutex_destroy(&s->present_lock);
        free(s);
        return NULL;
    }

    if (d->native) {
        XSetWindowAttributes attrs = {
            .override_redirect = True,
            .save_under = True,
        };
        unsigned long mask = CWOverrideRedirect | CWSaveUnder;
        Visual *visual = CopyFromParent;
        int depth = CopyFromParent;
        if (argb) {
            s->colormap = XCreateColormap(d->native, RootWindow(d->native, d->screen),
                                          s->visual, AllocNone);
            attrs.colormap = s->colormap;
            attrs.border_pixel = 0;
            attrs.background_pixel = 0;
            mask |= CWColormap | CWBorderPixel | CWBackPixel;
            visual = s->visual;
            depth = s->visual_depth;
        }
        s->window = XCreateWindow(d->native, RootWindow(d->native, d->screen),
                                  root_x, root_y, (unsigned)actual_size.x, (unsigned)actual_size.y,
                                  0, depth, InputOutput, visual, mask, &attrs);
        if (!s->window) {
            surface_destroy(&s->base);
            return NULL;
        }
        cpu_present_setup(d, s, actual_size);
        if (!resize(s, actual_size)) {
            surface_destroy(&s->base);
            return NULL;
        }
        s->base.native_handle = (void *)(uintptr_t)s->window;
        s->base.size = s->size;
        XGCValues gcv = {.graphics_exposures = False};
        s->gc = XCreateGC(d->native, s->window, GCGraphicsExposures, &gcv);
        XSelectInput(d->native, s->window, ExposureMask | StructureNotifyMask |
                FocusChangeMask | KeyPressMask | KeyReleaseMask | PropertyChangeMask |
                (d->xi2 ? 0 : ButtonPressMask | ButtonReleaseMask |
                               PointerMotionMask | LeaveWindowMask | EnterWindowMask));
        if (d->xi2) {
            unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {0};
            XISetMask(bits, XI_Motion);
            XISetMask(bits, XI_ButtonPress);
            XISetMask(bits, XI_ButtonRelease);
            XISetMask(bits, XI_Enter);
            XISetMask(bits, XI_Leave);
            XIEventMask mask = {XIAllMasterDevices, sizeof(bits), bits};
            XISelectEvents(d->native, s->window, &mask, 1);
        }
        Atom xdnd_version = 5;
        XChangeProperty(d->native, s->window, d->xdnd_aware, XA_ATOM, 32,
                        PropModeReplace, (unsigned char *)&xdnd_version, 1);
        s->ic = create_ic(d, s);
        XMapRaised(d->native, s->window);
        XFlush(d->native);
    } else {
        s->size = actual_size;
        s->base.size = actual_size;
    }
    s->next = d->surfaces;
    d->surfaces = s;
    if (d->native) popup_grab_update(d);
    return &s->base;
}

static bool surface_popup_reposition(struct yasl_surface *popup_base,
                                     const struct yasl_private_popup_spec *spec)
{
    struct x11_surface *s = (struct x11_surface *)popup_base;
    if (!s || s->destroyed || !s->is_popup || !s->parent || s->parent->destroyed ||
        !popup_spec_valid(s->parent, spec))
        return false;
    struct x11_display *d = (struct x11_display *)popup_base->display;
    s->content_offset = spec->content_offset;
    int root_x = 0, root_y = 0;
    struct yasl_private_vector2i actual_size;
    popup_calculate_position(d, s->parent, spec, &root_x, &root_y, &actual_size);
    bool changed_size = actual_size.x != s->size.x || actual_size.y != s->size.y;
    if (changed_size && !resize(s, actual_size)) return false;
    if (d->native && s->window) {
        XMoveResizeWindow(d->native, s->window, root_x, root_y,
                          (unsigned)actual_size.x, (unsigned)actual_size.y);
        XFlush(d->native);
    }
    if (changed_size)
        yasl_private_surface_notify_configure(&s->base,
                (struct yasl_private_geometry){actual_size, s->base.scale_120});
    schedule_redraw(&s->base);
    return true;
}

static void update_state(struct x11_surface *s)
{
    struct x11_display *d = (struct x11_display *)s->base.display;
    Atom actual;
    int format;
    unsigned long count, left;
    unsigned char *data = NULL;
    uint32_t state = s->base.state & ~(YASL_PRIVATE_STATE_FULLSCREEN | YASL_PRIVATE_STATE_MAXIMIZED |
                                       YASL_PRIVATE_STATE_SUSPENDED | YASL_PRIVATE_STATE_MINIMIZED);
    if (XGetWindowProperty(d->native, s->window, d->net_state, 0, 64, False,
            XA_ATOM, &actual, &format, &count, &left, &data) == Success && format == 32) {
        Atom *atoms = (Atom *)data;
        bool h = false, v = false;
        for (unsigned long i = 0; i < count; i++) {
            if (atoms[i] == d->fullscreen) state |= YASL_PRIVATE_STATE_FULLSCREEN;
            if (atoms[i] == d->maximized_h) h = true;
            if (atoms[i] == d->maximized_v) v = true;
            if (atoms[i] == d->hidden)
                state |= YASL_PRIVATE_STATE_SUSPENDED | YASL_PRIVATE_STATE_MINIMIZED;
        }
        if (h && v) state |= YASL_PRIVATE_STATE_MAXIMIZED;
    }
    if (data) XFree(data);
    if (state == s->base.state) return;
    s->base.state = state;
    yasl_private_surface_notify_state(&s->base, state);
}

/* Largest payload written in one property; bigger ones go out as INCR chunks. */
static size_t incr_chunk_limit(const struct x11_display *d)
{
    return (size_t)XMaxRequestSize(d->native) * 4 - 128;
}

enum convert_status { CONVERT_REFUSED, CONVERT_WRITTEN, CONVERT_INCR };

/* Unlink and free an INCR transfer. Cancel its timer unless the timer itself is calling. */
static void incr_send_retire(struct x11_display *d, struct incr_send *st, bool cancel_timer)
{
    for (struct incr_send **p = &d->incr_sends; *p; p = &(*p)->next) {
        if (*p != st) continue;
        *p = st->next;
        break;
    }
    if (cancel_timer && st->timeout) yasl_loop_del_timer(d->loop, st->timeout);
    free(st->data);
    free(st);
}

static uint64_t incr_send_timeout(void *ud, yasl_private_timer_id id, uint64_t interval_ns)
{
    (void)id;
    (void)interval_ns;
    struct incr_send *st = ud;
    incr_send_retire(st->display, st, false);
    return 0;
}

/* Restart the stall timeout; each chunk gets a fresh allowance. */
static void incr_send_arm(struct incr_send *st)
{
    struct x11_display *d = st->display;
    if (st->timeout) yasl_loop_del_timer(d->loop, st->timeout);
    st->timeout = yasl_loop_add_timer(d->loop, PASTE_TIMEOUT_NS, incr_send_timeout, st);
}

/* Start an INCR send: publish the total size, then wait for the requestor to
 * delete the property before each chunk. On failure data stays with the caller. */
static bool incr_send_start(struct x11_display *d, Window requestor, Atom property,
        Atom target, char *data, size_t length)
{
    struct incr_send *st = calloc(1, sizeof(*st));
    if (!st) return false;
    st->display = d;
    st->requestor = requestor;
    st->property = property;
    st->target = target;
    st->data = data;
    st->length = length;
    st->timeout = yasl_loop_add_timer(d->loop, PASTE_TIMEOUT_NS, incr_send_timeout, st);
    if (!st->timeout) {
        free(st);
        return false;
    }
    /* The requestor's property deletions arrive as PropertyNotify events. */
    XSelectInput(d->native, requestor, PropertyChangeMask);
    unsigned long total = length;
    XChangeProperty(d->native, requestor, property, d->incr, 32, PropModeReplace,
                    (const unsigned char *)&total, 1);
    st->next = d->incr_sends;
    d->incr_sends = st;
    return true;
}

/* Each requestor deletion asks for the next chunk. After the last data chunk, a
 * zero-length chunk ends the transfer, and its deletion finishes it. */
static void incr_send_step(struct incr_send *st)
{
    struct x11_display *d = st->display;
    if (st->finishing) {
        incr_send_retire(d, st, true);
        return;
    }
    if (st->offset >= st->length) {
        XChangeProperty(d->native, st->requestor, st->property, st->target, 8,
                        PropModeReplace, (const unsigned char *)"", 0);
        st->finishing = true;
    } else {
        size_t n = st->length - st->offset;
        if (n > incr_chunk_limit(d)) n = incr_chunk_limit(d);
        XChangeProperty(d->native, st->requestor, st->property, st->target, 8,
                        PropModeReplace, (const unsigned char *)st->data + st->offset, (int)n);
        st->offset += n;
    }
    incr_send_arm(st);
    XFlush(d->native);
}

/* Returns true when a deletion belongs to an INCR transfer. */
static bool incr_send_property_deleted(struct x11_display *d, const XPropertyEvent *ev)
{
    for (struct incr_send *st = d->incr_sends; st; st = st->next) {
        if (st->requestor != ev->window || st->property != ev->atom) continue;
        incr_send_step(st);
        return true;
    }
    return false;
}

static void incr_cancel_all(struct x11_display *d)
{
    while (d->incr_sends) incr_send_retire(d, d->incr_sends, true);
}

/* Write the selection's value for target to property on requestor. allow_incr is
 * false inside MULTIPLE, where a payload that needs INCR is refused. */
static enum convert_status convert_selection(struct x11_display *d, int slot, Atom target,
        Window requestor, Atom property, bool allow_incr)
{
    const char *text = d->selection[slot];
    if (!text) return CONVERT_REFUSED;
    if (target == d->targets) {
        size_t latin1_len = 0;
        char *latin1 = yasl_private_utf8_to_latin1(text, &latin1_len);
        Atom list[5];
        int count = 0;
        list[count++] = d->targets;
        list[count++] = d->utf8;
        if (latin1) list[count++] = XA_STRING;
        list[count++] = d->timestamp;
        list[count++] = d->multiple;
        free(latin1);
        XChangeProperty(d->native, requestor, property, XA_ATOM, 32, PropModeReplace,
                        (const unsigned char *)list, count);
        return CONVERT_WRITTEN;
    }
    if (target == d->timestamp) {
        Time when = d->selection_time[slot];
        XChangeProperty(d->native, requestor, property, XA_INTEGER, 32, PropModeReplace,
                        (const unsigned char *)&when, 1);
        return CONVERT_WRITTEN;
    }
    if (target == d->multiple) {
        Atom actual = None;
        int format = 0;
        unsigned long count = 0, left = 0;
        unsigned char *pairs = NULL;
        if (XGetWindowProperty(d->native, requestor, property, 0, 0x10000, False, d->pair,
                &actual, &format, &count, &left, &pairs) != Success || !pairs ||
                actual != d->pair || format != 32 || count < 2 || (count & 1) || left) {
            if (pairs) XFree(pairs);
            return CONVERT_REFUSED;
        }
        Atom *entries = (Atom *)pairs;
        for (unsigned long i = 0; i + 1 < count; i += 2) {
            Atom sub_target = entries[i];
            Atom sub_property = entries[i + 1];
            bool ok = sub_target != d->multiple && sub_property != None && sub_property != property &&
                convert_selection(d, slot, sub_target, requestor, sub_property, false) == CONVERT_WRITTEN;
            if (!ok) entries[i + 1] = None;
        }
        XChangeProperty(d->native, requestor, property, d->pair, 32, PropModeReplace,
                        pairs, (int)count);
        XFree(pairs);
        return CONVERT_WRITTEN;
    }
    if (target != d->utf8 && target != XA_STRING) return CONVERT_REFUSED;
    const char *payload = text;
    size_t len = strlen(text);
    char *data = NULL;
    if (target == XA_STRING) {
        data = yasl_private_utf8_to_latin1(text, &len);
        if (!data) return CONVERT_REFUSED;
        payload = data;
    }
    if (len <= incr_chunk_limit(d)) {
        XChangeProperty(d->native, requestor, property, target, 8, PropModeReplace,
                        (const unsigned char *)payload, (int)len);
        free(data);
        return CONVERT_WRITTEN;
    }
    if (!allow_incr) {
        free(data);
        return CONVERT_REFUSED;
    }
    if (!data) {
        data = malloc(len);
        if (!data) return CONVERT_REFUSED;
        memcpy(data, text, len);
    }
    if (incr_send_start(d, requestor, property, target, data, len)) return CONVERT_INCR;
    free(data);
    return CONVERT_REFUSED;
}

static void selection_request(struct x11_display *d, XSelectionRequestEvent *request)
{
    int slot = request->selection == XA_PRIMARY ? YASL_PRIVATE_PRIMARY :
               request->selection == d->clipboard ? YASL_PRIVATE_CLIPBOARD : -1;
    /* Obsolete requestors pass property None and expect the target name. */
    Atom property = request->property ? request->property : request->target;
    enum convert_status status = slot < 0 ? CONVERT_REFUSED :
        convert_selection(d, slot, request->target, request->requestor, property, true);
    XEvent reply = {0};
    reply.xselection = (XSelectionEvent){
        .type = SelectionNotify, .display = d->native,
        .requestor = request->requestor, .selection = request->selection,
        .target = request->target, .time = request->time,
        .property = status == CONVERT_REFUSED ? None : property,
    };
    XSendEvent(d->native, request->requestor, False, 0, &reply);
    XFlush(d->native);
}

/* Another client took a selection this display owned. */
static void selection_clear(struct x11_display *d, const XSelectionClearEvent *event)
{
    if (event->window != d->selection_window) return;
    int slot = event->selection == XA_PRIMARY ? YASL_PRIVATE_PRIMARY :
               event->selection == d->clipboard ? YASL_PRIVATE_CLIPBOARD : -1;
    if (slot < 0) return;
    free(d->selection[slot]);
    d->selection[slot] = NULL;
}

/* Finishes a selection receive from the owner's reply. It runs the INCR probe
 * first, then reads the whole property, up to the limit of the receive. */
static void selection_notify(struct x11_display *d, XSelectionEvent *event)
{
    struct paste_request **p = &d->pastes;
    while (*p && (*p)->window != event->requestor) p = &(*p)->next;
    if (!*p) return;
    struct paste_request *r = *p;
    if (!r->target) {
        /* Surface destruction detached this accepted request. The reply means
         * the owner has finished writing the initial property; retire safely. */
        paste_complete(d, p, YASL_PRIVATE_TRANSFER_FAILED, NULL, 0);
        return;
    }
    if (event->property == None) {
        enum yasl_private_transfer_status status =
            XGetSelectionOwner(d->native, r->selection) == None
                ? YASL_PRIVATE_TRANSFER_UNAVAILABLE : YASL_PRIVATE_TRANSFER_FAILED;
        paste_complete(d, p, status, NULL, 0);
        return;
    }
    /* Probe without deleting first. The type tells an INCR marker apart, and
     * the marker's one value is the total size that the owner announces. */
    Atom probe_type = None;
    int probe_format = 0;
    unsigned long probe_count = 0, probe_left = 0;
    unsigned char *probe_data = NULL;
    int probe_result = XGetWindowProperty(d->native, r->window, event->property,
            0, 1, False, AnyPropertyType, &probe_type, &probe_format,
            &probe_count, &probe_left, &probe_data);
    if (probe_result == Success && probe_type == d->incr) {
        unsigned long announced = probe_format == 32 && probe_count && probe_data ?
            *(unsigned long *)probe_data : 0;
        if (probe_data) XFree(probe_data);
        /* Too big: fail now, and leave the marker in place. The owner waits for
         * a deletion that never comes, so it sends no chunk to a closed window. */
        if (announced > receive_limit(r)) {
            paste_complete(d, p, YASL_PRIVATE_TRANSFER_FAILED, NULL, 0);
            return;
        }
        /* Deleting the marker tells the owner to send the first chunk. The
         * request stays queued until a zero-length chunk ends the transfer. */
        XDeleteProperty(d->native, r->window, event->property);
        r->incr = true;
        paste_rearm(r);
        XFlush(d->native);
        return;
    }
    if (probe_data) XFree(probe_data);
    Atom actual = None;
    int format = 0;
    unsigned long count = 0, left = 0;
    unsigned char *data = NULL;
    char *buf = NULL;
    size_t total = 0;
    unsigned long offset = 0;
    bool complete = false;
    size_t limit = receive_limit(r);

    /* Reads up to the limit in 64 KB chunks to avoid huge single-request limits. */
    while (total < limit) {
        unsigned long chunk = 16384; /* 64 KB (in 32-bit multiples) */
        if (XGetWindowProperty(d->native, r->window, event->property,
                (long)offset, (long)chunk, True, AnyPropertyType,
                &actual, &format, &count, &left, &data) != Success || !actual) {
            if (data) { XFree(data); data = NULL; }
            break;
        }
        if (!receive_format_ok(r, actual, format)) {
            if (data) { XFree(data); data = NULL; }
            break;
        }
        if (count > limit - total) {
            XFree(data);
            data = NULL;
            break;
        }
        char *nb = realloc(buf, total + (size_t)count + 1);
        if (!nb) {
            XFree(data);
            break;
        }
        buf = nb;
        if (count) memcpy(buf + total, data, count);
        total += count;
        buf[total] = '\0';
        offset += (count + 3) / 4;
        XFree(data);
        data = NULL;
        if (left == 0) { complete = true; break; }
    }
    /* Only a paste converts Latin-1. A drop keeps the bytes that the owner sent. */
    if (complete && !r->drop && actual == XA_STRING) {
        size_t utf8_len;
        char *utf8 = yasl_private_utf8_from_latin1(buf, total, &utf8_len);
        free(buf);
        buf = utf8;
        if (buf) total = utf8_len;
    }
    bool ok = complete && buf && receive_payload_ok(r, buf, total);
    paste_complete(d, p, ok ? YASL_PRIVATE_TRANSFER_OK : YASL_PRIVATE_TRANSFER_FAILED,
            ok ? buf : NULL, ok ? total : 0);
    free(buf);
}

/* Consume a PropertyNotify on an INCR receive window. Returns false for other windows. */
static bool paste_incr_property(struct x11_display *d, const XPropertyEvent *ev)
{
    struct paste_request **link = &d->pastes;
    while (*link && !((*link)->incr && (*link)->window == ev->window)) link = &(*link)->next;
    if (!*link) return false;
    if (ev->state != PropertyNewValue || ev->atom != d->paste_property) return true;
    struct paste_request *r = *link;
    size_t limit = receive_limit(r);
    Atom actual = None;
    int format = 0;
    unsigned long count = 0, left = 0;
    unsigned char *data = NULL;
    /* Reading and deleting the chunk lets the owner write the next one. */
    int result = XGetWindowProperty(d->native, r->window, ev->atom, 0, (long)(limit / 4), True,
            AnyPropertyType, &actual, &format, &count, &left, &data);
    bool valid = result == Success && actual != None && left == 0 &&
            receive_format_ok(r, actual, format) && count <= limit - r->buf_len;
    if (!valid) {
        if (data) XFree(data);
        paste_complete(d, link, YASL_PRIVATE_TRANSFER_FAILED, NULL, 0);
        return true;
    }
    if (count == 0) {
        /* A zero-length chunk ends the transfer. */
        if (data) XFree(data);
        if (r->buf && !r->drop && r->incr_type == XA_STRING) {
            size_t utf8_len = 0;
            char *utf8 = yasl_private_utf8_from_latin1(r->buf, r->buf_len, &utf8_len);
            free(r->buf);
            r->buf = utf8;
            r->buf_len = utf8_len;
            if (!utf8) {
                paste_complete(d, link, YASL_PRIVATE_TRANSFER_FAILED, NULL, 0);
                return true;
            }
        }
        if (receive_payload_ok(r, r->buf, r->buf_len))
            paste_complete(d, link, YASL_PRIVATE_TRANSFER_OK, r->buf ? r->buf : "", r->buf_len);
        else paste_complete(d, link, YASL_PRIVATE_TRANSFER_FAILED, NULL, 0);
        return true;
    }
    if (!r->incr_type) r->incr_type = actual;
    char *grown = realloc(r->buf, r->buf_len + count + 1);
    if (!grown) {
        XFree(data);
        paste_complete(d, link, YASL_PRIVATE_TRANSFER_FAILED, NULL, 0);
        return true;
    }
    r->buf = grown;
    memcpy(r->buf + r->buf_len, data, count);
    r->buf_len += count;
    r->buf[r->buf_len] = '\0';
    XFree(data);
    paste_rearm(r);
    return true;
}

static void compose_reset(struct x11_display *d, bool notify);

static void refresh_keyboard(struct x11_display *d)
{
    compose_reset(d, true);
    memset(d->keys, 0, sizeof(d->keys));
    if (!d->has_xkb) return;
    XkbDescPtr keyboard = XkbGetMap(d->native, 0, XkbUseCoreKbd);
    if (!keyboard) return;
    if (XkbGetNames(d->native, XkbKeyNamesMask, keyboard) == Success &&
        keyboard->names && keyboard->names->keys) {
        for (unsigned code = keyboard->min_key_code; code <= keyboard->max_key_code; code++)
            d->keys[code] = (uint16_t)yasl_private_key_from_xkb_name(keyboard->names->keys[code].name);
    }
    XkbFreeKeyboard(keyboard, XkbAllComponentsMask, True);
}

static void compose_reset(struct x11_display *d, bool notify)
{
    yasl_linux_xkb_compose_reset(&d->compose);
    if (notify && d->composing && d->compose_surface && !d->compose_surface->destroyed)
        yasl_private_surface_notify_composition(&d->compose_surface->base, NULL, -1, -1);
    d->composing = false;
    d->compose_surface = NULL;
    d->compose_len = 0;
    d->compose_preedit[0] = '\0';
}

static void compose_append(struct x11_display *d, const char *text)
{
    size_t len = text ? strlen(text) : 0;
    if (!len || len > sizeof(d->compose_preedit) - 1 - d->compose_len) return;
    memcpy(d->compose_preedit + d->compose_len, text, len);
    d->compose_len += len;
    d->compose_preedit[d->compose_len] = '\0';
}

/* Allocates a heap buffer into *text_out only when a composed UTF-8 string
 * exceeds local_cap; the caller frees *text_out when it differs from local. */
static enum yasl_linux_compose_status compose_key(struct x11_surface *s, xkb_keysym_t sym,
                                                  char *local, size_t local_cap,
                                                  char **text_out, size_t *len_out,
                                                  xkb_keysym_t *composed)
{
    struct x11_display *d = (struct x11_display *)s->base.display;
    if (!d->compose_attempted) {
        d->compose_attempted = true;
        if (d->xkb_context)
            yasl_linux_xkb_compose_init(&d->compose, d->xkb_context);
    }
    if (!d->compose.state)
        return YASL_LINUX_COMPOSE_NOTHING;
    size_t composed_len = 0;
    xkb_keysym_t composed_sym = XKB_KEY_NoSymbol;
    enum yasl_linux_compose_status status = yasl_linux_xkb_compose_feed(
        &d->compose, sym, local, local_cap, &composed_len, &composed_sym);
    switch (status) {
    case YASL_LINUX_COMPOSE_COMPOSING: {
        const char *text = yasl_linux_dead_key_mark(sym);
        char utf8[8] = {0};
        if (!text) {
            size_t n = yasl_linux_keysym_to_utf8(sym, utf8, sizeof(utf8));
            text = n > 0 ? utf8 : NULL;
        }
        compose_append(d, text);
        d->composing = true;
        d->compose_surface = s;
        yasl_private_surface_notify_composition(&s->base, d->compose_preedit, -1, -1);
        return YASL_LINUX_COMPOSE_COMPOSING;
    }
    case YASL_LINUX_COMPOSE_COMPOSED:
        if (composed_len >= local_cap && composed_len < TEXT_LIMIT) {
            char *heap = malloc(composed_len + 1);
            if (heap) {
                size_t got = yasl_linux_xkb_compose_utf8(&d->compose, heap, composed_len + 1);
                if (got > 0 && got <= composed_len) {
                    *text_out = heap;
                    *len_out = got;
                } else {
                    free(heap);
                    *len_out = 0;
                }
            } else {
                *len_out = 0;
            }
        } else if (composed_len > 0 && composed_len < local_cap) {
            *len_out = composed_len;
        } else {
            *len_out = 0;
        }
        if (*len_out == 0 && composed_sym != XKB_KEY_NoSymbol)
            *len_out = yasl_linux_keysym_to_utf8(composed_sym, local, local_cap);
        *composed = composed_sym;
        compose_reset(d, false);
        yasl_private_surface_notify_composition(&s->base, NULL, -1, -1);
        return YASL_LINUX_COMPOSE_COMPOSED;
    case YASL_LINUX_COMPOSE_CANCELLED:
        compose_reset(d, false);
        yasl_private_surface_notify_composition(&s->base, NULL, -1, -1);
        return YASL_LINUX_COMPOSE_CANCELLED;
    default:
        /* Ignored modifiers return NOTHING while keeping the active sequence alive. */
        if (d->composing && yasl_linux_xkb_compose_status(&d->compose) == YASL_LINUX_COMPOSE_NOTHING)
            compose_reset(d, false);
        return YASL_LINUX_COMPOSE_NOTHING;
    }
}

static void key_event(struct x11_surface *s, XKeyEvent *key, bool repeat)
{
    struct x11_display *d = (struct x11_display *)s->base.display;
    d->mods = modifiers(key->state);
    unsigned clean_state = key->state & ~(Mod2Mask | LockMask);
    KeySym sym = NoSymbol, base = NoSymbol, shifted = NoSymbol;

    enum yasl_key phys_key =
        key->keycode < 256 ? (enum yasl_key)d->keys[key->keycode] : YASL_KEY_UNKNOWN;
    int group = XkbGroupForCoreState(key->state);
    KeySym active_sym = NoSymbol;
    if (d->has_xkb) {
        sym = XkbKeycodeToKeysym(d->native, key->keycode, group, (clean_state & ShiftMask) ? 1 : 0);
        /* Mod5 (AltGr) selects the third and fourth level of a non-keypad key. */
        int level = (key->state & Mod5Mask) ? 2 : 0;
        base = XkbKeycodeToKeysym(d->native, key->keycode, group, level);
        shifted = XkbKeycodeToKeysym(d->native, key->keycode, group, level + 1);
        if (base == NoSymbol) {
            base = XkbKeycodeToKeysym(d->native, key->keycode, group, 0);
            shifted = XkbKeycodeToKeysym(d->native, key->keycode, group, 1);
        }
        unsigned consumed;
        if (XkbLookupKeySym(d->native, (KeyCode)key->keycode, key->state, &consumed, &active_sym) &&
            yasl_private_key_is_keypad(phys_key)) {
            /* The lock state selects the single label of a keypad key. */
            base = active_sym;
            shifted = active_sym;
        }
    }
    if (sym == NoSymbol) {
        XKeyEvent clean_key = *key;
        clean_key.state = clean_state;
        sym = XLookupKeysym(&clean_key, (clean_state & ShiftMask) ? 1 : 0);
        base = XLookupKeysym(&clean_key, 0);
        shifted = XLookupKeysym(&clean_key, 1);
    }
    if (active_sym == XK_ISO_Level3_Shift || sym == XK_ISO_Level3_Shift)
        phys_key = YASL_KEY_ISO_LEVEL3_SHIFT;
    uint64_t key_id = 0;
    enum yasl_key_text text_input = YASL_KEY_TEXT_NONE;
    uint32_t consumed_mods = 0;
    bool composing = false, composed = false;
    char local[128];
    char *text = local;
    size_t len = 0;
    if (key->type == KeyPress) {
        if (++d->text_key_id == 0) ++d->text_key_id;
        key_id = d->text_key_id;
        if (!repeat) {
            xkb_keysym_t composed_sym = XKB_KEY_NoSymbol;
            enum yasl_linux_compose_status result = compose_key(
                s, (xkb_keysym_t)sym, local, sizeof(local), &text, &len, &composed_sym);
            if (result == YASL_LINUX_COMPOSE_COMPOSING) {
                composing = true;
                text_input = YASL_KEY_TEXT_COMPOSITION;
            } else if (result == YASL_LINUX_COMPOSE_COMPOSED) {
                composed = true;
                if (composed_sym != XKB_KEY_NoSymbol)
                    sym = (KeySym)composed_sym;
                /* The key that completes a composition owns it, like Cocoa. */
                text_input = YASL_KEY_TEXT_COMPOSITION;
            } else if (result == YASL_LINUX_COMPOSE_CANCELLED) {
                composing = true;
                text_input = YASL_KEY_TEXT_COMPOSITION;
            }
        }
    }
    if (key->type == KeyPress && !composing && !composed) {
        if (s->ic) {
            Status status;
            int got = Xutf8LookupString(s->ic, key, local, sizeof(local), &sym, &status);
            if (status == XBufferOverflow && got > 0 && got < TEXT_LIMIT) {
                text = malloc((size_t)got + 1);
                if (text) got = Xutf8LookupString(s->ic, key, text, got + 1, &sym, &status);
                else got = 0;
            }
            if (status != XLookupChars && status != XLookupBoth) got = 0;
            len = got > 0 ? (size_t)got : 0;
        } else {
            /* XLookupString's bytes are Latin-1. Use its modifier-aware keysym
             * and encode UTF-8 even when no input method is available. */
            XLookupString(key, local, sizeof(local), &sym, NULL);
            len = yasl_linux_keysym_to_utf8((xkb_keysym_t)sym, local, sizeof(local));
        }
    }
    /* An Alt that did not change the produced character is a shortcut
     * modifier. Ctrl and Super always are. A shortcut key inserts no text, so
     * no TEXT event follows it, and the key label carries the key. AltGr and
     * layouts that use Alt change the character, and those keys type. */
    bool alt_changed_text = sym != base && sym != shifted;
    bool ctrl_like = (d->mods & (YASL_PRIVATE_MOD_CTRL | YASL_PRIVATE_MOD_SUPER)) != 0;
    bool shortcut = ctrl_like ||
        ((d->mods & YASL_PRIVATE_MOD_ALT) && !alt_changed_text);
    bool text_char = len > 0 && text && (unsigned char)text[0] >= 0x20 && text[0] != 0x7f;
    bool typing = text_char && !shortcut;
    if (typing && text_input == YASL_KEY_TEXT_NONE) {
        text_input = YASL_KEY_TEXT_COMMIT;
        /* Modifiers that changed the produced character are consumed by text
         * input. A modifier that keeps the base character stays available to
         * the terminal encoder. */
        uint32_t text_mods = YASL_PRIVATE_MOD_ALT | YASL_PRIVATE_MOD_CTRL | YASL_PRIVATE_MOD_SUPER;
        if (alt_changed_text) consumed_mods = d->mods & text_mods;
    }
    if (key->keycode < 256) {
        if (key->type == KeyRelease) {
            if (d->key_text[key->keycode] != YASL_KEY_TEXT_UNSPECIFIED) {
                text_input = d->key_text[key->keycode];
                consumed_mods = d->key_consumed[key->keycode];
            }
            d->key_text[key->keycode] = YASL_KEY_TEXT_UNSPECIFIED;
            d->key_consumed[key->keycode] = 0;
        } else {
            d->key_text[key->keycode] = text_input;
            d->key_consumed[key->keycode] = consumed_mods;
        }
    }
    uint32_t cp = xkb_keysym_to_utf32((xkb_keysym_t)base);
    push(s, (struct yasl_private_event){
        .type = YASL_PRIVATE_EVENT_KEY,
        .key = {.key = phys_key,
                .codepoint = yasl_private_key_label(cp), .native_code = key->keycode,
                .shifted = yasl_private_key_label(xkb_keysym_to_utf32((xkb_keysym_t)shifted)),
                .mods = d->mods,
                .text_input = text_input, .consumed_mods = consumed_mods,
                .text_id = text_input == YASL_KEY_TEXT_COMMIT ? key_id : 0,
                .action = key->type == KeyRelease ? YASL_KEY_RELEASE :
                          repeat ? YASL_KEY_REPEAT : YASL_KEY_PRESS},
    }, NULL, 0);
    if (typing || (text_char && !ctrl_like && text_input == YASL_KEY_TEXT_COMPOSITION)) {
        struct yasl_private_event event = {.type = YASL_PRIVATE_EVENT_TEXT};
        event.text.text_key_id = key_id;
        push(s, event, text, len);
    }
    if (text != local) free(text);
}

/* Reads the types that an XdndEnter offers, then picks one for the root surface
 * of s. The inline atoms hold the types, unless more_types says that the
 * source's XdndTypeList property holds them. A drag without a fitting type is
 * refused. Call it once for each XdndEnter. */
static void xdnd_enter_pick(struct x11_display *d, struct x11_surface *s, Window source,
        const XClientMessageEvent *ev, bool more_types)
{
    d->xdnd.accepts = false;
    d->xdnd.mime[0] = '\0';
    d->xdnd.picked = None;
    if (!d->native) return;
    Atom listed[XDND_MAX_TYPES];
    size_t listed_count = 0;
    if (more_types) {
        Atom actual = None;
        int format = 0;
        unsigned long count = 0, left = 0;
        unsigned char *prop_data = NULL;
        if (XGetWindowProperty(d->native, source, d->xdnd_type_list, 0, XDND_MAX_TYPES, False,
                XA_ATOM, &actual, &format, &count, &left, &prop_data) == Success &&
                actual == XA_ATOM && format == 32 && prop_data) {
            Atom *types = (Atom *)prop_data;
            for (unsigned long i = 0; i < count && listed_count < XDND_MAX_TYPES; i++)
                listed[listed_count++] = types[i];
        }
        if (prop_data) XFree(prop_data);
    } else {
        for (int i = 2; i <= 4; i++) listed[listed_count++] = (Atom)ev->data.l[i];
    }
    Atom atoms[XDND_MAX_TYPES];
    const char *offered[XDND_MAX_TYPES];
    size_t count = 0;
    for (size_t i = 0; i < listed_count; i++) {
        if (!listed[i]) continue; /* None fills the unused inline slots. */
        char *name = XGetAtomName(d->native, listed[i]);
        if (!name) continue;
        atoms[count] = listed[i];
        offered[count++] = name;
    }
    struct x11_surface *root = s;
    while (root->parent) root = root->parent;
    const char *picked = yasl_private_surface_pick_drop_type(&root->base, offered, count);
    if (picked) {
        d->xdnd.accepts = true;
        snprintf(d->xdnd.mime, sizeof(d->xdnd.mime), "%s", picked);
        for (size_t i = 0; i < count; i++) {
            if (offered[i] != picked) continue;
            d->xdnd.picked = atoms[i];
            break;
        }
    }
    for (size_t i = 0; i < count; i++) XFree((void *)offered[i]);
}

/* Starts the transfer of an accepted XDND drop. The source's data arrives as a
 * DROP event on s, and the source gets XdndFinished. Returns false when the
 * transfer cannot start. Call it after xdnd_enter_pick accepted the drag. */
static bool drop_start(struct x11_display *d, struct x11_surface *s, Window source, Time time)
{
    struct paste_request *r = receive_new(d, d->xdnd_selection, s, 0);
    if (!r) return false;
    r->drop = true;
    r->source = source;
    r->pos = d->xdnd.pos;
    snprintf(r->mime, sizeof(r->mime), "%s", d->xdnd.mime);
    XConvertSelection(d->native, d->xdnd_selection, d->xdnd.picked, d->paste_property,
                      r->window, time);
    XFlush(d->native);
    return true;
}

static void handle_client_message(struct x11_display *d, struct x11_surface *s,
                                  const XClientMessageEvent *ev)
{
    if (ev->message_type == d->protocols &&
        (Atom)ev->data.l[0] == d->delete_window) {
        yasl_private_surface_notify_close(&s->base);
    } else if (ev->message_type == d->xdnd_enter) {
        Window source = (Window)ev->data.l[0];
        int version = (int)((unsigned long)ev->data.l[1] >> 24);
        bool more_types = (ev->data.l[1] & 1) != 0;
        d->xdnd.source = source;
        d->xdnd.version = version;
        xdnd_enter_pick(d, s, source, ev, more_types);
    } else if (ev->message_type == d->xdnd_position) {
        Window source = (Window)ev->data.l[0];
        Window target = s->window;
        int rx = (int)(int16_t)((ev->data.l[2] >> 16) & 0xFFFF);
        int ry = (int)(int16_t)(ev->data.l[2] & 0xFFFF);
        Time t = (Time)ev->data.l[3];
        int wx = rx, wy = ry;
        if (d->native) {
            Window child;
            XTranslateCoordinates(d->native, RootWindow(d->native, d->screen), target,
                                 rx, ry, &wx, &wy, &child);
        }
        struct yasl_private_vector2i pos = {wx, wy};
        if (d->xdnd.surface && d->xdnd.surface != s) {
            struct x11_surface *old = d->xdnd.surface;
            struct yasl_private_vector2i old_pos = d->xdnd.pos;
            d->xdnd.surface = NULL;
            if (d->xdnd.accepts && !old->destroyed)
                yasl_private_surface_notify_drop(&old->base, YASL_PRIVATE_DROP_LEAVE, old_pos);
        }
        d->xdnd.surface = s;
        d->xdnd.pos = pos;
        d->xdnd.time = t;
        if (d->xdnd.accepts && !s->destroyed)
            yasl_private_surface_notify_drop_mime(&s->base, YASL_PRIVATE_DROP_OVER, pos, d->xdnd.mime);

        if (d->native) {
            XEvent reply = {0};
            reply.xclient = (XClientMessageEvent){
                .type = ClientMessage,
                .display = d->native,
                .window = source,
                .message_type = d->xdnd_status,
                .format = 32,
                .data.l = {
                    target,
                    d->xdnd.accepts && !s->destroyed ? 1 : 0,
                    0,
                    0,
                    d->xdnd.accepts && !s->destroyed ? d->xdnd_action_copy : None,
                },
            };
            XSendEvent(d->native, source, False, NoEventMask, &reply);
        }
    } else if (ev->message_type == d->xdnd_leave) {
        if (d->xdnd.surface == s) {
            if (d->xdnd.accepts && !s->destroyed)
                yasl_private_surface_notify_drop(&s->base, YASL_PRIVATE_DROP_LEAVE, d->xdnd.pos);
        }
        d->xdnd = (__typeof__(d->xdnd)){0};
    } else if (ev->message_type == d->xdnd_drop) {
        Window source = (Window)ev->data.l[0];
        Window target = s->window;
        Time drop_time = (Time)ev->data.l[2];
        bool accepting = d->xdnd.accepts && d->xdnd.source == source && !s->destroyed;
        if (accepting && d->xdnd.surface == s)
            yasl_private_surface_notify_drop(&s->base, YASL_PRIVATE_DROP_LEAVE, d->xdnd.pos);
        /* A drop that cannot start is refused; its source gets XdndFinished now. */
        if (!accepting || !drop_start(d, s, source, drop_time))
            xdnd_finish(d, source, target, false);
        d->xdnd = (__typeof__(d->xdnd)){0};
    }
}

static void dispatch(struct yasl_private_display *base)
{
    struct x11_display *d = (struct x11_display *)base;
    if (d->lost) return;
    d->depth++;
    while (!d->lost && XPending(d->native)) {
        XEvent event;
        XNextEvent(d->native, &event);
        if (present_decoded(d, &event)) {
            struct x11_present_xevent present;
            memcpy(&present, &event, sizeof(present));
            present_complete(d, &present);
            continue;
        }
        if (event.type == GenericEvent && d->xi2 &&
            event.xcookie.extension == d->xi_opcode && XGetEventData(d->native, &event.xcookie)) {
            xi_event(d, &event.xcookie);
            XFreeEventData(d->native, &event.xcookie);
            continue;
        }
        if (event.type == MappingNotify) {
            XRefreshKeyboardMapping(&event.xmapping);
            refresh_keyboard(d);
            continue;
        }
#if YASL_HAS_XRANDR
        /* An output was added, removed, or changed. Xlib needs the update
         * before it reports the new screen size. */
        if (d->randr_event_base && event.type == d->randr_event_base + RRScreenChangeNotify) {
            XRRUpdateConfiguration(&event);
            d->refresh_ns = display_refresh_ns(d);
            atomic_store(&d->refresh_atomic, (uint64_t)d->refresh_ns);
            yasl_private_display_notify_event(&d->base, YASL_PRIVATE_EVENT_MONITORS);
            continue;
        }
#endif
        if (d->has_xkb && event.type == d->xkb_event) {
            XkbEvent *xkb = (XkbEvent *)&event;
            if (xkb->any.xkb_type == XkbMapNotify) XkbRefreshKeyboardMapping(&xkb->map);
            refresh_keyboard(d);
            continue;
        }
        switch (event.type) {
        case KeyPress: case KeyRelease: note_time(d, event.xkey.time); break;
        case ButtonPress: case ButtonRelease: note_time(d, event.xbutton.time); break;
        }
        if (XFilterEvent(&event, None)) continue;
        if (event.type == SelectionRequest) {
            selection_request(d, &event.xselectionrequest);
            continue;
        }
        if (event.type == SelectionClear) {
            selection_clear(d, &event.xselectionclear);
            continue;
        }
        if (event.type == PropertyNotify) {
            if (event.xproperty.state == PropertyDelete && incr_send_property_deleted(d, &event.xproperty))
                continue;
            if (paste_incr_property(d, &event.xproperty)) continue;
        }
        if (event.type == SelectionNotify) {
            selection_notify(d, &event.xselection);
            continue;
        }
        struct x11_surface *s = d->surfaces;
        while (s && s->window != event.xany.window) s = s->next;
        if (!s) continue;
        switch (event.type) {
        case Expose:
            if (s->base.presenter == YASL_PRIVATE_PRESENTER_CPU && s->gc) {
                int shm_idx = s->shm_present
                    ? (s->last_presented >= 0 ? s->last_presented : s->last_committed)
                    : -1;
                bool can_present_copy = shm_idx >= 0 &&
                    (!s->direct_acquired || shm_idx != s->acquired_idx) &&
                    s->shm_bufs[shm_idx].pixmap != None;
                bool can_legacy_copy = !s->shm_present && s->presented &&
                    !s->direct_acquired && s->image != NULL;
                if (can_present_copy || can_legacy_copy) {
                    /* Repaint exposed regions directly from the last presented pixmap or
                     * legacy image without emitting a spurious REFRESH to the application. */
                    int x = event.xexpose.x > 0 ? event.xexpose.x : 0;
                    int y = event.xexpose.y > 0 ? event.xexpose.y : 0;
                    int64_t right = (int64_t)event.xexpose.x + event.xexpose.width;
                    int64_t bottom = (int64_t)event.xexpose.y + event.xexpose.height;
                    int w = (int)(right < s->size.x ? right : s->size.x) - x;
                    int h = (int)(bottom < s->size.y ? bottom : s->size.y) - y;
                    if (w > 0 && h > 0) {
                        if (can_present_copy)
                            XCopyArea(d->native, s->shm_bufs[shm_idx].pixmap, s->window,
                                      s->gc, x, y, (unsigned)w, (unsigned)h, x, y);
                        else if (s->shm_active)
                            XShmPutImage(d->native, s->window, s->gc, s->image,
                                         x, y, x, y, (unsigned)w, (unsigned)h, False);
                        else
                            XPutImage(d->native, s->window, s->gc, s->image,
                                      x, y, x, y, (unsigned)w, (unsigned)h);
                    }
                    if (event.xexpose.count == 0) {
                        s->want_draw = false;
                        XFlush(d->native);
                    }
                    break;
                }
            }
            if (event.xexpose.count == 0) {
                s->want_draw = false;
                yasl_private_surface_notify_refresh(&s->base);
            }
            break;
        case ConfigureNotify: {
            XConfigureEvent *configure = &event.xconfigure;
            yasl_private_move_trace(&d->base, &s->base, "x11-configure",
                                    "win=%lu pos_px=(%d,%d) size_px=%dx%d synthetic=%d",
                                    s->window, configure->x, configure->y,
                                    configure->width, configure->height, configure->send_event);
            struct yasl_private_vector2i size = {configure->width, configure->height};
            if (size.x == s->size.x && size.y == s->size.y) break;
            if (resize(s, size))
                yasl_private_surface_notify_configure(&s->base,
                        (struct yasl_private_geometry){size, s->base.scale_120});
            break;
        }
        case ClientMessage:
            handle_client_message(d, s, &event.xclient);
            break;
        case FocusIn: case FocusOut: {
            /* A window manager shortcut grabs the keyboard for a moment without moving the focus. */
            if (event.xfocus.mode == NotifyGrab || event.xfocus.mode == NotifyUngrab) break;
            bool focused = event.type == FocusIn;
            s->focused = focused;
            if (!focused) {
                compose_reset(d, true);
                memset(d->key_text, 0, sizeof(d->key_text));
                memset(d->key_consumed, 0, sizeof(d->key_consumed));
            }
            if (s->ic) {
                if (focused && s->base.text_input_active) XSetICFocus(s->ic);
                else XUnsetICFocus(s->ic);
            }
            if (focused) s->base.state |= YASL_PRIVATE_STATE_ACTIVATED;
            else s->base.state &= ~YASL_PRIVATE_STATE_ACTIVATED;
            push(s, (struct yasl_private_event){
                .type = YASL_PRIVATE_EVENT_FOCUS, .focus.focused = focused}, NULL, 0);
            yasl_private_surface_notify_state(&s->base, s->base.state);
            break;
        }
        case PropertyNotify:
            if (event.xproperty.atom == d->net_state) update_state(s);
            break;
        case KeyPress: case KeyRelease: {
            bool repeat = false;
            if (event.type == KeyRelease && XPending(d->native)) {
                XEvent next;
                XPeekEvent(d->native, &next);
                if (next.type == KeyPress && next.xkey.window == event.xkey.window &&
                    next.xkey.keycode == event.xkey.keycode && next.xkey.time == event.xkey.time) {
                    XNextEvent(d->native, &event);
                    repeat = true;
                }
            }
            key_event(s, &event.xkey, repeat);
            break;
        }
        case MotionNotify: case LeaveNotify: case EnterNotify: case ButtonPress: case ButtonRelease: {
            if (event.type == ButtonPress && !d->xi2 && (event.xbutton.button < 4 || event.xbutton.button > 7))
                popup_dismiss_outside(d, event.xbutton.x_root, event.xbutton.y_root);
            struct yasl_private_event ev = {
                .pointer = {.device = YASL_PRIVATE_PTR_DEV_MOUSE},
            };
            unsigned state;
            if (event.type == MotionNotify) {
                ev.pointer.pos = (struct yasl_private_vector2i){event.xmotion.x, event.xmotion.y};
                ev.type = YASL_PRIVATE_EVENT_POINTER_MOTION;
                state = event.xmotion.state;
                if (d->drag.active) {
                    if (d->drag.carried)
                        place(&d->drag.carried->base, d->drag.carry_offset);
                    else if (d->drag.icon_window && d->native)
                        XMoveWindow(d->native, d->drag.icon_window,
                                    event.xmotion.x_root - d->drag.hotspot.x,
                                    event.xmotion.y_root - d->drag.hotspot.y);
                    struct yasl_private_vector2i hpos = ev.pointer.pos;
                    struct x11_surface *hsurf = d->native ?
                        surface_at_root_pos(d, event.xmotion.x_root, event.xmotion.y_root, &hpos) : s;
                    drag_set_hover(d, hsurf, hpos);
                }
            } else if (event.type == EnterNotify) {
                ev.pointer.pos = (struct yasl_private_vector2i){event.xcrossing.x, event.xcrossing.y};
                ev.type = YASL_PRIVATE_EVENT_POINTER_MOTION;
                state = event.xcrossing.state;
                if (d->drag.active) {
                    struct yasl_private_vector2i hpos = ev.pointer.pos;
                    struct x11_surface *hsurf = d->native ?
                        surface_at_root_pos(d, event.xcrossing.x_root, event.xcrossing.y_root, &hpos) : s;
                    drag_set_hover(d, hsurf, hpos);
                }
            } else if (event.type == LeaveNotify) {
                ev.pointer.pos = (struct yasl_private_vector2i){event.xcrossing.x, event.xcrossing.y};
                ev.type = YASL_PRIVATE_EVENT_POINTER_LEAVE;
                state = event.xcrossing.state;
                if (d->drag.active)
                    drag_leave_hover(d, s, ev.pointer.pos);
            } else {
                ev.pointer.pos = (struct yasl_private_vector2i){event.xbutton.x, event.xbutton.y};
                state = event.xbutton.state;
                unsigned button = event.xbutton.button;
                if (button >= 4 && button <= 7) {
                    if (event.type == ButtonRelease) break;
                    ev.type = YASL_PRIVATE_EVENT_POINTER_SCROLL;
                    if (button <= 5) ev.pointer.scroll.y = button == 4 ? -1 : 1;
                    else ev.pointer.scroll.x = button == 6 ? -1 : 1;
                    ev.pointer.scroll_valid = 1u;
                    ev.pointer.scroll_source = 1u;
                    ev.pointer.scroll_phase = 2u;
                } else {
                    ev.type = event.type == ButtonPress ? YASL_PRIVATE_EVENT_POINTER_DOWN : YASL_PRIVATE_EVENT_POINTER_UP;
                    ev.pointer.button = pointer_button(button);
                    if (event.type == ButtonRelease && d->drag.active)
                        drag_drop_hover(d);
                }
            }
            d->mods = ev.pointer.mods = modifiers(state);
            push(s, ev, NULL, 0);
            break;
        }
        }
    }
    leave(d);
}

static bool present_damage(struct x11_surface *s, const struct yasl_private_damage_list *damage)
{
    struct x11_display *d = (struct x11_display *)s->base.display;
    if (d->lost) { errno = ENOTCONN; return false; }
    XImage *im = s->image;
    if (s->shm_active) {
        if (damage->n == -1)
            XShmPutImage(d->native, s->window, s->gc, im, 0, 0, 0, 0,
                         (unsigned)s->size.x, (unsigned)s->size.y, False);
        else for (int i = 0; i < damage->n; i++) {
            struct yasl_private_rect2i r = damage->rects[i];
            int64_t right = (int64_t)r.x + r.width, bottom = (int64_t)r.y + r.height;
            int x = r.x > 0 ? r.x : 0, y = r.y > 0 ? r.y : 0;
            int w = (int)(right < s->size.x ? right : s->size.x) - x;
            int h = (int)(bottom < s->size.y ? bottom : s->size.y) - y;
            if (w > 0 && h > 0)
                XShmPutImage(d->native, s->window, s->gc, im, x, y, x, y, (unsigned)w, (unsigned)h, False);
        }
        s->presented = true;
        yasl_private_clock_presented(&s->clock, yasl_private_loop_now_ns(), false);
        return true;
    }
    bool direct = im->bits_per_pixel == 32 && im->red_mask == 0xff0000 &&
                  im->green_mask == 0xff00 && im->blue_mask == 0xff;
    int y_start = 0, y_end = s->size.y;
    int x_start = 0, x_end = s->size.x;
    if (damage->n >= 0) {
        y_start = s->size.y; y_end = 0;
        x_start = s->size.x; x_end = 0;
        for (int i = 0; i < damage->n; i++) {
            struct yasl_private_rect2i r = damage->rects[i];
            int64_t right = (int64_t)r.x + r.width, bottom = (int64_t)r.y + r.height;
            int y0 = r.y > 0 ? r.y : 0;
            int y1 = (int)(bottom < s->size.y ? bottom : s->size.y);
            int x0 = r.x > 0 ? r.x : 0;
            int x1 = (int)(right < s->size.x ? right : s->size.x);
            if (x1 <= x0 || y1 <= y0) continue;
            if (y0 < y_start) y_start = y0;
            if (y1 > y_end) y_end = y1;
            if (x0 < x_start) x_start = x0;
            if (x1 > x_end) x_end = x1;
        }
        if (y_start >= y_end || x_start >= x_end) {
            y_start = y_end = x_start = x_end = 0;
        }
    }
    size_t copy_bytes = (size_t)(x_end - x_start) * 4;
    for (int y = y_start; y < y_end; y++) {
        const uint32_t *row = s->pixels + (size_t)y * s->size.x;
        if (direct) memcpy(im->data + (size_t)y * im->bytes_per_line + (size_t)x_start * 4,
                           row + x_start, copy_bytes);
        else for (int x = x_start; x < x_end; x++) {
            uint32_t p = row[x];
            XPutPixel(im, x, y, component((p >> 16) & 255, im->red_mask) |
                    component((p >> 8) & 255, im->green_mask) | component(p & 255, im->blue_mask));
        }
    }
    if (damage->n == -1)
        XPutImage(d->native, s->window, s->gc, im, 0, 0, 0, 0,
                  (unsigned)s->size.x, (unsigned)s->size.y);
    else for (int i = 0; i < damage->n; i++) {
        struct yasl_private_rect2i r = damage->rects[i];
        int64_t right = (int64_t)r.x + r.width, bottom = (int64_t)r.y + r.height;
        int x = r.x > 0 ? r.x : 0, y = r.y > 0 ? r.y : 0;
        int w = (int)(right < s->size.x ? right : s->size.x) - x;
        int h = (int)(bottom < s->size.y ? bottom : s->size.y) - y;
        if (w > 0 && h > 0)
            XPutImage(d->native, s->window, s->gc, im, x, y, x, y, (unsigned)w, (unsigned)h);
    }
    s->presented = true;
    yasl_private_clock_presented(&s->clock, yasl_private_loop_now_ns(), false);
    return true;
}

static bool present_shm_commit(struct x11_surface *s, int idx,
                               const struct yasl_private_damage_list *damage)
{
    struct x11_display *d = (struct x11_display *)s->base.display;
    if (d->lost) { errno = ENOTCONN; return false; }
    struct x11_shm_buf *buf = &s->shm_bufs[idx];
    struct x11_shm_buf *other = &s->shm_bufs[idx ^ 1];
    buf->damage = *damage;

    /* Combine this commit's damage with any uncopied damage from a skipped or in-flight
     * commit so the server never leaves stale pixels on the window; before the first Copy
     * completion after creation or resize, update the full window. */
    struct yasl_private_damage_list effective = {0};
    if (!s->window_valid || damage->n < 0 || s->skipped_damage.n < 0 ||
        (other->busy && other->damage.n < 0)) {
        effective.n = -1;
    } else {
        damage_merge(&effective, &s->skipped_damage);
        if (other->busy) damage_merge(&effective, &other->damage);
        damage_merge(&effective, damage);
    }

    uint32_t update = None;
    if (effective.n >= 0 && d->xfixes_opcode && d->xfixes_major >= 2 && s->present_region) {
        struct x11_wire_rect rects[YASL_PRIVATE_DAMAGE_MAX];
        int count = effective.n;
        for (int i = 0; i < count; i++) {
            struct yasl_private_rect2i r = effective.rects[i];
            rects[i] = (struct x11_wire_rect){
                .x = (int16_t)r.x,
                .y = (int16_t)r.y,
                .width = (uint16_t)r.width,
                .height = (uint16_t)r.height,
            };
        }
        if (xfixes_set_region(d->native, d->xfixes_opcode, s->present_region, rects, count))
            update = s->present_region;
    }

    uint64_t token = s->base.cpu_token;
    bool synced = !s->tearing;
    uint64_t now = yasl_private_loop_now_ns();
    uint64_t no_feedback_ns = present_guard_ns(d);
    struct x11_present_resolution out[X11_PRESENT_RING + 1];
    int n = 0;
    bool tagged = false, settled = false;
    pthread_mutex_lock(&s->present_lock);
    uint32_t serial = s->present.sent + 1;
    bool listening = atomic_load(&s->present_eid) != 0 && !atomic_load(&d->base.offline);
    n = x11_present_note(&s->present, listening ? token : 0, synced, now, no_feedback_ns,
                         &tagged, out);
    pthread_mutex_unlock(&s->present_lock);

    uint32_t options = PresentOptionCopy | (s->tearing ? PresentOptionAsync : 0u);
    bool sent = present_pixmap(d->native, d->present_opcode, s->window, buf->pixmap,
                               serial, None, update, options);
    if (sent && !d->lost) XFlush(d->native);
    if (d->lost) sent = false;

    pthread_mutex_lock(&s->present_lock);
    n += x11_present_settle(&s->present, sent, now, &settled, out + n);
    bool none = s->present.none;
    if (sent) atomic_store(&s->present_synced, synced);
    present_mirror(s);
    pthread_mutex_unlock(&s->present_lock);
    present_push(s, out, n);

    if (!sent) {
        errno = d->lost ? ENOTCONN : EIO;
        return false;
    }
    if (settled)
        s->base.cpu_token = 0;
    buf->serial = serial;
    buf->busy = !none;
    s->last_committed = idx;
    if (none) {
        s->shm_bufs[0].busy = false;
        s->shm_bufs[1].busy = false;
    }
    if (s->clock.source != YASL_PRIVATE_TIMING_PRESENTATION)
        yasl_private_clock_presented(&s->clock, now, false);
    return true;
}

static bool cpu_acquire(struct yasl_surface *base, struct yasl_private_framebuffer *out)
{
    struct x11_surface *s = (struct x11_surface *)base;
    if (!s || !out || s->destroyed || base->presenter != YASL_PRIVATE_PRESENTER_CPU) {
        errno = EINVAL;
        return false;
    }
    struct x11_display *d = (struct x11_display *)base->display;
    if (!d || d->lost) { errno = ENOTCONN; return false; }
    if (s->direct_acquired) { errno = EBUSY; return false; }
    if (s->size.x <= 0 || s->size.y <= 0) { errno = EAGAIN; return false; }
    if (s->shm_present) {
        /* Rotate away from last_committed so the last presented pixmap stays intact for
         * Expose repaints and read_pixels whenever the other buffer is free. */
        int start = s->last_committed >= 0 ? s->last_committed : 1;
        int idx = -1;
        for (int step = 1; step <= 2; step++) {
            int cand = (start + step) & 1;
            if (!s->shm_bufs[cand].busy && s->shm_bufs[cand].pixels) {
                idx = cand;
                break;
            }
        }
        if (idx < 0) { errno = EAGAIN; return false; }
        if (idx == s->last_presented) s->last_presented = -1;
        if (idx == s->last_committed) s->last_committed = -1;
        s->want_draw = false;
        s->direct_acquired = true;
        s->direct_stale = false;
        s->acquired_idx = idx;
        *out = (struct yasl_private_framebuffer){
            .generation = yasl_private_frame_begin(base),
            .pixels = s->shm_bufs[idx].pixels,
            .size = s->size,
            .stride_bytes = s->size.x * (int)sizeof(uint32_t),
        };
        return true;
    }
    if (!s->pixels) { errno = EAGAIN; return false; }
    s->want_draw = false;
    s->presented = false;
    s->direct_acquired = true;
    s->direct_stale = false;
    s->acquired_idx = -1;
    *out = (struct yasl_private_framebuffer){
        .generation = yasl_private_frame_begin(base),
        .pixels = s->pixels,
        .size = s->size,
        .stride_bytes = s->size.x * (int)sizeof(uint32_t),
    };
    return true;
}

static bool cpu_commit(struct yasl_surface *base, const struct yasl_private_framebuffer *fb,
                       const struct yasl_private_damage_list *damage)
{
    struct x11_surface *s = (struct x11_surface *)base;
    if (!s) { errno = EINVAL; return false; }
    bool was_acquired = s->direct_acquired;
    bool stale = s->direct_stale;
    int idx = s->acquired_idx;
    s->direct_acquired = false;
    s->direct_stale = false;
    s->acquired_idx = -1;
    if (stale) { errno = ESTALE; return false; }
    if (!was_acquired || s->destroyed || base->presenter != YASL_PRIVATE_PRESENTER_CPU) {
        errno = EINVAL;
        return false;
    }
    struct x11_display *d = (struct x11_display *)base->display;
    if (!d || d->lost) { errno = ENOTCONN; return false; }
    if (!fb || !damage || fb->size.x != s->size.x || fb->size.y != s->size.y ||
        damage->n < -1 || damage->n > YASL_PRIVATE_DAMAGE_MAX) {
        errno = EINVAL;
        return false;
    }
    if (s->shm_present) {
        if (idx < 0 || idx > 1 || fb->pixels != s->shm_bufs[idx].pixels) {
            errno = EINVAL;
            return false;
        }
        return present_shm_commit(s, idx, damage);
    }
    if (fb->pixels != s->pixels) {
        errno = EINVAL;
        return false;
    }
    if (!present_damage(s, damage))
        return false;
    if (!d->lost) XFlush(d->native);
    return true;
}

static void cpu_discard(struct yasl_surface *base)
{
    struct x11_surface *s = (struct x11_surface *)base;
    if (!s) return;
    s->direct_acquired = false;
    s->direct_stale = false;
    s->acquired_idx = -1;
}

static void flush(struct yasl_private_display *base)
{
    struct x11_display *d = (struct x11_display *)base;
    if (d->lost) return;
    d->depth++;
    for (struct x11_surface *s = d->surfaces, *next; s; s = next) {
        next = s->next;
        if (s->destroyed || !s->want_draw || s->direct_acquired) continue;
        s->want_draw = false;
        yasl_private_surface_notify_refresh(&s->base);
    }
    if (!d->lost && d->native) XFlush(d->native);
    leave(d);
}

/* The connection is read in check(), which the loop runs before the fd callbacks. */
static void ready(void *ud, int fd, short events)
{
    (void)ud; (void)fd; (void)events;
}

/* A hung-up socket stays readable; stop watching it so the loop does not spin. */
static void drop_watch(struct x11_display *d)
{
    if (d->watch > 0) yasl_loop_del_fd(d->loop, d->watch);
    d->watch = 0;
}

/* Before the wait: dispatch what Xlib already holds, deliver pending redraws,
 * and send queued requests. Loss is final, so a lost display only drops its watch. */
static bool prepare(struct yasl_private_display *base)
{
    struct x11_display *d = (struct x11_display *)base;
    if (!d->lost) {
        dispatch(base);
        flush(base);
        present_arm_no_feedback(d);
    }
    if (d->lost) {
        drop_watch(d);
        present_drain_lost(d);
        return false;
    }
    /* Synchronous X replies during refresh can leave events queued in Xlib. */
    return XEventsQueued(d->native, QueuedAlready) > 0;
}

static void check(struct yasl_private_display *base)
{
    struct x11_display *d = (struct x11_display *)base;
    short revents = d->watch > 0 ? yasl_private_loop_revents(d->loop, d->watch) : 0;
    if (revents & (POLLERR | POLLHUP)) display_lost(d);
    if (d->lost) {
        drop_watch(d);
        present_drain_lost(d);
        return;
    }
    if (revents & POLLIN) dispatch(base);
}

#if YASL_HAS_XRANDR
/* The frame interval of a mode in nanoseconds: hTotal * vTotal / dotClock
 * seconds. Zero when the mode is not usable or its interval is outside
 * 2 ms to 100 ms. */
static double mode_refresh_ns(const XRRScreenResources *resources, RRMode mode)
{
    for (int i = 0; i < resources->nmode; i++) {
        const XRRModeInfo *info = &resources->modes[i];
        if (info->id != mode || info->dotClock == 0 || !info->hTotal || !info->vTotal)
            continue;
        double total = (double)info->hTotal * (double)info->vTotal;
        double ns = 1e9 * total / (double)info->dotClock;
        return ns >= 2e6 && ns <= 100e6 ? ns : 0;
    }
    return 0;
}

/* Frame interval of the active mode of the primary output, or of the first
 * active output. Zero when RandR gives no usable mode. */
static double randr_refresh_ns(struct x11_display *d)
{
    if (!x11_syms()->xrandr_ready) return 0;
    Window root = RootWindow(d->native, d->screen);
    XRRScreenResources *resources = XRRGetScreenResourcesCurrent(d->native, root);
    if (!resources) return 0;
    RROutput primary = XRRGetOutputPrimary(d->native, root);
    double first = 0;
    for (int i = 0; i < resources->noutput; i++) {
        XRROutputInfo *output = XRRGetOutputInfo(d->native, resources, resources->outputs[i]);
        if (!output) continue;
        double ns = 0;
        if (output->crtc) {
            XRRCrtcInfo *crtc = XRRGetCrtcInfo(d->native, resources, output->crtc);
            if (crtc) {
                if (crtc->mode) ns = mode_refresh_ns(resources, crtc->mode);
                XRRFreeCrtcInfo(crtc);
            }
        }
        bool is_primary = !primary || resources->outputs[i] == primary;
        XRRFreeOutputInfo(output);
        if (ns && is_primary) { first = ns; break; }
        if (ns && !first) first = ns;
    }
    XRRFreeScreenResources(resources);
    return first;
}

static bool output_name_is_xwayland(const char *name, int len)
{
    return name && len >= 8 && strncmp(name, "XWAYLAND", 8) == 0;
}

/* Fallback for Xwayland before 23.1, which lacks the XWAYLAND extension but names its
 * RandR outputs XWAYLAND0, XWAYLAND1, and so on. */
static bool randr_has_xwayland_output(struct x11_display *d)
{
    if (!x11_syms()->xrandr_ready) return false;
    Window root = RootWindow(d->native, d->screen);
    XRRScreenResources *resources = XRRGetScreenResourcesCurrent(d->native, root);
    if (!resources) return false;
    bool found = false;
    for (int i = 0; i < resources->noutput && !found; i++) {
        XRROutputInfo *output = XRRGetOutputInfo(d->native, resources, resources->outputs[i]);
        if (!output) continue;
        if (output_name_is_xwayland(output->name, output->nameLen))
            found = true;
        XRRFreeOutputInfo(output);
    }
    XRRFreeScreenResources(resources);
    return found;
}
#endif

/* A rectangle in device pixels, from the workarea property. */
struct yasl_monitor_screen_area { int x, y, width, height; };

#if YASL_HAS_XRANDR
/* The workarea that EWMH defines for the whole screen. Without the property
 * the window manager reserves no part of the screen. */
static bool net_workarea(struct x11_display *d, struct yasl_monitor_screen_area *out)
{
    out->x = out->y = out->width = out->height = 0;
    if (!d->native || d->net_workarea == None) return false;
    Atom type = None;
    int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(d->native, RootWindow(d->native, d->screen), d->net_workarea,
                           0, 4, False, XA_CARDINAL, &type, &format, &count,
                           &after, &data) != Success || !data)
        return false;
    bool valid = type == XA_CARDINAL && format == 32 && count >= 4;
    if (valid) {
        const long *values = (const long *)data;
        out->x = (int)values[0];
        out->y = (int)values[1];
        out->width = (int)values[2];
        out->height = (int)values[3];
    }
    XFree(data);
    return valid;
}

/* RandR reports device pixels. Monitor geometry is reported in logical units,
 * like every other backend. */
static void monitor_extent(struct yasl_monitor_info *m, const XRRMonitorInfo *mi,
                           uint32_t scale_120)
{
    m->x = yasl_scale_logical_px(mi->x, scale_120);
    m->y = yasl_scale_logical_px(mi->y, scale_120);
    m->width = yasl_scale_logical_px(mi->width, scale_120);
    m->height = yasl_scale_logical_px(mi->height, scale_120);
    m->work_x = m->x;
    m->work_y = m->y;
    m->work_width = m->width;
    m->work_height = m->height;
}

/* RandR gives the logical bounds, the physical size, and the primary flag of
 * each monitor. The CRTC of an output gives its refresh rate and rotation. */
static int display_monitors(struct yasl_private_display *base,
        struct yasl_monitor_info *out, int capacity)
{
    struct x11_display *d = (struct x11_display *)base;
    if (!d->native || !x11_syms()->xrandr_ready) return 0;
    Window root = RootWindow(d->native, d->screen);
    int nmonitors = 0;
    XRRMonitorInfo *mons = XRRGetMonitors(d->native, root, True, &nmonitors);
    if (!mons) return 0;
    XRRScreenResources *resources = XRRGetScreenResourcesCurrent(d->native, root);
    struct yasl_monitor_screen_area area;
    bool has_area = net_workarea(d, &area);
    int count = 0;
    for (int i = 0; i < nmonitors; i++) {
        const XRRMonitorInfo *mi = &mons[i];
        if (!out || count >= capacity) { count++; continue; }
        struct yasl_monitor_info *m = &out[count++];
        *m = (struct yasl_monitor_info){0};
        monitor_extent(m, mi, d->scale_120);
        m->physical_width_mm = mi->mwidth;
        m->physical_height_mm = mi->mheight;
        m->primary = mi->primary != 0;
        m->scale = yasl_scale_to_double(d->scale_120);
        if (mi->mwidth > 0)
            m->dpi = (double)mi->width * 25.4 / (double)mi->mwidth;
        if (has_area) {
            int area_left = yasl_scale_logical_px(area.x, d->scale_120);
            int area_top = yasl_scale_logical_px(area.y, d->scale_120);
            int left = m->x > area_left ? m->x : area_left;
            int top = m->y > area_top ? m->y : area_top;
            int area_right = yasl_scale_logical_px(area.x + area.width, d->scale_120);
            int area_bottom = yasl_scale_logical_px(area.y + area.height, d->scale_120);
            int right = (m->x + m->width < area_right) ? m->x + m->width : area_right;
            int bottom = (m->y + m->height < area_bottom) ? m->y + m->height : area_bottom;
            if (right > left && bottom > top) {
                m->work_x = left;
                m->work_y = top;
                m->work_width = right - left;
                m->work_height = bottom - top;
            }
        }
        for (int j = 0; j < mi->noutput; j++) {
            XRROutputInfo *output = resources
                                  ? XRRGetOutputInfo(d->native, resources, mi->outputs[j]) : NULL;
            if (!output) continue;
            if (j == 0 && output->name)
                snprintf(m->name, sizeof(m->name), "%s", output->name);
            if (output->crtc) {
                XRRCrtcInfo *crtc = XRRGetCrtcInfo(d->native, resources, output->crtc);
                if (crtc) {
                    double ns = crtc->mode ? mode_refresh_ns(resources, crtc->mode) : 0;
                    if (ns > 0) m->refresh_hz = 1e9 / ns;
                    if (crtc->rotation & RR_Rotate_90) m->orientation = YASL_ORIENTATION_90;
                    else if (crtc->rotation & RR_Rotate_180) m->orientation = YASL_ORIENTATION_180;
                    else if (crtc->rotation & RR_Rotate_270) m->orientation = YASL_ORIENTATION_270;
                    XRRFreeCrtcInfo(crtc);
                }
            }
            XRRFreeOutputInfo(output);
            if (m->refresh_hz > 0) break;
        }
    }
    if (resources) XRRFreeScreenResources(resources);
    XRRFreeMonitors(mons);
    return count;
}
#else
static int display_monitors(struct yasl_private_display *base,
        struct yasl_monitor_info *out, int capacity)
{
    (void)base; (void)out; (void)capacity;
    return 0;
}
#endif

static double display_refresh_ns(struct x11_display *d)
{
#if YASL_HAS_XRANDR
    double ns = randr_refresh_ns(d);
    if (ns > 0) return ns;
#else
    (void)d;
#endif
    return YASL_PRIVATE_REFRESH_DEFAULT_NS;
}

static struct yasl_private_display *display_open(struct yasl_loop *loop,
        const struct yasl_private_display_spec *spec)
{
    struct x11_display *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    if (!x11_load_syms()) { free(d); errno = ENODEV; return NULL; }
    d->base.ops = &yasl_x11_backend;
    /* GL rendering threads call Xlib, so it must be thread-safe before the first connection. */
    static bool threads_ready;
    if (!threads_ready) {
        if (!XInitThreads()) { free(d); errno = ENODEV; return NULL; }
        threads_ready = true;
    }
    d->native = XOpenDisplay(NULL);
    if (!d->native) { free(d); errno = ENODEV; return NULL; }
    XSetIOErrorExitHandler(d->native, yasl_private_x11_io_exit_handler, d);
    display_register(d);
    d->base.native_handle = d->native;
    d->screen = DefaultScreen(d->native);
    d->scale_120 = scale_from_xft_dpi(d->native);
    d->refresh_ns = display_refresh_ns(d);
    atomic_store(&d->refresh_atomic, (uint64_t)d->refresh_ns);
#if YASL_HAS_XRANDR
    {
        int event_base = 0, error_base = 0;
        if (x11_syms()->xrandr_ready &&
            XRRQueryExtension(d->native, &event_base, &error_base)) {
            d->randr_event_base = event_base;
            XRRSelectInput(d->native, RootWindow(d->native, d->screen),
                           RRScreenChangeNotifyMask | RROutputChangeNotifyMask |
                           RRCrtcChangeNotifyMask);
        }
    }
#endif
    XVisualInfo argb;
    if (XMatchVisualInfo(d->native, d->screen, 32, TrueColor, &argb)) {
        d->argb_visual = argb.visual;
        d->argb_depth = argb.depth;
    }
    d->has_shm = x11_dl.xext_ready && XShmQueryExtension(d->native);
    if (d->has_shm) {
        int shm_major = 0, shm_minor = 0;
        Bool pixmaps = False;
        if (XShmQueryVersion(d->native, &shm_major, &shm_minor, &pixmaps) && pixmaps)
            d->shm_pixmaps = true;
    }
    int xkb_opcode = 0, xkb_event = 0, xkb_error = 0;
    int xkb_major = XkbMajorVersion, xkb_minor = XkbMinorVersion;
    d->has_xkb = XkbQueryExtension(d->native, &xkb_opcode, &xkb_event, &xkb_error, &xkb_major, &xkb_minor);
    d->xkb_event = xkb_event;
    if (d->has_xkb) {
        unsigned events = XkbNewKeyboardNotifyMask | XkbMapNotifyMask | XkbNamesNotifyMask;
        XkbSelectEvents(d->native, XkbUseCoreKbd, events, events);
        refresh_keyboard(d);
    }
    int xi_event_base, xi_error_base;
    int major = 2, minor = 0;
    d->xi2 = x11_dl.xi_ready &&
             XQueryExtension(d->native, "XInputExtension", &d->xi_opcode,
                            &xi_event_base, &xi_error_base) &&
             XIQueryVersion(d->native, &major, &minor) == Success && major >= 2;
    if (d->xi2) {
        d->abs_pressure = XInternAtom(d->native, "Abs Pressure", False);
        d->abs_tilt_x = XInternAtom(d->native, "Abs Tilt X", False);
        d->abs_tilt_y = XInternAtom(d->native, "Abs Tilt Y", False);
        d->abs_rotation = XInternAtom(d->native, "Abs Rotation", False);
        d->abs_distance = XInternAtom(d->native, "Abs Distance", False);
        d->abs_tangential = XInternAtom(d->native, "Abs TPressure", False);
        d->abs_wheel = XInternAtom(d->native, "Abs Wheel", False);
        d->tool_type = XInternAtom(d->native, "Wacom Tool Type", False);
        d->eraser = XInternAtom(d->native, "ERASER", False);
        d->brush = XInternAtom(d->native, "BRUSH", False);
        d->airbrush = XInternAtom(d->native, "AIRBRUSH", False);
        d->pencil = XInternAtom(d->native, "PENCIL", False);
        unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {0};
        XISetMask(bits, XI_HierarchyChanged);
        XISetMask(bits, XI_DeviceChanged);
        XISetMask(bits, XI_RawMotion);
        XIEventMask mask = {XIAllDevices, sizeof(bits), bits};
        XISelectEvents(d->native, RootWindow(d->native, d->screen), &mask, 1);
    }
    int present_event, present_error;
    if (XQueryExtension(d->native, "Present", &d->present_opcode, &present_event, &present_error)) {
        /* Present events reach the Xlib queue only through a converter. A cookie
         * converter would allocate per event, so this converter decodes each event into
         * Xlib's event slot and chains the GenericEvents of other extensions. */
        present_wire_opcode = d->present_opcode;
        previous_generic_converter = XESetWireToEvent(d->native, GenericEvent, present_wire_to_event);
    } else {
        d->present_opcode = 0;
    }
    int xfixes_event, xfixes_error;
    if (XQueryExtension(d->native, "XFIXES", &d->xfixes_opcode, &xfixes_event, &xfixes_error)) {
        uint32_t fixes_major = 0, fixes_minor = 0;
        if (xfixes_query_version(d->native, d->xfixes_opcode, 5, 0, &fixes_major, &fixes_minor))
            d->xfixes_major = fixes_major;
    } else {
        d->xfixes_opcode = 0;
    }
    int xwayland_opcode, xwayland_event, xwayland_error;
    d->xwayland = XQueryExtension(d->native, "XWAYLAND", &xwayland_opcode, &xwayland_event,
                                  &xwayland_error);
#if YASL_HAS_XRANDR
    if (!d->xwayland)
        d->xwayland = randr_has_xwayland_output(d);
#endif
    if (!loop) {
        d->loop = yasl_loop_create();
        d->owns_loop = true;
    } else {
        d->loop = loop;
    }
    d->base.loop = d->loop;
    d->app_id = strdup(spec && spec->app_id ? spec->app_id : "YASL");
    d->base.app_id = d->app_id;
    if (!d->loop || !d->app_id) {
        if (d->owns_loop) yasl_loop_destroy(d->loop);
        free(d->app_id);
        XCloseDisplay(d->native);
        display_unregister(d);
        free(d);
        return NULL;
    }
    d->im = XOpenIM(d->native, NULL, NULL, NULL);
    d->xkb_context = yasl_linux_xkb_context_new();
    d->selection_window = XCreateSimpleWindow(d->native,
            RootWindow(d->native, d->screen), 0, 0, 1, 1, 0, 0, 0);
#define ATOM(field, name) d->field = XInternAtom(d->native, name, False)
    ATOM(protocols, "WM_PROTOCOLS");
    ATOM(delete_window, "WM_DELETE_WINDOW");
    ATOM(utf8, "UTF8_STRING");
    ATOM(clipboard, "CLIPBOARD");
    ATOM(targets, "TARGETS");
    ATOM(paste_property, "YASL_PRIVATE_SELECTION");
    ATOM(incr, "INCR");
    ATOM(timestamp, "TIMESTAMP");
    ATOM(multiple, "MULTIPLE");
    ATOM(pair, "ATOM_PAIR");
    ATOM(net_name, "_NET_WM_NAME");
    ATOM(net_state, "_NET_WM_STATE");
    ATOM(motif_hints, "_MOTIF_WM_HINTS");
    ATOM(fullscreen, "_NET_WM_STATE_FULLSCREEN");
    ATOM(maximized_h, "_NET_WM_STATE_MAXIMIZED_HORZ");
    ATOM(maximized_v, "_NET_WM_STATE_MAXIMIZED_VERT");
    ATOM(hidden, "_NET_WM_STATE_HIDDEN");
    ATOM(net_moveresize, "_NET_WM_MOVERESIZE");
    ATOM(net_supported, "_NET_SUPPORTED");
    ATOM(net_workarea, "_NET_WORKAREA");
    ATOM(xdnd_aware, "XdndAware");
    ATOM(xdnd_enter, "XdndEnter");
    ATOM(xdnd_position, "XdndPosition");
    ATOM(xdnd_status, "XdndStatus");
    ATOM(xdnd_leave, "XdndLeave");
    ATOM(xdnd_drop, "XdndDrop");
    ATOM(xdnd_finished, "XdndFinished");
    ATOM(xdnd_selection, "XdndSelection");
    ATOM(xdnd_action_copy, "XdndActionCopy");
    ATOM(xdnd_type_list, "XdndTypeList");
#undef ATOM
    int fail_errno = 0;
    if (d->loop) {
        d->watch = yasl_loop_add_fd(d->loop, ConnectionNumber(d->native), POLLIN, ready, &d->base);
        if (d->watch < 0) {
            fail_errno = errno;
            goto fail;
        }
    }
#if YASL_HAS_EGL
    int mutex_error = pthread_mutex_init(&d->egl_mutex, NULL);
    if (mutex_error) {
        fail_errno = mutex_error;
        goto fail;
    }
#endif
    return &d->base;

fail:
    if (d->watch > 0) yasl_loop_del_fd(d->loop, d->watch);
    if (d->im) XCloseIM(d->im);
    yasl_linux_xkb_compose_destroy(&d->compose);
    if (d->xkb_context) xkb_context_unref(d->xkb_context);
    XDestroyWindow(d->native, d->selection_window);
    XCloseDisplay(d->native);
    display_unregister(d);
    free(d->app_id);
    if (d->owns_loop) yasl_loop_destroy(d->loop);
    free(d);
    if (fail_errno) errno = fail_errno;
    return NULL;
}

static void display_close(struct yasl_private_display *base)
{
    struct x11_display *d = (struct x11_display *)base;
    assert(!d->surfaces && "destroy every surface before its display");
    drag_cancel(base);
    cancel_pastes(d, NULL);
    incr_cancel_all(d);
    if (d->loop && d->watch > 0) yasl_loop_del_fd(d->loop, d->watch);
    if (d->owns_loop && d->loop) {
        yasl_loop_destroy(d->loop);
        d->loop = NULL;
        d->base.loop = NULL;
    }
    if (d->im) XCloseIM(d->im);
    yasl_linux_xkb_compose_destroy(&d->compose);
    if (d->xkb_context) xkb_context_unref(d->xkb_context);
    clear_pointers(d);
#if YASL_HAS_EGL
    pthread_mutex_lock(&d->egl_mutex);
    yasl_linux_egl_display_close(&d->egl);
    pthread_mutex_unlock(&d->egl_mutex);
    pthread_mutex_destroy(&d->egl_mutex);
#endif
    for (size_t i = 0; i < sizeof(d->cursors) / sizeof(d->cursors[0]); i++) {
        if (d->cursors[i]) {
            if (!d->lost) XFreeCursor(d->native, d->cursors[i]);
            d->cursors[i] = None;
        }
    }
    if (!d->lost) XDestroyWindow(d->native, d->selection_window);
    /* Still registered during the close: a late IO error must reach our handlers,
     * because the default handler would exit. */
    XCloseDisplay(d->native);
    display_unregister(d);
    free(d->selection[0]);
    free(d->selection[1]);
    free(d->app_id);
    free(d);
}

/* Query the X server here. Only yasl_has_feature() probes the Vulkan loader
 * and checks for VK_KHR_surface and VK_KHR_xlib_surface. */
static bool vulkan_ready(struct x11_display *d)
{
    if (!d->vulkan_probed) {
        d->vulkan_probed = true;
#if YASL_HAS_VULKAN
        int opcode, event, error;
        d->vulkan_ready = d->native &&
            (d->has_shm || XQueryExtension(d->native, "DRI3", &opcode, &event, &error));
#endif
    }
    return d->vulkan_ready;
}

static uint32_t caps(const struct yasl_private_display *d)
{
    struct x11_display *display = (struct x11_display *)d;
    uint32_t result = YASL_PRIVATE_CAP_POPUPS | YASL_PRIVATE_CAP_DRAG |
        YASL_PRIVATE_CAP_DRAG_CARRY | YASL_PRIVATE_CAP_PLACE_WINDOW |
        YASL_PRIVATE_CAP_PRIMARY_SELECTION | YASL_PRIVATE_CAP_CSD |
        YASL_PRIVATE_CAP_NATIVE_GRAPHICS | YASL_PRIVATE_CAP_TEXT_INPUT;
    if (vulkan_ready(display)) result |= YASL_PRIVATE_CAP_VULKAN;
    if (display->xi2)
        result |= YASL_PRIVATE_CAP_TABLET | YASL_PRIVATE_CAP_RELATIVE_POINTER;
    return result;
}

static bool copy_text(struct yasl_private_display *base, enum yasl_private_selection sel, const char *text)
{
    if (!text || (sel != YASL_PRIVATE_CLIPBOARD && sel != YASL_PRIVATE_PRIMARY)) {
        errno = EINVAL;
        return false;
    }
    struct x11_display *d = (struct x11_display *)base;
    char *value = strdup(text);
    if (!value) { errno = ENOMEM; return false; }
    free(d->selection[sel]);
    d->selection[sel] = value;
    /* Take ownership at the latest key or button time; TIMESTAMP reports it. */
    d->selection_time[sel] = d->last_time;
    XSetSelectionOwner(d->native, sel == YASL_PRIVATE_PRIMARY ? XA_PRIMARY : d->clipboard,
                        d->selection_window, d->last_time);
    XFlush(d->native);
    return true;
}

static bool request_paste(struct yasl_private_display *base, enum yasl_private_selection sel,
                          struct yasl_surface *target, uint64_t id)
{
    if (!target || (sel != YASL_PRIVATE_CLIPBOARD && sel != YASL_PRIVATE_PRIMARY)) {
        errno = EINVAL;
        return false;
    }
    struct x11_display *d = (struct x11_display *)base;
    struct x11_surface *s = (struct x11_surface *)target;
    if (s->destroyed || target->display != base) { errno = EINVAL; return false; }
    Atom selection = sel == YASL_PRIVATE_PRIMARY ? XA_PRIMARY : d->clipboard;
    Window owner = XGetSelectionOwner(d->native, selection);
    if (owner == None) {
        yasl_private_surface_complete_paste(target, id, YASL_PRIVATE_TRANSFER_UNAVAILABLE, NULL, 0);
        return true;
    }
    if (owner == d->selection_window) {
        const char *text = d->selection[sel];
        if (text)
            yasl_private_surface_complete_paste(target, id, YASL_PRIVATE_TRANSFER_OK, text, strlen(text));
        else
            yasl_private_surface_complete_paste(target, id, YASL_PRIVATE_TRANSFER_UNAVAILABLE, NULL, 0);
        return true;
    } else {
        struct paste_request *r = receive_new(d, selection, s, id);
        if (!r) return false;
        XConvertSelection(d->native, selection, d->utf8, d->paste_property,
                            r->window, CurrentTime);
        XFlush(d->native);
        return true;
    }
}

static struct input_queue *surface_input_queue(struct yasl_surface *base)
{
    return &((struct x11_surface *)base)->input;
}

static void schedule_redraw(struct yasl_surface *base)
{
    struct x11_surface *s = (struct x11_surface *)base;
    if (!s->destroyed) {
        s->want_draw = true;
        struct x11_display *d = (struct x11_display *)base->display;
        if (d && d->loop)
            yasl_private_loop_wake(d->loop);
    }
}

static struct yasl_private_geometry geometry(const struct yasl_surface *s)
{
    const struct x11_surface *x = (const struct x11_surface *)s;
    return (struct yasl_private_geometry){x->size, x->base.scale_120};
}
static void *native_display(struct yasl_private_display *d) { return ((struct x11_display *)d)->native; }
static void *native_surface(struct yasl_surface *s) { return (void *)(uintptr_t)((struct x11_surface *)s)->window; }

static struct yasl_private_timing timing(const struct yasl_surface *base)
{
    const struct x11_surface *s = (const struct x11_surface *)base;
    struct yasl_private_frame_clock clock = s->clock;
    /* GL swaps record their submission time only in the atomic presented_ns, because
     * they can run on a rendering thread while the loop thread reads s->clock. */
    if (base->presenter == YASL_PRIVATE_PRESENTER_GL) {
        uint64_t swapped = atomic_load(&base->presented_ns);
        if (swapped > clock.last_present_ns) {
            clock.last_present_ns = swapped;
            clock.source = YASL_PRIVATE_TIMING_SUBMISSION;
        }
    }
    struct yasl_private_timing t = {.refresh_ns = clock.refresh_ns,
        .last_present_ns = clock.last_present_ns,
        .next_present_ns = yasl_private_clock_next_present_ns(&clock),
        .source = clock.source};
    yasl_private_clock_resize_stats(&clock, &t.resize);
    return t;
}

static void cursor(struct yasl_surface *base, enum yasl_private_cursor cursor)
{
    static const unsigned shapes[] = {XC_left_ptr, XC_xterm, XC_hand2, XC_crosshair,
        XC_fleur, XC_bottom_right_corner, XC_bottom_left_corner,
        XC_sb_h_double_arrow, XC_sb_v_double_arrow};
    struct x11_surface *s = (struct x11_surface *)base;
    if (s->destroyed || (unsigned)cursor > YASL_PRIVATE_CURSOR_HIDDEN) return;
    struct x11_display *d = (struct x11_display *)base->display;
    if (!d->native) return;

    if (!d->cursors[cursor]) {
        if (cursor == YASL_PRIVATE_CURSOR_HIDDEN) {
            char bits[] = {0};
            Pixmap pixmap = XCreateBitmapFromData(d->native, s->window, bits, 1, 1);
            XColor color = {0};
            d->cursors[cursor] = XCreatePixmapCursor(d->native, pixmap, pixmap, &color, &color, 0, 0);
            XFreePixmap(d->native, pixmap);
        } else if ((unsigned)cursor < sizeof(shapes) / sizeof(shapes[0])) {
            d->cursors[cursor] = XCreateFontCursor(d->native, shapes[cursor]);
        }
    }
    if (d->cursors[cursor])
        XDefineCursor(d->native, s->window, d->cursors[cursor]);
    s->cursor_shape = cursor;
}

/* X11 has no pointer-lock protocol. A grab confines the pointer to the window,
 * the hidden cursor removes the arrow, and the position stays frozen while the
 * app reads the raw XI2 deltas. */
static bool surface_set_pointer_mode(struct yasl_surface *base,
                                    enum yasl_private_pointer_mode mode)
{
    struct x11_surface *s;
    struct x11_display *d;
    if (!movable_toplevel(base, &s, &d)) return false;
    bool relative = mode == YASL_PRIVATE_POINTER_RELATIVE;
    if (relative == s->relative) return true;
    if (!d->native) { errno = ENODEV; return false; }
    if (relative) {
        if (!d->xi2) { errno = ENOTSUP; return false; }
        enum yasl_private_cursor saved = s->cursor_shape;
        cursor(base, YASL_PRIVATE_CURSOR_HIDDEN);
        s->cursor_shape = saved;
        if (XGrabPointer(d->native, s->window, False,
                PointerMotionMask | ButtonPressMask | ButtonReleaseMask,
                GrabModeAsync, GrabModeAsync, s->window,
                d->cursors[YASL_PRIVATE_CURSOR_HIDDEN], CurrentTime) != GrabSuccess) {
            cursor(base, saved);
            errno = EBUSY;
            return false;
        }
        Window root = None, child = None;
        int root_x = 0, root_y = 0, win_x = 0, win_y = 0;
        unsigned buttons = 0;
        if (XQueryPointer(d->native, s->window, &root, &child, &root_x, &root_y,
                &win_x, &win_y, &buttons))
            s->relative_pos = (struct yasl_private_vector2i){win_x, win_y};
        else
            s->relative_pos = (struct yasl_private_vector2i){s->size.x / 2, s->size.y / 2};
        s->relative = true;
        s->input.relative = true;
    } else {
        XUngrabPointer(d->native, CurrentTime);
        s->relative = false;
        s->input.relative = false;
        cursor(base, s->cursor_shape);
    }
    XFlush(d->native);
    return true;
}

static bool place(struct yasl_surface *base, struct yasl_private_vector2i at)
{
    struct x11_surface *s = (struct x11_surface *)base;
    struct x11_display *d = (struct x11_display *)base->display;
    Window root, child;
    int root_x, root_y, x, y;
    unsigned mask;
    if (s->destroyed || !d->native || !XQueryPointer(d->native, s->window,
            &root, &child, &root_x, &root_y, &x, &y, &mask)) return false;
    XMoveWindow(d->native, s->window, root_x - at.x, root_y - at.y);
    return true;
}

static uint32_t xsettings_card(const unsigned char *p, int size, bool msb)
{
    uint32_t v = 0;
    for (int i = 0; i < size; i++)
        v |= (uint32_t)p[i] << (8 * (msb ? size - 1 - i : i));
    return v;
}

/* Find an integer in an _XSETTINGS_SETTINGS blob: a byte-order byte, three
 * pad bytes, a serial, a count, then entries of type, pad, name length, name
 * padded to four bytes, serial, and a typed value. */
static bool xsettings_int(const unsigned char *p, size_t len, const char *name, int32_t *out)
{
    if (len < 12) return false;
    bool msb = p[0] == MSBFirst;
    uint32_t n = xsettings_card(p + 8, 4, msb);
    size_t want = strlen(name);
    size_t off = 12;
    for (uint32_t i = 0; i < n; i++) {
        if (len - off < 4) return false;
        unsigned type = p[off];
        size_t name_len = xsettings_card(p + off + 2, 2, msb);
        size_t padded = (name_len + 3) & ~(size_t)3;
        const unsigned char *entry_name = p + off + 4;
        off += 4;
        if (len - off < padded + 4) return false;
        off += padded + 4;
        size_t value_len;
        if (type == 0) {
            value_len = 4;
        } else if (type == 1) {
            if (len - off < 4) return false;
            size_t str_len = xsettings_card(p + off, 4, msb);
            if (str_len > len) return false;
            value_len = 4 + ((str_len + 3) & ~(size_t)3);
        } else if (type == 2) {
            value_len = 8;
        } else {
            return false;
        }
        if (len - off < value_len) return false;
        if (type == 0 && name_len == want && memcmp(entry_name, name, want) == 0) {
            *out = (int32_t)xsettings_card(p + off, 4, msb);
            return true;
        }
        off += value_len;
    }
    return false;
}

static int double_click_ms(const struct yasl_private_display *base)
{
    const struct x11_display *d = (const struct x11_display *)base;
    if (d->native) {
        char name[32];
        snprintf(name, sizeof(name), "_XSETTINGS_S%d", d->screen);
        Atom selection = XInternAtom(d->native, name, True);
        Atom property = XInternAtom(d->native, "_XSETTINGS_SETTINGS", True);
        Window owner = selection ? XGetSelectionOwner(d->native, selection) : None;
        Atom actual;
        int format;
        unsigned long count, left;
        unsigned char *data = NULL;
        int32_t ms;
        if (owner && property &&
            XGetWindowProperty(d->native, owner, property, 0, 0x10000, False, property,
                               &actual, &format, &count, &left, &data) == Success &&
            data && actual == property && format == 8 &&
            xsettings_int(data, count, "Net/DoubleClickTime", &ms)) {
            XFree(data);
            return ms;
        }
        if (data) XFree(data);
    }
    return portal_double_click_ms();
}

static bool read_pixels(struct yasl_surface *base, uint32_t *out, size_t cap,
                        struct yasl_private_vector2i *size)
{
    struct x11_surface *s = (struct x11_surface *)base;
    if (s->destroyed || s->direct_acquired) return false;
    if (s->shm_present) {
        int idx = s->last_committed >= 0 ? s->last_committed : s->last_presented;
        if (idx < 0 || !s->shm_bufs[idx].pixels) return false;
        return yasl_private_copy_frame(s->shm_bufs[idx].pixels, s->size, out, cap, size);
    }
    /* presented stays set from the last commit until the next acquisition or resize. */
    if (!s->presented || !s->pixels) return false;
    return yasl_private_copy_frame(s->pixels, s->size, out, cap, size);
}

static void drag_end(struct x11_display *d, enum yasl_private_drag_end how)
{
    if (!d || !d->drag.active) return;
    struct yasl_private_drag_listener l = d->drag.listener;
    void *ud = d->drag.ud;
    struct x11_surface *hover = d->drag.hover;
    struct yasl_private_vector2i hover_pos = d->drag.hover_pos;

    d->drag.active = false;
    d->drag.listener = (struct yasl_private_drag_listener){0};
    d->drag.hover = NULL;
    d->drag.origin = NULL;
    d->drag.carried = NULL;

    if (d->drag.icon_window && d->native) {
        XDestroyWindow(d->native, d->drag.icon_window);
        d->drag.icon_window = None;
    }
    if (d->drag.icon_pixmap && d->native) {
        XFreePixmap(d->native, d->drag.icon_pixmap);
        d->drag.icon_pixmap = None;
    }

    if (hover && !hover->destroyed) {
        if (how == YASL_PRIVATE_DRAG_DROPPED)
            yasl_private_surface_notify_drag(&hover->base, YASL_PRIVATE_DRAG_DROP, hover_pos);
        else
            yasl_private_surface_notify_drag(&hover->base, YASL_PRIVATE_DRAG_LEAVE, hover_pos);
    }

    if (l.end)
        l.end(ud, how);
}

static bool drag_start(struct yasl_private_display *base, struct yasl_surface *origin,
                       const struct yasl_private_drag_image *image,
                       const struct yasl_private_drag_listener *l, void *ud)
{
    struct x11_display *d = (struct x11_display *)base;
    if (!d || !origin || !l) { errno = EINVAL; return false; }
    if (d->drag.active) { errno = EBUSY; return false; }
    /* A drag starts from a press. Without a connection there is no pointer state to read. */
    if (d->native && !held_button(d, ((struct x11_surface *)origin)->window, NULL, NULL)) {
        errno = ESTALE;
        return false;
    }
    d->drag.active = true;
    d->drag.origin = (struct x11_surface *)origin;
    d->drag.carried = NULL;
    d->drag.hover = NULL;
    d->drag.listener = *l;
    d->drag.ud = ud;
    d->drag.icon_window = None;
    d->drag.icon_pixmap = None;

    if (image && image->pixels && image->size.x > 0 && image->size.y > 0) {
        d->drag.hotspot = image->hotspot;
        int rx = 0, ry = 0;
        if (d->native) {
            Window root, child;
            int wx, wy;
            unsigned mask;
            XQueryPointer(d->native, RootWindow(d->native, d->screen),
                          &root, &child, &rx, &ry, &wx, &wy, &mask);
            int x = rx - image->hotspot.x;
            int y = ry - image->hotspot.y;
            XSetWindowAttributes attrs = {
                .override_redirect = True,
                .save_under = True,
            };
            d->drag.icon_window = XCreateWindow(d->native, RootWindow(d->native, d->screen),
                    x, y, (unsigned)image->size.x, (unsigned)image->size.y, 0,
                    CopyFromParent, InputOutput, CopyFromParent,
                    CWOverrideRedirect | CWSaveUnder, &attrs);
            if (d->drag.icon_window) {
                GC gc = XCreateGC(d->native, d->drag.icon_window, 0, NULL);
                XImage *im = XCreateImage(d->native, DefaultVisual(d->native, d->screen),
                        (unsigned)DefaultDepth(d->native, d->screen), ZPixmap, 0, NULL,
                        (unsigned)image->size.x, (unsigned)image->size.y, 32, 0);
                if (gc && im) {
                    im->data = malloc((size_t)im->bytes_per_line * (size_t)image->size.y);
                    if (im->data) {
                        bool direct = im->bits_per_pixel == 32 && im->red_mask == 0xff0000 &&
                                      im->green_mask == 0xff00 && im->blue_mask == 0xff;
                        for (int r = 0; r < image->size.y; r++) {
                            const uint32_t *row = image->pixels + (size_t)r * image->size.x;
                            if (direct) memcpy(im->data + (size_t)r * im->bytes_per_line, row, (size_t)image->size.x * 4);
                            else for (int c = 0; c < image->size.x; c++) {
                                uint32_t p = row[c];
                                XPutPixel(im, c, r, component((p >> 16) & 255, im->red_mask) |
                                        component((p >> 8) & 255, im->green_mask) | component(p & 255, im->blue_mask));
                            }
                        }
                        d->drag.icon_pixmap = XCreatePixmap(d->native, RootWindow(d->native, d->screen),
                                (unsigned)image->size.x, (unsigned)image->size.y,
                                (unsigned)DefaultDepth(d->native, d->screen));
                        if (d->drag.icon_pixmap) {
                            XPutImage(d->native, d->drag.icon_pixmap, gc, im, 0, 0, 0, 0,
                                      (unsigned)image->size.x, (unsigned)image->size.y);
                            XSetWindowBackgroundPixmap(d->native, d->drag.icon_window, d->drag.icon_pixmap);
                        }
                    }
                }
                if (im) XDestroyImage(im);
                if (gc) XFreeGC(d->native, gc);
                XMapRaised(d->native, d->drag.icon_window);
                XFlush(d->native);
            }
        }
    }
    return true;
}

static void drag_cancel(struct yasl_private_display *base)
{
    drag_end((struct x11_display *)base, YASL_PRIVATE_DRAG_CANCELLED);
}

static bool drag_carry(struct yasl_surface *base, struct yasl_private_vector2i offset)
{
    struct x11_display *d = (struct x11_display *)base->display;
    if (!d || !d->drag.active) { errno = EINVAL; return false; }
    if (d->drag.icon_window && d->native) {
        XDestroyWindow(d->native, d->drag.icon_window);
        d->drag.icon_window = None;
    }
    if (d->drag.icon_pixmap && d->native) {
        XFreePixmap(d->native, d->drag.icon_pixmap);
        d->drag.icon_pixmap = None;
    }
    d->drag.carried = (struct x11_surface *)base;
    d->drag.carry_offset = offset;
    return d->native ? place(base, offset) : true;
}

/* Intended for a press-driven move; it does not check that a button is held. */
static bool place_under_pointer(struct yasl_surface *base, struct yasl_private_vector2i at)
{
    return place(base, at);
}

static bool surface_update_text_input(struct yasl_surface *base)
{
    struct x11_surface *s = (struct x11_surface *)base;
    if (!s || s->destroyed || !base->display) return false;
    if (s->ic) {
        if (s->focused && base->text_input_active) XSetICFocus(s->ic);
        else XUnsetICFocus(s->ic);
    }
    return true;
}

static void set_ime_caret(struct yasl_surface *base, struct yasl_private_rect2i caret)
{
    struct x11_surface *s = (struct x11_surface *)base;
    if (!s) return;
    s->ime_caret = caret;
    if (s->ic) {
        XPoint spot = { (short)caret.x, (short)(caret.y + caret.height) };
        XVaNestedList preedit_attr = XVaCreateNestedList(0, XNSpotLocation, &spot, NULL);
        if (preedit_attr) {
            XSetICValues(s->ic, XNPreeditAttributes, preedit_attr, NULL);
            XFree(preedit_attr);
        }
    }
}

static const char *ime_preedit(const struct yasl_surface *base)
{
    const struct x11_surface *s = (const struct x11_surface *)base;
    return s ? s->ime_preedit : NULL;
}

static bool ime_preedit_cursor(const struct yasl_surface *base, int *begin, int *end)
{
    const struct x11_surface *s = (const struct x11_surface *)base;
    if (!s || !s->ime_preedit || s->ime_cursor_begin < 0)
        return false;
    if (begin) *begin = s->ime_cursor_begin;
    if (end) *end = s->ime_cursor_end;
    return true;
}

const struct yasl_backend_ops yasl_x11_backend = {
#if YASL_HAS_EGL
    .surface_create_gl = create_gl_surface,
    .gl_make_current = gl_make_current,
    .gl_get_proc_address = gl_get_proc_address,
    .gl_swap_interval = gl_swap_interval,
    .gl_swap_buffers = gl_swap_buffers,
#endif
    .type = YASL_PRIVATE_BACKEND_X11,
    .display_open = display_open,
    .display_close = display_close,
    .display_caps = caps,
    .display_prepare = prepare,
    .display_check = check,
    .display_copy_text = copy_text,
    .display_request_paste = request_paste,
    .display_drag_start = drag_start,
    .display_drag_cancel = drag_cancel,
    .surface_create_toplevel = create_toplevel,
    .surface_create_popup = surface_create_popup,
    .surface_popup_reposition = surface_popup_reposition,
    .surface_destroy = surface_destroy,
    .surface_input_queue = surface_input_queue,
    .surface_set_size = surface_set_size,
    .surface_set_fullscreen = surface_set_fullscreen,
    .surface_set_maximized = surface_set_maximized,
    .surface_minimize = surface_minimize,
    .surface_start_interactive_move_resize = surface_start_interactive_move_resize,
    .surface_set_title = set_title,
    .surface_schedule_redraw = schedule_redraw,
    .surface_frame_in_flight = present_in_flight,
    .surface_cpu_acquire = cpu_acquire,
    .surface_cpu_commit = cpu_commit,
    .surface_cpu_discard = cpu_discard,
    .surface_geometry = geometry,
    .surface_timing = timing,
    .surface_set_cursor = cursor,
    .surface_set_pointer_mode = surface_set_pointer_mode,
    .surface_drag_carry = drag_carry,
    .surface_place_under_pointer = place_under_pointer,
    .surface_read_pixels = read_pixels,
    .display_double_click_ms = double_click_ms,
    .surface_update_text_input = surface_update_text_input,
    .surface_set_ime_caret = set_ime_caret,
    .surface_ime_preedit = ime_preedit,
    .surface_ime_preedit_cursor = ime_preedit_cursor,
    .display_get_native_handle = native_display,
    .surface_get_native_handle = native_surface,
    .surface_get_position = surface_get_position,
    .display_monitors = display_monitors,
};
