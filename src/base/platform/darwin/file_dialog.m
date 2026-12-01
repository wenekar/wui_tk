/* macOS AppKit NSOpenPanel / NSSavePanel file chooser implementation (MRC). */

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#if defined(__has_include)
#  if __has_include(<UniformTypeIdentifiers/UniformTypeIdentifiers.h>)
#    import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#    define WUI_TK_HAVE_UTTYPE 1
#  endif
#endif
#ifndef WUI_TK_HAVE_UTTYPE
#  define WUI_TK_HAVE_UTTYPE 0
#endif
#include <dispatch/dispatch.h>

#include "base/file_dialog_internal.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef struct darwin_filter_copy {
    char *patterns;
} darwin_filter_copy;

typedef struct darwin_dialog_ctx {
    wui_tk_file_dialog_kind kind;
    uint32_t flags;
    void *parent_window;
    char *title;
    char *accept_label;
    char *default_dir;
    char *default_name;
    darwin_filter_copy *filters;
    size_t filter_count;
    wui_tk_file_dialog_done_fn done;
    void *userdata;
} darwin_dialog_ctx;

static char *dup_opt_cstr(const char *s, bool *oom) {
    if (!s || !s[0]) {
        return NULL;
    }
    char *copy = strdup(s);
    if (!copy) {
        *oom = true;
    }
    return copy;
}

static void darwin_ctx_free(darwin_dialog_ctx *ctx) {
    if (!ctx) {
        return;
    }
    free(ctx->title);
    free(ctx->accept_label);
    free(ctx->default_dir);
    free(ctx->default_name);
    if (ctx->filters) {
        for (size_t i = 0; i < ctx->filter_count; i++) {
            free(ctx->filters[i].patterns);
        }
        free(ctx->filters);
    }
    free(ctx);
}

static void apply_filters(NSSavePanel *panel, const darwin_dialog_ctx *ctx) {
    if (ctx->kind == WUI_TK_FILE_DIALOG_OPEN_FOLDER || ctx->filter_count == 0u) {
        return;
    }
    NSMutableArray<NSString *> *extensions = [NSMutableArray array];
    bool has_wildcard = false;
    for (size_t i = 0; i < ctx->filter_count && !has_wildcard; i++) {
        const char *p = ctx->filters[i].patterns;
        while (p && *p) {
            while (*p == ';' || isspace((unsigned char)*p)) {
                p++;
            }
            if (!*p) {
                break;
            }
            const char *start = p;
            while (*p && *p != ';') {
                p++;
            }
            const char *end = p;
            while (end > start && isspace((unsigned char)end[-1])) {
                end--;
            }
            size_t len = (size_t)(end - start);
            if ((len == 1u && start[0] == '*') ||
                (len == 3u && memcmp(start, "*.*", 3u) == 0)) {
                has_wildcard = true;
                break;
            }
            if (len > 2u && start[0] == '*' && start[1] == '.') {
                const char *ext_start = start + 2;
                size_t ext_len = len - 2u;
                bool simple = true;
                for (size_t j = 0; j < ext_len; j++) {
                    if (ext_start[j] == '*' || ext_start[j] == '?' || ext_start[j] == '/') {
                        simple = false;
                        break;
                    }
                }
                if (simple) {
                    NSString *ext = [[NSString alloc] initWithBytes:ext_start
                                                             length:ext_len
                                                           encoding:NSUTF8StringEncoding];
                    if (ext) {
                        if (![extensions containsObject:ext]) {
                            [extensions addObject:ext];
                        }
                        [ext release];
                    }
                }
            }
        }
    }
    /* Leave the panel unrestricted when any filter allows all files: AppKit
     * does not expose a built-in filter switcher, so restricting extensions
     * would grey out files that the caller explicitly allowed. */
    if (has_wildcard || extensions.count == 0u) {
        panel.allowsOtherFileTypes = YES;
        return;
    }
#if WUI_TK_HAVE_UTTYPE
    if (@available(macOS 11.0, *)) {
        NSMutableArray<UTType *> *types = [NSMutableArray arrayWithCapacity:extensions.count];
        for (NSString *ext in extensions) {
            UTType *ut = [UTType typeWithFilenameExtension:ext];
            if (ut) {
                [types addObject:ut];
            }
        }
        if (types.count > 0u) {
            panel.allowedContentTypes = types;
            if (ctx->kind == WUI_TK_FILE_DIALOG_SAVE) {
                panel.allowsOtherFileTypes = YES;
            }
        }
        return;
    }
#endif
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    panel.allowedFileTypes = extensions;
    if (ctx->kind == WUI_TK_FILE_DIALOG_SAVE) {
        panel.allowsOtherFileTypes = YES;
    }
#pragma clang diagnostic pop
}

static void deliver_urls(darwin_dialog_ctx *ctx, NSArray<NSURL *> *urls) {
    NSUInteger max_count = urls ? urls.count : 0u;
    char **paths = max_count > 0u ? (char **)calloc((size_t)max_count, sizeof(*paths)) : NULL;
    size_t count = 0u;
    wui_tk_status status = WUI_TK_OK;
    if (max_count > 0u && !paths) {
        status = WUI_TK_ERR_OUT_OF_MEMORY;
    } else {
        for (NSURL *url in urls) {
            if (!url.isFileURL) {
                continue;
            }
            const char *utf8 = url.path.UTF8String;
            if (!utf8 || !utf8[0]) {
                continue;
            }
            char *copy = strdup(utf8);
            if (!copy) {
                status = WUI_TK_ERR_OUT_OF_MEMORY;
                break;
            }
            paths[count++] = copy;
        }
        if (status == WUI_TK_OK && count == 0u) {
            status = WUI_TK_ERR_NOT_FOUND;
        }
    }
    wui_tk_file_dialog_result res = {
        .status = status,
        .paths = (status == WUI_TK_OK) ? (const char *const *)paths : NULL,
        .count = (status == WUI_TK_OK) ? count : 0u,
    };
    ctx->done(ctx->userdata, &res);
    if (paths) {
        for (size_t i = 0; i < count; i++) {
            free(paths[i]);
        }
        free(paths);
    }
}

static void present_panel(darwin_dialog_ctx *ctx) {
    @autoreleasepool {
        NSSavePanel *panel = nil;
        NSOpenPanel *open_panel = nil;
        if (ctx->kind == WUI_TK_FILE_DIALOG_SAVE) {
            panel = [NSSavePanel savePanel];
            panel.canCreateDirectories = YES;
            if (ctx->default_name) {
                NSString *name = [NSString stringWithUTF8String:ctx->default_name];
                if (name) {
                    panel.nameFieldStringValue = name;
                }
            }
        } else {
            open_panel = [NSOpenPanel openPanel];
            panel = open_panel;
            if (ctx->kind == WUI_TK_FILE_DIALOG_OPEN_FOLDER) {
                open_panel.canChooseFiles = NO;
                open_panel.canChooseDirectories = YES;
                open_panel.canCreateDirectories = YES;
            } else {
                open_panel.canChooseFiles = YES;
                open_panel.canChooseDirectories = NO;
            }
            open_panel.allowsMultipleSelection =
                (ctx->flags & WUI_TK_FILE_DIALOG_MULTIPLE) != 0u ? YES : NO;
        }

        if (!panel) {
            wui_tk_file_dialog_result res = {
                .status = WUI_TK_ERR_UNSUPPORTED,
                .paths = NULL,
                .count = 0u,
            };
            ctx->done(ctx->userdata, &res);
            darwin_ctx_free(ctx);
            return;
        }

        if (ctx->title) {
            NSString *title = [NSString stringWithUTF8String:ctx->title];
            if (title) {
                panel.title = title;
            }
        }
        if (ctx->accept_label) {
            NSString *prompt = [NSString stringWithUTF8String:ctx->accept_label];
            if (prompt) {
                panel.prompt = prompt;
            }
        }
        if (ctx->default_dir) {
            NSString *dir = [NSString stringWithUTF8String:ctx->default_dir];
            if (dir) {
                panel.directoryURL = [NSURL fileURLWithPath:dir isDirectory:YES];
            }
        }
        apply_filters(panel, ctx);

        void (^completion)(NSModalResponse) = ^(NSModalResponse response) {
            if (response == NSModalResponseOK) {
                if (open_panel) {
                    deliver_urls(ctx, open_panel.URLs);
                } else {
                    NSURL *url = panel.URL;
                    deliver_urls(ctx, url ? @[url] : @[]);
                }
            } else {
                wui_tk_file_dialog_result res = {
                    .status = WUI_TK_ERR_NOT_FOUND,
                    .paths = NULL,
                    .count = 0u,
                };
                ctx->done(ctx->userdata, &res);
            }
            darwin_ctx_free(ctx);
        };

        NSWindow *parent = (NSWindow *)(uintptr_t)ctx->parent_window;
        if (parent && parent.isVisible) {
            [panel beginSheetModalForWindow:parent completionHandler:completion];
        } else {
            [panel beginWithCompletionHandler:completion];
        }
    }
}

wui_tk_status wui_tk_file_dialog_platform_show(const wui_tk_file_dialog_request *request) {
    darwin_dialog_ctx *ctx = (darwin_dialog_ctx *)calloc(1u, sizeof(*ctx));
    if (!ctx) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    bool oom = false;
    ctx->kind = request->kind;
    ctx->flags = request->flags;
    if (request->parent.kind == WUI_TK_NATIVE_WINDOW_NSWINDOW) {
        ctx->parent_window = (void *)(uintptr_t)request->parent.ptr;
    }
    ctx->title = dup_opt_cstr(request->title, &oom);
    ctx->accept_label = dup_opt_cstr(request->accept_label, &oom);
    ctx->default_dir = dup_opt_cstr(request->default_dir, &oom);
    ctx->default_name = dup_opt_cstr(request->default_name, &oom);
    ctx->done = request->done;
    ctx->userdata = request->userdata;

    if (!oom && request->filter_count > 0u) {
        ctx->filters = (darwin_filter_copy *)calloc(request->filter_count, sizeof(*ctx->filters));
        if (!ctx->filters) {
            oom = true;
        } else {
            ctx->filter_count = request->filter_count;
            for (size_t i = 0; i < request->filter_count && !oom; i++) {
                ctx->filters[i].patterns = dup_opt_cstr(request->filters[i].patterns, &oom);
            }
        }
    }
    if (oom) {
        darwin_ctx_free(ctx);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    if ([NSThread isMainThread]) {
        present_panel(ctx);
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            present_panel(ctx);
        });
    }
    return WUI_TK_OK;
}
