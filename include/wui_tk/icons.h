/* UTF-8 string constants for Lucide Private Use Area icons (lucide-static 1.70.0).
 *
 * Contract: Each WUI_TK_ICON_* macro expands to a null-terminated UTF-8 string
 * literal encoding one Unicode Private Use Area code point in [0xE000, 0xF8FF]. */

#ifndef WUI_TK_ICONS_H
#define WUI_TK_ICONS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Inclusive Private Use Area code point bounds reserved for the icon font. */
#define WUI_TK_ICON_FIRST_CP 0xE000u
#define WUI_TK_ICON_LAST_CP  0xF8FFu

#define WUI_TK_ICON_ALIGN_CENTER                    "\xee\x86\x82" /* align-center, U+E182 */
#define WUI_TK_ICON_ALIGN_HORIZONTAL_JUSTIFY_CENTER "\xee\x89\xb2" /* align-horizontal-justify-center, U+E272 */
#define WUI_TK_ICON_ALIGN_HORIZONTAL_JUSTIFY_END    "\xee\x89\xb3" /* align-horizontal-justify-end, U+E273 */
#define WUI_TK_ICON_ALIGN_HORIZONTAL_JUSTIFY_START  "\xee\x89\xb4" /* align-horizontal-justify-start, U+E274 */
#define WUI_TK_ICON_ALIGN_JUSTIFY                   "\xee\x86\x84" /* align-justify, U+E184 */
#define WUI_TK_ICON_ALIGN_LEFT                      "\xee\x86\x85" /* align-left, U+E185 */
#define WUI_TK_ICON_ALIGN_RIGHT                     "\xee\x86\x83" /* align-right, U+E183 */
#define WUI_TK_ICON_ANCHOR                          "\xee\x80\xbf" /* anchor, U+E03F */
#define WUI_TK_ICON_ARROW_DOWN                      "\xee\x81\x82" /* arrow-down, U+E042 */
#define WUI_TK_ICON_ARROW_DOWN_TO_LINE              "\xee\x91\x95" /* arrow-down-to-line, U+E455 */
#define WUI_TK_ICON_ARROW_LEFT                      "\xee\x81\x88" /* arrow-left, U+E048 */
#define WUI_TK_ICON_ARROW_RIGHT                     "\xee\x81\x89" /* arrow-right, U+E049 */
#define WUI_TK_ICON_ARROW_UP                        "\xee\x81\x8a" /* arrow-up, U+E04A */
#define WUI_TK_ICON_ARROW_UP_DOWN                   "\xee\x8d\xbd" /* arrow-up-down, U+E37D */
#define WUI_TK_ICON_AUDIO_LINES                     "\xee\x95\x9a" /* audio-lines, U+E55A */
#define WUI_TK_ICON_BELL                            "\xee\x81\x99" /* bell, U+E059 */
#define WUI_TK_ICON_BETWEEN_VERTICAL_START          "\xee\x96\x94" /* between-vertical-start, U+E594 */
#define WUI_TK_ICON_BLEND                           "\xee\x96\x9c" /* blend, U+E59C */
#define WUI_TK_ICON_BOLD                            "\xee\x81\x9d" /* bold, U+E05D */
#define WUI_TK_ICON_BOOK_OPEN                       "\xee\x81\x9f" /* book-open, U+E05F */
#define WUI_TK_ICON_BRACKETS                        "\xee\x91\x83" /* brackets, U+E443 */
#define WUI_TK_ICON_CAPTIONS                        "\xee\x8e\xa4" /* captions, U+E3A4 */
#define WUI_TK_ICON_CASE_LOWER                      "\xee\x8f\x98" /* case-lower, U+E3D8 */
#define WUI_TK_ICON_CASE_SENSITIVE                  "\xee\x8f\x99" /* case-sensitive, U+E3D9 */
#define WUI_TK_ICON_CASE_UPPER                      "\xee\x8f\x9a" /* case-upper, U+E3DA */
#define WUI_TK_ICON_CHECK                           "\xee\x81\xac" /* check, U+E06C */
#define WUI_TK_ICON_CHEVRON_DOWN                    "\xee\x81\xad" /* chevron-down, U+E06D */
#define WUI_TK_ICON_CHEVRON_LEFT                    "\xee\x81\xae" /* chevron-left, U+E06E */
#define WUI_TK_ICON_CHEVRON_RIGHT                   "\xee\x81\xaf" /* chevron-right, U+E06F */
#define WUI_TK_ICON_CIRCLE                          "\xee\x81\xb6" /* circle, U+E076 */
#define WUI_TK_ICON_CIRCLE_ALERT                    "\xee\x81\xb7" /* circle-alert, U+E077 */
#define WUI_TK_ICON_CIRCLE_CHECK                    "\xee\x88\xa6" /* circle-check, U+E226 */
#define WUI_TK_ICON_CIRCLE_HELP                     "\xee\x82\x82" /* circle-help, U+E082 */
#define WUI_TK_ICON_CIRCLE_PLAY                     "\xee\x82\x80" /* circle-play, U+E080 */
#define WUI_TK_ICON_CLAPPERBOARD                    "\xee\x8a\x9b" /* clapperboard, U+E29B */
#define WUI_TK_ICON_CLOCK_4                         "\xee\x82\x87" /* clock-4, U+E087 */
#define WUI_TK_ICON_CONTRAST                        "\xee\x82\x9d" /* contrast, U+E09D */
#define WUI_TK_ICON_DIAMOND                         "\xee\x8b\x92" /* diamond, U+E2D2 */
#define WUI_TK_ICON_DIAMOND_MINUS                   "\xee\x97\xa1" /* diamond-minus, U+E5E1 */
#define WUI_TK_ICON_DIAMOND_PLUS                    "\xee\x97\xa2" /* diamond-plus, U+E5E2 */
#define WUI_TK_ICON_DOWNLOAD                        "\xee\x82\xb2" /* download, U+E0B2 */
#define WUI_TK_ICON_ELLIPSIS                        "\xee\x82\xb6" /* ellipsis, U+E0B6 */
#define WUI_TK_ICON_EXPAND                          "\xee\x88\x9a" /* expand, U+E21A */
#define WUI_TK_ICON_EXTERNAL_LINK                   "\xee\x82\xb9" /* external-link, U+E0B9 */
#define WUI_TK_ICON_EYE                             "\xee\x82\xba" /* eye, U+E0BA */
#define WUI_TK_ICON_EYE_OFF                         "\xee\x82\xbb" /* eye-off, U+E0BB */
#define WUI_TK_ICON_FILE_PLUS                       "\xee\x83\x89" /* file-plus, U+E0C9 */
#define WUI_TK_ICON_FILM                            "\xee\x83\x90" /* film, U+E0D0 */
#define WUI_TK_ICON_FOLDER                          "\xee\x83\x97" /* folder, U+E0D7 */
#define WUI_TK_ICON_FOLDER_OPEN                     "\xee\x89\x87" /* folder-open, U+E247 */
#define WUI_TK_ICON_FOLDER_PLUS                     "\xee\x83\x99" /* folder-plus, U+E0D9 */
#define WUI_TK_ICON_GPU                             "\xee\x99\xaa" /* gpu, U+E66A */
#define WUI_TK_ICON_GRADUATION_CAP                  "\xee\x88\xb4" /* graduation-cap, U+E234 */
#define WUI_TK_ICON_GRID_3X3                        "\xee\x83\xa9" /* grid-3-x-3, U+E0E9 */
#define WUI_TK_ICON_GRIP_VERTICAL                   "\xee\x83\xab" /* grip-vertical, U+E0EB */
#define WUI_TK_ICON_HAND                            "\xee\x87\x97" /* hand, U+E1D7 */
#define WUI_TK_ICON_HISTORY                         "\xee\x87\xb5" /* history, U+E1F5 */
#define WUI_TK_ICON_HOME                            "\xee\x83\xb5" /* home, U+E0F5 */
#define WUI_TK_ICON_IMAGE                           "\xee\x83\xb6" /* image, U+E0F6 */
#define WUI_TK_ICON_IMAGES                          "\xee\x97\x84" /* images, U+E5C4 */
#define WUI_TK_ICON_INFO                            "\xee\x83\xb9" /* info, U+E0F9 */
#define WUI_TK_ICON_ITALIC                          "\xee\x83\xbb" /* italic, U+E0FB */
#define WUI_TK_ICON_KEYBOARD                        "\xee\x8a\x84" /* keyboard, U+E284 */
#define WUI_TK_ICON_LAYERS_2                        "\xee\x94\xaa" /* layers-2, U+E52A */
#define WUI_TK_ICON_LAYOUT_GRID                     "\xee\x83\xbf" /* layout-grid, U+E0FF */
#define WUI_TK_ICON_LAYOUT_LIST                     "\xee\x87\x99" /* layout-list, U+E1D9 */
#define WUI_TK_ICON_LAYOUT_TEMPLATE                 "\xee\x88\x87" /* layout-template, U+E207 */
#define WUI_TK_ICON_LINK                            "\xee\x84\x82" /* link, U+E102 */
#define WUI_TK_ICON_LOADER_CIRCLE                   "\xee\x84\x8a" /* loader-circle, U+E10A */
#define WUI_TK_ICON_LOCK                            "\xee\x84\x8b" /* lock, U+E10B */
#define WUI_TK_ICON_LOCK_OPEN                       "\xee\x84\x8c" /* lock-open, U+E10C */
#define WUI_TK_ICON_MAGNET                          "\xee\x8a\xb5" /* magnet, U+E2B5 */
#define WUI_TK_ICON_MAP_PIN                         "\xee\x84\x91" /* map-pin, U+E111 */
#define WUI_TK_ICON_MAXIMIZE                        "\xee\x84\x92" /* maximize, U+E112 */
#define WUI_TK_ICON_MAXIMIZE_2                      "\xee\x84\x93" /* maximize-2, U+E113 */
#define WUI_TK_ICON_MIC                             "\xee\x84\x98" /* mic, U+E118 */
#define WUI_TK_ICON_MINUS                           "\xee\x84\x9c" /* minus, U+E11C */
#define WUI_TK_ICON_MONITOR_PLAY                    "\xee\x92\x85" /* monitor-play, U+E485 */
#define WUI_TK_ICON_MOON                            "\xee\x84\x9e" /* moon, U+E11E */
#define WUI_TK_ICON_MOON_STAR                       "\xee\x90\x90" /* moon-star, U+E410 */
#define WUI_TK_ICON_MOUSE_POINTER_2                 "\xee\x87\x83" /* mouse-pointer-2, U+E1C3 */
#define WUI_TK_ICON_PALETTE                         "\xee\x87\x9d" /* palette, U+E1DD */
#define WUI_TK_ICON_PANEL_BOTTOM                    "\xee\x90\xac" /* panel-bottom, U+E42C */
#define WUI_TK_ICON_PANEL_TOP                       "\xee\x90\xb5" /* panel-top, U+E435 */
#define WUI_TK_ICON_PAUSE                           "\xee\x84\xae" /* pause, U+E12E */
#define WUI_TK_ICON_PEN_TOOL                        "\xee\x84\xb1" /* pen-tool, U+E131 */
#define WUI_TK_ICON_PENCIL                          "\xee\x87\xb9" /* pencil, U+E1F9 */
#define WUI_TK_ICON_PIN                             "\xee\x89\x99" /* pin, U+E259 */
#define WUI_TK_ICON_PIN_OFF                         "\xee\x8a\xb6" /* pin-off, U+E2B6 */
#define WUI_TK_ICON_PLAY                            "\xee\x84\xbc" /* play, U+E13C */
#define WUI_TK_ICON_PLUS                            "\xee\x84\xbd" /* plus, U+E13D */
#define WUI_TK_ICON_REDO_2                          "\xee\x8a\xa0" /* redo-2, U+E2A0 */
#define WUI_TK_ICON_REFRESH_CW                      "\xee\x85\x85" /* refresh-cw, U+E145 */
#define WUI_TK_ICON_REPEAT                          "\xee\x85\x86" /* repeat, U+E146 */
#define WUI_TK_ICON_ROTATE_CCW                      "\xee\x85\x88" /* rotate-ccw, U+E148 */
#define WUI_TK_ICON_SCISSORS                        "\xee\x85\x8e" /* scissors, U+E14E */
#define WUI_TK_ICON_SEARCH                          "\xee\x85\x91" /* search, U+E151 */
#define WUI_TK_ICON_SETTINGS                        "\xee\x85\x94" /* settings, U+E154 */
#define WUI_TK_ICON_SHRINK                          "\xee\x88\xa0" /* shrink, U+E220 */
#define WUI_TK_ICON_SKIP_BACK                       "\xee\x85\x9f" /* skip-back, U+E15F */
#define WUI_TK_ICON_SKIP_FORWARD                    "\xee\x85\xa0" /* skip-forward, U+E160 */
#define WUI_TK_ICON_SLIDERS_HORIZONTAL              "\xee\x8a\x9a" /* sliders-horizontal, U+E29A */
#define WUI_TK_ICON_SLIDERS_VERTICAL                "\xee\x85\xa2" /* sliders-vertical, U+E162 */
#define WUI_TK_ICON_SPARKLES                        "\xee\x90\x92" /* sparkles, U+E412 */
#define WUI_TK_ICON_SQUARE                          "\xee\x85\xa7" /* square, U+E167 */
#define WUI_TK_ICON_STAR                            "\xee\x85\xb6" /* star, U+E176 */
#define WUI_TK_ICON_STEP_BACK                       "\xee\x8f\xa9" /* step-back, U+E3E9 */
#define WUI_TK_ICON_STEP_FORWARD                    "\xee\x8f\xaa" /* step-forward, U+E3EA */
#define WUI_TK_ICON_TIMER                           "\xee\x87\xa0" /* timer, U+E1E0 */
#define WUI_TK_ICON_TRASH_2                         "\xee\x86\x8e" /* trash-2, U+E18E */
#define WUI_TK_ICON_TRIANGLE_ALERT                  "\xee\x86\x93" /* triangle-alert, U+E193 */
#define WUI_TK_ICON_TYPE                            "\xee\x86\x98" /* type, U+E198 */
#define WUI_TK_ICON_UNDO_2                          "\xee\x8a\xa1" /* undo-2, U+E2A1 */
#define WUI_TK_ICON_UNLINK                          "\xee\x86\x9c" /* unlink, U+E19C */
#define WUI_TK_ICON_UPLOAD                          "\xee\x86\x9e" /* upload, U+E19E */
#define WUI_TK_ICON_VIDEO                           "\xee\x86\xa5" /* video, U+E1A5 */
#define WUI_TK_ICON_VOLUME_2                        "\xee\x86\xab" /* volume-2, U+E1AB */
#define WUI_TK_ICON_VOLUME_X                        "\xee\x86\xac" /* volume-x, U+E1AC */
#define WUI_TK_ICON_WAND                            "\xee\x89\x86" /* wand, U+E246 */
#define WUI_TK_ICON_WRENCH                          "\xee\x86\xb1" /* wrench, U+E1B1 */
#define WUI_TK_ICON_X                               "\xee\x86\xb2" /* x, U+E1B2 */
#define WUI_TK_ICON_ZAP                             "\xee\x86\xb4" /* zap, U+E1B4 */
#define WUI_TK_ICON_ZAP_OFF                         "\xee\x86\xb5" /* zap-off, U+E1B5 */
#define WUI_TK_ICON_ZOOM_IN                         "\xee\x86\xb6" /* zoom-in, U+E1B6 */
#define WUI_TK_ICON_ZOOM_OUT                        "\xee\x86\xb7" /* zoom-out, U+E1B7 */

/* Returns true when cp lies within the icon Private Use Area range [0xE000, 0xF8FF]. */
static inline bool wui_tk_icon_is_pua(uint32_t cp) {
    return cp >= WUI_TK_ICON_FIRST_CP && cp <= WUI_TK_ICON_LAST_CP;
}

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_ICONS_H */
