/* Unicode 17.0.0 UAX#29 grapheme cluster and word segmentation implementation. */

#include "wui_tk/unicode.h"

static const wui_tk_uax29_prop g_wui_tk_uax29_props[38] = {
    { WUI_TK_GCB_CONTROL, WUI_TK_WB_OTHER, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_LF, WUI_TK_WB_LF, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_CONTROL, WUI_TK_WB_NEWLINE, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_CR, WUI_TK_WB_CR, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_WSEGSPACE, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_OTHER, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_DOUBLE_QUOTE, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_SINGLE_QUOTE, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_MIDNUM, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_MIDNUMLET, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_NUMERIC, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_MIDLETTER, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_ALETTER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_EXTENDNUMLET, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_OTHER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_EXT_PICT },
    { WUI_TK_GCB_CONTROL, WUI_TK_WB_FORMAT, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_EXTEND, WUI_TK_WB_EXTEND, WUI_TK_INCB_EXTEND, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_HEBREW_LETTER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_PREPEND, WUI_TK_WB_NUMERIC, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_PREPEND, WUI_TK_WB_ALETTER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_SPACING_MARK, WUI_TK_WB_EXTEND, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_ALETTER, WUI_TK_INCB_CONSONANT, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_EXTEND, WUI_TK_WB_EXTEND, WUI_TK_INCB_LINKER, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_OTHER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_SPACING_MARK, WUI_TK_WB_OTHER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_OTHER, WUI_TK_INCB_CONSONANT, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_EXTEND, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_L, WUI_TK_WB_ALETTER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_V, WUI_TK_WB_ALETTER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_T, WUI_TK_WB_ALETTER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_EXTEND, WUI_TK_WB_EXTEND, WUI_TK_INCB_NONE, 0 },
    { WUI_TK_GCB_ZWJ, WUI_TK_WB_ZWJ, WUI_TK_INCB_EXTEND, 0 },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_ALETTER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_EXT_PICT | WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_OTHER, WUI_TK_WB_KATAKANA, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_LV, WUI_TK_WB_ALETTER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_LVT, WUI_TK_WB_ALETTER, WUI_TK_INCB_NONE, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_EXTEND, WUI_TK_WB_EXTEND, WUI_TK_INCB_EXTEND, WUI_TK_UAX29_PROP_IS_WORD },
    { WUI_TK_GCB_RI, WUI_TK_WB_RI, WUI_TK_INCB_NONE, 0 },
};

static const uint8_t g_wui_tk_uax29_stage0[2176] = {
     0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15,
    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 27, 26, 26, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26,
    28, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 33, 34, 35,
    36, 37, 38, 39, 33, 34, 35, 36, 37, 38, 39, 40, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 42, 43, 44, 45,
    46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61,
    28, 62, 63, 41, 41, 41, 41, 64, 28, 28, 65, 28, 28, 28, 28, 28,
    28, 66, 28, 67, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    68, 41, 41, 41, 28, 69, 70, 71, 26, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 72, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 73, 74, 75, 41, 41, 41, 41, 76, 41,
    41, 41, 41, 41, 41, 41, 77, 78, 79, 80, 81, 82, 41, 83, 41, 84,
    85, 86, 87, 88, 89, 41, 41, 90, 91, 92, 93, 94, 95, 96, 97, 98,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 99, 26, 26, 26, 26, 26, 26, 26, 26, 100, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 26, 101, 26, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 102, 26, 103, 41, 41, 41, 41, 26, 104, 41, 41,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 105, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 106, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    107, 108, 108, 108, 108, 108, 108, 108, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
    41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
};

static const uint16_t g_wui_tk_uax29_stage1[3488] = {
    0x000u, 0x001u, 0x002u, 0x003u, 0x004u, 0x005u, 0x004u, 0x006u, 0x007u, 0x001u, 0x008u, 0x009u,
    0x00Au, 0x00Bu, 0x00Au, 0x00Bu, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Cu, 0x00Au, 0x00Au,
    0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Eu, 0x00Fu, 0x00Au, 0x010u, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x011u, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x012u, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x004u,
    0x00Au, 0x013u, 0x00Au, 0x00Au, 0x014u, 0x015u, 0x00Du, 0x016u, 0x017u, 0x018u, 0x019u, 0x01Au,
    0x01Bu, 0x01Cu, 0x00Au, 0x00Au, 0x01Du, 0x00Du, 0x01Eu, 0x01Fu, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x020u, 0x021u, 0x022u, 0x023u, 0x024u, 0x00Au, 0x00Du, 0x025u, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x026u, 0x027u, 0x028u, 0x00Au, 0x01Du, 0x029u, 0x00Au, 0x02Au, 0x02Bu, 0x02Cu,
    0x00Au, 0x02Du, 0x02Eu, 0x00Au, 0x02Fu, 0x030u, 0x00Au, 0x00Au, 0x031u, 0x00Du, 0x032u, 0x00Du,
    0x033u, 0x034u, 0x035u, 0x036u, 0x037u, 0x038u, 0x039u, 0x03Au, 0x03Bu, 0x03Cu, 0x03Du, 0x03Eu,
    0x03Fu, 0x040u, 0x039u, 0x041u, 0x042u, 0x043u, 0x044u, 0x045u, 0x046u, 0x047u, 0x048u, 0x049u,
    0x04Au, 0x04Bu, 0x03Du, 0x04Cu, 0x04Du, 0x04Eu, 0x039u, 0x04Fu, 0x050u, 0x03Cu, 0x03Du, 0x051u,
    0x052u, 0x053u, 0x039u, 0x054u, 0x055u, 0x056u, 0x057u, 0x058u, 0x059u, 0x05Au, 0x048u, 0x02Cu,
    0x05Bu, 0x05Cu, 0x03Du, 0x05Du, 0x05Eu, 0x05Fu, 0x039u, 0x02Cu, 0x060u, 0x061u, 0x044u, 0x062u,
    0x063u, 0x064u, 0x039u, 0x065u, 0x066u, 0x05Cu, 0x035u, 0x067u, 0x068u, 0x069u, 0x039u, 0x06Au,
    0x06Bu, 0x06Cu, 0x00Au, 0x06Du, 0x06Eu, 0x06Fu, 0x048u, 0x070u, 0x071u, 0x072u, 0x072u, 0x073u,
    0x074u, 0x075u, 0x02Cu, 0x02Cu, 0x076u, 0x072u, 0x077u, 0x078u, 0x079u, 0x07Au, 0x02Cu, 0x02Cu,
    0x04Eu, 0x07Bu, 0x075u, 0x07Cu, 0x02Fu, 0x00Au, 0x07Du, 0x07Eu, 0x07Fu, 0x080u, 0x00Du, 0x081u,
    0x082u, 0x02Cu, 0x02Cu, 0x02Cu, 0x083u, 0x083u, 0x084u, 0x085u, 0x075u, 0x086u, 0x087u, 0x088u,
    0x089u, 0x08Au, 0x00Au, 0x00Au, 0x08Bu, 0x00Au, 0x00Au, 0x08Cu, 0x08Du, 0x08Du, 0x08Du, 0x08Du,
    0x08Du, 0x08Du, 0x08Eu, 0x08Eu, 0x08Eu, 0x08Eu, 0x08Fu, 0x090u, 0x090u, 0x090u, 0x090u, 0x090u,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x091u, 0x092u, 0x00Au, 0x00Au, 0x091u, 0x00Au, 0x00Au, 0x093u,
    0x094u, 0x00Bu, 0x00Au, 0x00Au, 0x00Au, 0x094u, 0x00Au, 0x00Au, 0x00Au, 0x095u, 0x02Cu, 0x02Cu,
    0x00Au, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x096u, 0x004u, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x097u, 0x00Au,
    0x098u, 0x02Eu, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x099u, 0x09Au, 0x00Au, 0x09Bu, 0x00Au, 0x09Cu,
    0x00Au, 0x09Du, 0x09Eu, 0x09Fu, 0x083u, 0x083u, 0x083u, 0x0A0u, 0x0A1u, 0x0A2u, 0x075u, 0x02Cu,
    0x0A3u, 0x075u, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x09Au, 0x0A4u, 0x00Au, 0x0A5u, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x0A6u, 0x00Au, 0x0A7u, 0x0A8u, 0x0A9u, 0x048u, 0x072u, 0x0AAu, 0x0ABu,
    0x072u, 0x072u, 0x0ACu, 0x072u, 0x0ADu, 0x0AEu, 0x02Cu, 0x02Cu, 0x00Au, 0x0AFu, 0x083u, 0x083u,
    0x083u, 0x0B0u, 0x0B1u, 0x0B2u, 0x075u, 0x075u, 0x0B3u, 0x00Du, 0x00Du, 0x0B4u, 0x0B5u, 0x02Cu,
    0x0B6u, 0x0B7u, 0x035u, 0x0B8u, 0x0B9u, 0x075u, 0x0BAu, 0x0BBu, 0x0BCu, 0x035u, 0x0BDu, 0x0BEu,
    0x00Au, 0x00Au, 0x0BFu, 0x0BBu, 0x00Au, 0x00Au, 0x0C0u, 0x0C1u, 0x0C2u, 0x028u, 0x00Au, 0x0C3u,
    0x02Eu, 0x00Au, 0x00Au, 0x0C4u, 0x02Cu, 0x0C5u, 0x0C6u, 0x0C7u, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Du, 0x00Du, 0x00Du, 0x00Du,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x096u, 0x00Au, 0x00Au, 0x096u, 0x0C8u, 0x00Au, 0x0C3u,
    0x00Au, 0x00Au, 0x00Au, 0x0C9u, 0x0CAu, 0x0CBu, 0x07Du, 0x0CAu, 0x0CCu, 0x0CDu, 0x0CEu, 0x0CFu,
    0x0D0u, 0x0D1u, 0x0D2u, 0x0D3u, 0x02Cu, 0x07Du, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Du, 0x00Du, 0x0D4u,
    0x0D5u, 0x0D6u, 0x0D7u, 0x0D8u, 0x0D9u, 0x02Cu, 0x00Au, 0x00Au, 0x09Au, 0x0DAu, 0x0DBu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x0DCu, 0x0DDu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x0DEu, 0x02Cu, 0x0DFu, 0x0E0u,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x0E1u,
    0x0E2u, 0x00Au, 0x0E3u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x0DCu, 0x0E4u, 0x0E5u, 0x02Cu, 0x02Cu, 0x0E6u, 0x0E7u, 0x0E8u, 0x0E9u, 0x0EAu,
    0x0EBu, 0x0ECu, 0x0EDu, 0x0EEu, 0x02Cu, 0x0EFu, 0x0F0u, 0x0F1u, 0x0F2u, 0x0F3u, 0x0DBu, 0x0F4u,
    0x0F5u, 0x0F6u, 0x0F7u, 0x0F8u, 0x0F9u, 0x0FAu, 0x0F8u, 0x02Cu, 0x02Cu, 0x0FBu, 0x0FCu, 0x0FDu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x0FEu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x0FBu, 0x0FFu, 0x02Cu, 0x02Cu, 0x02Cu, 0x100u, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x101u, 0x102u,
    0x00Au, 0x00Au, 0x08Bu, 0x00Au, 0x00Au, 0x00Au, 0x103u, 0x104u, 0x00Au, 0x105u, 0x106u, 0x106u,
    0x106u, 0x106u, 0x00Du, 0x00Du, 0x02Cu, 0x02Cu, 0x107u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x108u, 0x02Cu, 0x109u, 0x10Au, 0x071u, 0x072u, 0x072u, 0x072u, 0x072u, 0x10Bu, 0x10Cu, 0x10Cu,
    0x10Cu, 0x10Cu, 0x10Cu, 0x10Du, 0x10Eu, 0x00Au, 0x00Au, 0x004u, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x0A7u, 0x02Cu, 0x00Au, 0x00Au, 0x02Cu, 0x02Cu, 0x02Cu, 0x10Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x10Fu, 0x02Cu, 0x02Cu, 0x02Cu, 0x10Cu, 0x10Cu, 0x110u,
    0x10Cu, 0x10Cu, 0x10Cu, 0x10Cu, 0x10Cu, 0x111u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x07Du, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x0C3u, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x07Du, 0x00Au, 0x112u, 0x02Cu, 0x00Au, 0x00Au, 0x113u, 0x114u, 0x00Au, 0x115u, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x116u, 0x117u, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x07Du, 0x02Cu, 0x004u, 0x118u, 0x00Au, 0x119u, 0x02Cu,
    0x00Au, 0x00Au, 0x00Au, 0x11Au, 0x11Bu, 0x00Au, 0x00Au, 0x11Cu, 0x11Du, 0x075u, 0x00Du, 0x11Eu,
    0x028u, 0x00Au, 0x11Fu, 0x00Au, 0x120u, 0x121u, 0x08Du, 0x122u, 0x123u, 0x035u, 0x035u, 0x124u,
    0x125u, 0x075u, 0x126u, 0x127u, 0x00Au, 0x00Au, 0x128u, 0x129u, 0x12Au, 0x075u, 0x083u, 0x12Bu,
    0x072u, 0x072u, 0x072u, 0x12Cu, 0x12Du, 0x12Eu, 0x12Fu, 0x130u, 0x131u, 0x132u, 0x106u, 0x00Au,
    0x00Au, 0x00Au, 0x0E3u, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x035u, 0x133u, 0x134u, 0x075u,
    0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u,
    0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u,
    0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u,
    0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u,
    0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u,
    0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u,
    0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u,
    0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u,
    0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u,
    0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u,
    0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u,
    0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u,
    0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u,
    0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u,
    0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u,
    0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u,
    0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u,
    0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u,
    0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u,
    0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u,
    0x137u, 0x138u, 0x137u, 0x139u, 0x137u, 0x135u, 0x136u, 0x137u, 0x138u, 0x137u, 0x13Au, 0x08Eu,
    0x13Bu, 0x090u, 0x090u, 0x13Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x0AAu, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x0ADu, 0x02Cu, 0x02Cu,
    0x105u, 0x13Du, 0x13Eu, 0x13Fu, 0x140u, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x141u,
    0x02Cu, 0x142u, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x0C3u,
    0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x143u, 0x00Au, 0x00Au, 0x144u, 0x02Cu, 0x02Cu, 0x145u,
    0x00Du, 0x146u, 0x00Du, 0x147u, 0x148u, 0x149u, 0x02Cu, 0x14Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x14Bu, 0x14Cu, 0x003u, 0x004u, 0x005u, 0x004u, 0x02Eu, 0x14Du, 0x10Cu,
    0x10Cu, 0x14Eu, 0x00Au, 0x0A7u, 0x14Fu, 0x150u, 0x02Cu, 0x151u, 0x152u, 0x00Au, 0x00Bu, 0x153u,
    0x0C3u, 0x0C3u, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x02Eu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x154u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x155u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x00Au, 0x07Du, 0x00Au, 0x00Au, 0x00Au, 0x04Eu, 0x0D4u, 0x02Cu, 0x00Au, 0x00Au, 0x156u, 0x00Au,
    0x02Eu, 0x00Au, 0x00Au, 0x157u, 0x00Au, 0x0C3u, 0x00Au, 0x00Au, 0x158u, 0x159u, 0x02Cu, 0x02Cu,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x0C3u, 0x075u, 0x00Au,
    0x00Au, 0x158u, 0x00Au, 0x145u, 0x00Au, 0x00Au, 0x144u, 0x00Au, 0x00Au, 0x00Au, 0x11Au, 0x08Cu,
    0x08Cu, 0x15Au, 0x010u, 0x15Bu, 0x00Au, 0x00Au, 0x00Au, 0x11Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x105u, 0x00Au, 0x0A6u, 0x144u, 0x02Cu, 0x011u, 0x00Au, 0x00Au, 0x15Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x15Du, 0x00Au, 0x00Au, 0x15Eu, 0x00Au, 0x0A6u, 0x00Au, 0x105u,
    0x00Au, 0x0A7u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x15Fu, 0x00Au, 0x0A6u, 0x00Au, 0x0E3u,
    0x00Au, 0x0E3u, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x160u, 0x161u, 0x035u, 0x162u, 0x02Cu, 0x02Cu, 0x00Au, 0x07Du, 0x00Au, 0x07Du, 0x02Cu, 0x02Cu,
    0x02Fu, 0x00Au, 0x163u, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x0A6u, 0x00Au, 0x0A6u, 0x00Au, 0x164u,
    0x00Au, 0x141u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x09Au, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x164u, 0x00Au, 0x00Au, 0x00Au, 0x164u,
    0x00Au, 0x00Au, 0x165u, 0x075u, 0x028u, 0x00Au, 0x166u, 0x00Au, 0x0A6u, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x00Au, 0x00Au, 0x167u, 0x141u, 0x168u, 0x02Cu, 0x02Cu, 0x169u, 0x00Au, 0x07Du, 0x16Au, 0x00Au,
    0x026u, 0x0D4u, 0x02Cu, 0x00Au, 0x16Bu, 0x02Cu, 0x02Cu, 0x00Au, 0x154u, 0x02Cu, 0x00Au, 0x105u,
    0x16Cu, 0x00Au, 0x00Au, 0x16Du, 0x16Eu, 0x02Cu, 0x048u, 0x16Fu, 0x170u, 0x00Au, 0x00Au, 0x171u,
    0x172u, 0x00Au, 0x09Au, 0x075u, 0x173u, 0x035u, 0x174u, 0x175u, 0x176u, 0x00Au, 0x00Au, 0x177u,
    0x170u, 0x00Au, 0x00Au, 0x178u, 0x179u, 0x17Au, 0x02Cu, 0x02Cu, 0x00Au, 0x010u, 0x17Bu, 0x17Cu,
    0x17Du, 0x02Cu, 0x02Cu, 0x02Cu, 0x17Eu, 0x17Fu, 0x09Au, 0x00Au, 0x00Au, 0x113u, 0x180u, 0x075u,
    0x181u, 0x043u, 0x044u, 0x182u, 0x183u, 0x184u, 0x185u, 0x186u, 0x187u, 0x035u, 0x035u, 0x188u,
    0x189u, 0x18Au, 0x18Bu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x18Cu, 0x18Du, 0x18Eu, 0x141u, 0x02Cu,
    0x00Au, 0x00Au, 0x00Au, 0x18Fu, 0x190u, 0x075u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x113u, 0x191u, 0x0D4u, 0x192u, 0x02Cu, 0x02Cu,
    0x00Au, 0x00Au, 0x00Au, 0x193u, 0x194u, 0x075u, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x195u, 0x196u,
    0x075u, 0x197u, 0x198u, 0x02Cu, 0x072u, 0x199u, 0x19Au, 0x075u, 0x19Bu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x17Bu, 0x19Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x075u, 0x107u,
    0x19Du, 0x19Eu, 0x035u, 0x19Fu, 0x1A0u, 0x075u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x1A1u, 0x00Au,
    0x00Au, 0x1A2u, 0x1A3u, 0x02Cu, 0x1A4u, 0x035u, 0x035u, 0x1A5u, 0x1A6u, 0x1A7u, 0x035u, 0x035u,
    0x1A8u, 0x1A9u, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x09Au, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x1AAu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x04Eu, 0x075u,
    0x044u, 0x00Au, 0x1ABu, 0x1ACu, 0x04Eu, 0x075u, 0x02Cu, 0x143u, 0x00Au, 0x1ADu, 0x1AEu, 0x1AFu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x1B0u, 0x00Au, 0x00Au, 0x1B1u, 0x1B2u, 0x075u, 0x1B3u, 0x00Au,
    0x1B4u, 0x1B5u, 0x075u, 0x00Au, 0x00Au, 0x145u, 0x075u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x1B6u,
    0x1B7u, 0x1B8u, 0x035u, 0x1B9u, 0x1BAu, 0x1BBu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x04Eu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x0E3u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x0A7u, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x11Au, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x04Eu, 0x00Au, 0x00Au, 0x00Au, 0x1BCu, 0x1BDu, 0x1BEu, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x02Eu, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x105u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x115u, 0x1BFu, 0x075u,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x00Au, 0x00Au, 0x00Au, 0x09Au, 0x00Au, 0x0A7u, 0x075u, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x0A7u,
    0x075u, 0x00Au, 0x0C3u, 0x186u, 0x00Au, 0x00Au, 0x00Au, 0x16Eu, 0x11Au, 0x075u, 0x142u, 0x1C0u,
    0x00Au, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x1C1u, 0x075u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x02Cu, 0x02Cu, 0x00Au, 0x1C2u, 0x00Au, 0x11Au, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x1C3u, 0x1C4u, 0x1C5u, 0x1C5u, 0x1C6u, 0x1C7u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x1C8u, 0x1C9u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x1CAu, 0x02Cu, 0x1CBu, 0x072u, 0x1CCu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x1CDu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x1CEu, 0x1CFu, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x1D0u, 0x1D1u,
    0x02Cu, 0x1D2u, 0x1D3u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x0ACu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x02Eu, 0x07Du, 0x09Au, 0x1D4u, 0x1D5u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x075u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Du, 0x00Du, 0x0B4u, 0x00Du, 0x16Eu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x1D6u, 0x1D7u, 0x1D8u, 0x02Cu, 0x1D9u, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x1DAu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x14Au, 0x00Au, 0x00Au, 0x00Au, 0x09Eu, 0x1DBu, 0x1DCu,
    0x1DDu, 0x00Au, 0x00Au, 0x00Au, 0x1DEu, 0x1DFu, 0x00Au, 0x1E0u, 0x1E1u, 0x061u, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x1E2u, 0x00Au, 0x061u, 0x08Cu, 0x00Au, 0x08Cu,
    0x00Au, 0x14Au, 0x00Au, 0x14Au, 0x0A7u, 0x00Au, 0x0A7u, 0x00Au, 0x044u, 0x00Au, 0x044u, 0x00Au,
    0x1E3u, 0x197u, 0x197u, 0x197u, 0x00Du, 0x00Du, 0x00Du, 0x1E4u, 0x00Du, 0x00Du, 0x081u, 0x1E5u,
    0x1E6u, 0x0BAu, 0x015u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x0A7u, 0x1E7u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x1E8u, 0x1E9u, 0x1EAu, 0x00Au,
    0x00Au, 0x00Au, 0x0C3u, 0x02Cu, 0x104u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x00Au, 0x00Au, 0x07Du, 0x1EBu, 0x1ECu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x00Au, 0x1EDu, 0x02Cu, 0x00Au, 0x00Au, 0x1EEu, 0x075u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x00Au, 0x1EEu, 0x075u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x115u, 0x1EFu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x0A7u, 0x1F0u, 0x1F1u,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x1F2u, 0x0A7u, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x00Au, 0x00Au, 0x00Au, 0x00Au, 0x154u, 0x16Eu, 0x02Cu, 0x02Cu, 0x00Au, 0x00Au, 0x00Au, 0x00Au,
    0x1F3u, 0x075u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x1DDu, 0x00Au, 0x1F4u, 0x1F5u, 0x1F6u, 0x1F7u, 0x1F8u, 0x1F9u, 0x1FAu, 0x145u, 0x1FBu, 0x145u,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x1FCu, 0x02Cu, 0x1FDu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x1FEu, 0x0DEu, 0x0E5u, 0x0FDu, 0x0E5u, 0x02Cu, 0x1FFu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x00Au, 0x0E3u, 0x00Au, 0x0E3u, 0x200u, 0x201u, 0x202u, 0x203u, 0x204u,
    0x204u, 0x204u, 0x205u, 0x206u, 0x207u, 0x208u, 0x0DEu, 0x209u, 0x0DFu, 0x204u, 0x1FFu, 0x204u,
    0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x20Au, 0x204u,
    0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x20Bu, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x20Cu,
    0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u,
    0x204u, 0x204u, 0x204u, 0x20Du, 0x204u, 0x204u, 0x204u, 0x20Eu, 0x20Fu, 0x204u, 0x210u, 0x211u,
    0x212u, 0x213u, 0x214u, 0x215u, 0x216u, 0x217u, 0x218u, 0x219u, 0x204u, 0x204u, 0x204u, 0x204u,
    0x204u, 0x02Cu, 0x02Cu, 0x02Cu, 0x204u, 0x204u, 0x204u, 0x204u, 0x21Au, 0x21Bu, 0x21Cu, 0x21Du,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x21Eu, 0x204u, 0x204u, 0x1FDu, 0x02Cu, 0x02Cu, 0x02Cu, 0x21Fu, 0x21Eu, 0x02Cu, 0x02Cu,
    0x21Fu, 0x02Cu, 0x203u, 0x1FDu, 0x220u, 0x0DFu, 0x204u, 0x204u, 0x1FDu, 0x204u, 0x204u, 0x221u,
    0x222u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x21Fu, 0x203u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u,
    0x204u, 0x204u, 0x204u, 0x204u, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x075u, 0x204u, 0x204u, 0x204u, 0x204u,
    0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u,
    0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u,
    0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u,
    0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u,
    0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x204u, 0x20Eu,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x02Cu, 0x02Cu, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x0AAu, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x0AAu, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x223u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x0AAu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x072u, 0x0AAu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x224u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u, 0x072u,
    0x072u, 0x072u, 0x072u, 0x0ADu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu,
    0x02Cu, 0x02Cu, 0x02Cu, 0x02Cu, 0x225u, 0x001u, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du,
    0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x00Du, 0x00Du, 0x00Du, 0x00Du,
    0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x00Du, 0x001u,
    0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u,
    0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u,
    0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u, 0x001u,
};

static const uint8_t g_wui_tk_uax29_stage2[8800] = {
     0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  1,  2,  2,  3,  0,  0,
     0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
     4,  5,  6,  5,  5,  5,  5,  7,  5,  5,  5,  5,  8,  5,  9,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 11,  8,  5,  5,  5,  5,
     5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5, 13,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  0,
     0,  0,  0,  0,  0,  2,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
     5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 12,  5,  5, 15, 14,  5,
     5,  5,  5,  5,  5, 12,  5, 11, 12,  5, 12,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5, 12, 12,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    12, 12, 12, 12, 12,  5, 12, 12,  5,  5, 12, 12, 12, 12,  8, 12,
     5,  5,  5,  5,  5,  5, 12, 11, 12, 12, 12,  5, 12,  5, 12, 12,
    12, 12,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12,  5, 16, 16, 16, 16, 16, 16, 16, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12,  5,  5, 12, 12, 12, 12,  5, 12, 11,
    12, 12, 12, 12, 12, 12, 12, 12, 12,  8, 12,  5,  5,  5,  5,  5,
     5, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  5, 16,
     5, 16, 16,  5, 16, 16,  5, 16,  5,  5,  5,  5,  5,  5,  5,  5,
    17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17,
    17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17,  5,  5,  5,  5, 17,
    17, 17, 17, 12, 11,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    18, 18, 18, 18, 18, 18,  5,  5,  5,  5,  5,  5,  8,  8,  5,  5,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  5, 15,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 16, 16, 16, 16, 16,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10,  5, 10,  8,  5, 12, 12,
    16, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12,  5, 12, 16, 16, 16, 16, 16, 16, 16, 18,  5, 16,
    16, 16, 16, 16, 16, 12, 12, 16, 16,  5, 16, 16, 16, 16, 12, 12,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 12, 12, 12,  5,  5, 12,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 19,
    12, 16, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  5,  5, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 12, 12, 12, 12, 12, 12,
    16, 16, 16, 16, 12, 12,  5,  5,  8,  5, 12,  5,  5, 16,  5,  5,
    12, 12, 12, 12, 12, 12, 16, 16, 16, 16, 12, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 12, 16, 16, 16, 12, 16, 16, 16, 16, 16,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 16, 16, 16,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12,
    18, 18,  5,  5,  5,  5,  5, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 16, 16, 16, 16, 16, 16,
    16, 16, 18, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 20, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
    21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
    21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 16, 20, 16, 12, 20, 20,
    20, 16, 16, 16, 16, 16, 16, 16, 16, 20, 20, 20, 20, 22, 20, 20,
    12, 16, 16, 16, 16, 16, 16, 16, 21, 21, 21, 21, 21, 21, 21, 21,
    12, 12, 16, 16,  5,  5, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,
     5, 12, 12, 12, 12, 12, 12, 12, 21, 21, 21, 21, 21, 21, 21, 21,
    12, 16, 20, 20,  5, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5, 12,
    12,  5,  5, 12, 12, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
    21, 21, 21, 21, 21, 21, 21, 21, 21,  5, 21, 21, 21, 21, 21, 21,
    21,  5, 21,  5,  5,  5, 21, 21, 21, 21,  5,  5, 16, 12, 16, 20,
    20, 16, 16, 16, 16,  5,  5, 20, 20,  5,  5, 20, 20, 22, 12,  5,
     5,  5,  5,  5,  5,  5,  5, 16,  5,  5,  5,  5, 21, 21,  5, 21,
    21, 21,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 12,  5, 16,  5,
     5, 16, 16, 20,  5, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5, 12,
    12,  5,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12, 12, 12,
    12,  5, 12, 12,  5, 12, 12,  5, 12, 12,  5,  5, 16,  5, 20, 20,
    20, 16, 16,  5,  5,  5,  5, 16, 16,  5,  5, 16, 16, 16,  5,  5,
     5, 16,  5,  5,  5,  5,  5,  5,  5, 12, 12, 12, 12,  5, 12,  5,
     5,  5,  5,  5,  5,  5, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,
    16, 16, 12, 12, 12, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5, 16, 16, 20,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12,
    12, 12,  5, 12, 12, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
    21,  5, 21, 21,  5, 21, 21, 21, 21, 21,  5,  5, 16, 12, 20, 20,
    20, 16, 16, 16, 16, 16,  5, 16, 16, 20,  5, 20, 20, 22,  5,  5,
    12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5, 21, 16, 16, 16, 16, 16, 16,
     5, 16, 20, 20,  5, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5, 12,
    21,  5, 21, 21,  5, 21, 21, 21, 21, 21,  5,  5, 16, 12, 16, 16,
    20, 16, 16, 16, 16,  5,  5, 20, 20,  5,  5, 20, 20, 22,  5,  5,
     5,  5,  5,  5,  5, 16, 16, 16,  5,  5,  5,  5, 21, 21,  5, 21,
     5, 21,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5, 16, 12,  5, 12, 12, 12, 12, 12, 12,  5,  5,  5, 12, 12,
    12,  5, 12, 12, 12, 12,  5,  5,  5, 12, 12,  5, 12,  5, 12, 12,
     5,  5,  5, 12, 12,  5,  5,  5, 12, 12, 12,  5,  5,  5, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5, 16, 20,
    16, 20, 20,  5,  5,  5, 20, 20, 20,  5, 20, 20, 20, 16,  5,  5,
    12,  5,  5,  5,  5,  5,  5, 16,  5,  5,  5,  5,  5,  5,  5,  5,
    16, 20, 20, 20, 16, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12,
    12,  5, 12, 12, 12, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
    21, 21, 21, 21, 21, 21, 21, 21, 21, 21,  5,  5, 16, 12, 16, 16,
    16, 20, 20, 20, 20,  5, 16, 16, 16,  5, 16, 16, 16, 22,  5,  5,
     5,  5,  5,  5,  5, 16, 16,  5, 21, 21, 21,  5, 12, 12,  5,  5,
    12, 16, 20, 20,  5, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12,
    12,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12,  5, 12, 12, 12, 12, 12,  5,  5, 16, 12, 20, 16,
    16, 20, 16, 20, 20,  5, 16, 16, 16,  5, 16, 16, 16, 16,  5,  5,
     5,  5,  5,  5,  5, 16, 16,  5,  5,  5,  5,  5, 12, 12, 12,  5,
     5, 12, 12, 20,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    16, 16, 20, 20, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12,
    21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 16, 16, 12, 16, 20,
    20, 16, 16, 16, 16,  5, 20, 20, 20,  5, 20, 20, 20, 22, 19,  5,
     5,  5,  5,  5, 12, 12, 12, 16,  5,  5,  5,  5,  5,  5,  5, 12,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 12, 12, 12, 12, 12, 12,
     5, 16, 20, 20,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12,  5,  5,  5, 12, 12, 12, 12, 12, 12,
    12, 12,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12,  5,  5,
    12, 12, 12, 12, 12, 12, 12,  5,  5,  5, 16,  5,  5,  5,  5, 16,
    20, 20, 16, 16, 16,  5, 16,  5, 20, 20, 20, 20, 20, 20, 20, 16,
     5,  5, 20, 20,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
    23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
    23, 16, 23, 24, 16, 16, 16, 16, 16, 16, 16,  5,  5,  5,  5,  5,
    23, 23, 23, 23, 23, 23, 23, 16, 16, 16, 16, 16, 16, 16, 16,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10,  5,  5,  5,  5,  5,  5,
     5, 23, 23,  5, 23,  5, 23, 23, 23, 23, 23,  5, 23, 23, 23, 23,
    23, 23, 23, 23,  5, 23,  5, 23, 23, 23, 23, 23, 23, 23, 23, 23,
    23, 16, 23, 24, 16, 16, 16, 16, 16, 16, 16, 16, 16, 23,  5,  5,
    23, 23, 23, 23, 23,  5, 23,  5, 16, 16, 16, 16, 16, 16, 16,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10,  5,  5, 23, 23, 23, 23,
     5,  5,  5,  5,  5,  5,  5,  5, 16, 16,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5, 16,  5, 16,  5, 16,  5,  5,  5,  5, 20, 20,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,
     5, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 20,
    16, 16, 16, 16, 16,  5, 16, 16, 12, 12, 12, 12, 12, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16,  5, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  5,  5,  5,
     5,  5,  5,  5,  5,  5, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25,
    25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 26, 26, 16, 16, 16,
    16, 20, 16, 16, 16, 16, 16, 16, 26, 22, 16, 20, 20, 16, 16, 25,
    25, 25, 25, 25, 25, 25, 20, 20, 16, 16, 25, 25, 25, 25, 16, 16,
    16, 25, 26, 26, 26, 25, 25, 26, 26, 26, 26, 26, 26, 26, 25, 25,
    25, 16, 16, 16, 16, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25,
    25, 25, 16, 26, 20, 16, 16, 26, 26, 26, 26, 26, 26, 16, 25, 26,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 26, 26, 26, 16,  5,  5,
    12, 12, 12, 12, 12, 12,  5, 12,  5,  5,  5,  5,  5, 12,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12,
    27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27,
    28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28,
    28, 28, 28, 28, 28, 28, 28, 28, 29, 29, 29, 29, 29, 29, 29, 29,
    29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29,
    12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12,  5,  5,
    12, 12, 12, 12, 12, 12, 12,  5, 12,  5, 12, 12, 12, 12,  5,  5,
    12,  5, 12, 12, 12, 12,  5,  5, 12, 12, 12, 12, 12, 12, 12,  5,
    12,  5, 12, 12, 12, 12,  5,  5, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5, 16, 16, 16,
    12, 12, 12, 12, 12, 12,  5,  5, 12, 12, 12, 12, 12, 12,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5, 12,
     4, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 16, 16, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5, 12,
    12, 12, 16, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12,
    12,  5, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    25, 25, 25, 25, 16, 16, 20, 16, 16, 16, 16, 16, 16, 16, 20, 20,
    20, 20, 20, 20, 20, 20, 16, 20, 20, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 22, 16,  5,  5,  5, 23,  5,  5,  5,  5, 23, 16,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 16, 16, 16, 15, 16,
    12, 12, 12, 12, 12, 16, 16, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 16, 12,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,
    16, 16, 16, 20, 20, 20, 20, 16, 16, 20, 20, 20,  5,  5,  5,  5,
    20, 20, 16, 20, 20, 20, 20, 20, 20, 16, 16, 16,  5,  5,  5,  5,
    23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,  5,  5,
    23, 23, 23, 23, 23,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,  5,  5,  5,  5,
    23, 23, 23, 23, 23, 23, 23, 23, 23, 23,  5,  5,  5,  5,  5,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 16, 16, 20, 20, 16,  5,  5,  5,  5,
    25, 25, 25, 25, 25, 20, 16, 20, 16, 16, 16, 16, 16, 16, 16,  5,
    22, 26, 16, 26, 26, 16, 16, 16, 16, 16, 16, 16, 16, 20, 20, 20,
    20, 20, 20, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  5,  5, 16,
     5,  5,  5,  5,  5,  5,  5, 23,  5,  5,  5,  5,  5,  5,  5,  5,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  5,  5,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  5,  5,  5,  5,
    16, 16, 16, 16, 20, 12, 12, 12, 12, 12, 12, 21, 21, 12, 12, 12,
    12, 12, 12, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
    21, 21, 21, 21, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 20, 20,
    20, 20, 16, 16, 22, 21, 21, 21, 21, 21, 21, 21, 21,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 16, 16, 16, 16, 16,
    16, 16, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    16, 16, 20, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
    21, 20, 16, 16, 16, 16, 20, 20, 16, 16, 16, 22, 16, 16, 21, 21,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 12, 21, 21, 21, 12, 12,
    12, 12, 12, 12, 12, 12, 16, 20, 16, 16, 20, 20, 20, 16, 20, 16,
    12, 12, 12, 12, 20, 20, 20, 20, 20, 20, 20, 20, 16, 16, 16, 16,
    16, 16, 16, 16, 20, 20, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10,  5,  5,  5, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5, 12, 12, 12,
    16, 16, 16,  5, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 20, 16, 16, 16, 16, 16, 16, 16, 12, 12, 12, 12, 16, 12, 12,
    12, 12, 12, 12, 16, 12, 12, 20, 16, 16, 12,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12,  5, 12,  5, 12,  5, 12,  5, 12,
    12, 12, 12, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12,  5, 12,  5,
     5,  5, 12, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,
    12, 12, 12, 12,  5,  5, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,
     4,  4,  4,  4,  4,  4,  4,  5,  4,  4,  4,  0, 30, 31, 15, 15,
     5,  5,  5,  5,  5,  5,  5,  5,  9,  9,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  9,  5,  5, 11,  2,  2, 15, 15, 15, 15, 15, 13,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14,  5,  5, 13,
    13,  5,  5,  5,  8,  5,  5,  5,  5, 14,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5, 13,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  4,
    15, 15, 15, 15, 15,  0, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
     5, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 12,
    16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5, 12,  5,  5,  5,  5, 12,  5,  5, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12,  5, 12,  5,  5,  5, 12, 12, 12, 12, 12,  5,  5,
     5,  5, 14,  5, 12,  5, 12,  5, 12,  5, 12, 12, 12, 12,  5, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 32,  5,  5, 12, 12, 12, 12,
     5,  5,  5,  5,  5, 12, 12, 12, 12, 12,  5,  5,  5,  5, 12,  5,
     5,  5,  5,  5, 14, 14, 14, 14, 14, 14,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5, 14,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14,
     5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14, 14, 14, 14, 14, 14,
    14, 14, 14, 14,  5,  5,  5,  5, 14, 14, 14,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 32, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14, 14, 14,  5,
    14, 14, 14, 14, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14,  5,
     5, 14,  5,  5, 14, 14,  5,  5, 14,  5,  5,  5,  5, 14,  5,  5,
    14,  5, 14, 14,  5,  5, 14,  5,  5,  5, 14,  5,  5,  5, 14, 14,
     5,  5,  5,  5,  5,  5,  5,  5, 14, 14, 14,  5,  5,  5,  5,  5,
    14,  5, 14,  5,  5,  5,  5,  5, 14, 14, 14, 14, 14, 14, 14, 14,
    14, 14, 14, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14,
    14,  5,  5, 14,  5, 14, 14,  5, 14,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14,  5,  5, 14, 14,
     5,  5, 14, 14, 14, 14, 14, 14,  5, 14,  5, 14, 14,  5,  5,  5,
    14, 14,  5,  5,  5,  5,  5, 14,  5,  5, 14, 14,  5,  5,  5,  5,
    14, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14,  5,
     5,  5,  5,  5, 14, 14,  5,  5, 14,  5,  5,  5,  5,  5, 14, 14,
     5, 14,  5, 14, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    14, 14, 14, 14, 14, 14,  5, 14, 14, 14, 14,  5,  5, 14,  5,  5,
     5,  5, 14,  5,  5, 14,  5,  5, 14, 14, 14, 14, 14, 14,  5, 14,
     5,  5, 14,  5, 14,  5, 14,  5,  5,  5,  5,  5,  5, 14,  5,  5,
     5, 14,  5,  5,  5,  5,  5,  5, 14,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5, 14, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5, 14,  5,  5, 14,  5,  5,  5,  5, 14,  5, 14,  5,
     5,  5,  5, 14, 14, 14,  5, 14,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5, 14, 14, 14,  5,  5,  5,  5,  5,  5,  5,  5,
     5, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14,
     5,  5,  5,  5, 14, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14,  5,  5,  5,
    14,  5,  5,  5,  5, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5, 12, 12, 12, 12, 16,
    16, 16, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5,  5, 12,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 16,
    12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 12,
     4,  5,  5,  5,  5, 12, 23, 23,  5,  5,  5,  5,  5,  5,  5,  5,
     5, 23, 23, 23, 23, 23, 23, 23, 23, 23, 16, 16, 16, 16, 16, 16,
    14, 33, 33, 33, 33, 33,  5,  5, 23, 23, 23, 12, 12, 14,  5,  5,
    23, 23, 23, 23, 23, 23, 23,  5,  5, 16, 16, 33, 33, 23, 23, 23,
    33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33,
    33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33,  5, 33, 33, 33, 33,
     5,  5,  5,  5,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
     5,  5,  5,  5,  5,  5,  5, 14,  5, 14,  5,  5,  5,  5,  5,  5,
    33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33,  5,
    33, 33, 33, 33, 33, 33, 33, 33,  5,  5,  5,  5,  5,  5,  5,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 12, 12,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 16,
    16, 16, 16,  5, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  5, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 16, 16,
    16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 16, 12, 12, 12, 16, 12, 12, 12, 12, 16, 12, 12, 12, 12,
    12, 12, 12, 20, 20, 16, 16, 20,  5,  5,  5,  5, 16,  5,  5,  5,
    12, 12, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    20, 20, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    16, 16, 12, 12, 12, 12, 12, 12,  5,  5,  5, 12,  5, 12, 12, 16,
    12, 12, 12, 12, 12, 12, 16, 16, 16, 16, 16, 16, 16, 16,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 20, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27,  5,  5,  5,
    16, 16, 16, 20, 12, 12, 12, 12, 12, 21, 21, 21, 12, 12, 12, 21,
    21, 21, 21, 16, 20, 20, 16, 16, 16, 16, 20, 20, 16, 16, 20, 20,
    22,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 12,
    25, 25, 25, 25, 25, 16, 23, 25, 25, 25, 25, 25, 25, 25, 25, 25,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 25, 25, 25, 25, 25,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 16, 16, 16, 16, 16, 16, 20,
    20, 16, 16, 20, 20, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 16, 12, 12, 12, 12, 12, 12, 12, 12, 16, 20,  5,  5,
    23, 25, 25, 25, 23, 23, 23,  5,  5,  5, 25, 26, 16, 26, 25, 25,
    16, 23, 16, 16, 16, 23, 23, 16, 16, 23, 23, 23, 23, 23, 16, 16,
    23, 16, 23,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 23, 23, 23,  5,  5,
    21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 20, 16, 16, 20, 20,
     5,  5, 12, 12, 12, 20, 22,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5, 12, 12, 12, 12, 12, 12,  5,  5, 12, 12, 12, 12, 12, 12,  5,
     5, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 12, 12, 12, 12, 12,
    12, 12, 12, 20, 20, 16, 20, 20, 16, 20, 20,  5, 20, 16,  5,  5,
    34, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35,
    35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 34, 35, 35, 35,
    35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35,
    35, 35, 35, 35, 35, 35, 35, 35, 34, 35, 35, 35, 35, 35, 35, 35,
    35, 35, 35, 35, 34, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 35,
    35, 35, 35, 35,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    28, 28, 28, 28, 28, 28, 28,  5,  5,  5,  5, 29, 29, 29, 29, 29,
    29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29,  5,  5,  5,  5,
     5,  5,  5, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5, 17, 16, 17,
    17, 17, 17, 17, 17, 17, 17, 17, 17,  5, 17, 17, 17, 17, 17, 17,
    17, 17, 17, 17, 17, 17, 17,  5, 17, 17, 17, 17, 17,  5, 17,  5,
    17, 17,  5, 17, 17,  5, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17,
    12, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
     5,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,
     5,  5,  5, 11,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5, 13, 13,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 13, 13, 13,
     8,  5,  9,  5,  8, 11,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5, 15,
     5,  5,  5,  5,  5,  5,  5,  9,  5,  5,  5,  5,  8,  5,  9,  5,
     5,  5,  5,  5,  5,  5, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33,
    33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 16, 16,
     5,  5, 12, 12, 12, 12, 12, 12,  5,  5, 12, 12, 12, 12, 12, 12,
     5,  5, 12, 12, 12, 12, 12, 12,  5,  5, 12, 12, 12,  5,  5,  5,
     0,  0,  0,  0,  0,  0,  0,  0,  0, 15, 15, 15,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12,  5, 12,
    12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 16,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 16, 16, 16, 16, 16,  5,  5,  5,  5,  5,
    12, 12, 12, 12,  5,  5,  5,  5, 12, 12, 12, 12, 12, 12, 12, 12,
     5, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12,  5, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12,  5, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12,  5,  5,  5,
    12,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12,  5,  5, 12,  5, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12,  5, 12, 12,  5,  5,  5, 12,  5,  5, 12,
    12, 12, 12,  5, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    21, 16, 16, 16,  5, 16, 16,  5,  5,  5,  5,  5, 16, 16, 16, 16,
    21, 21, 21, 21,  5, 21, 21, 21,  5, 21, 21, 21, 21, 21, 21, 21,
    21, 21, 21, 21, 21, 21,  5,  5, 16, 16, 16,  5,  5,  5,  5, 22,
    12, 12, 12, 12, 12, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 16, 16, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12,  5,  5,  5, 16, 16, 16, 16, 16,  5, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 16, 16,  5,  5,  5,
     5,  5, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 16, 16, 16, 16, 16, 16,
     5,  5,  5,  5,  5,  5,  5, 12,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 16, 16, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    20, 16, 20, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    16, 12, 12, 16, 16, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5, 16,
    16, 16, 20, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    20, 20, 20, 16, 16, 16, 16, 20, 20, 16, 16,  5,  5, 18,  5,  5,
     5,  5, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 18,  5,  5,
    16, 16, 16, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
    21, 21, 21, 21, 21, 21, 21, 16, 16, 16, 16, 16, 20, 16, 16, 16,
    16, 16, 16, 22, 16,  5, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,
     5,  5,  5,  5, 21, 20, 20, 21,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 16,  5,  5, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 20, 20, 20, 16, 16, 16, 16, 16, 16, 16, 16, 16, 20,
    16, 12, 19, 19, 12,  5,  5,  5,  5, 16, 16, 16, 16,  5, 20, 16,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 12,  5, 12,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 20, 20, 20, 16,
    16, 16, 20, 20, 16, 16, 16, 16,  5,  5,  5,  5,  5,  5, 16, 12,
    12, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12,  5, 12,  5, 12, 12, 12, 12,  5, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12,
    20, 20, 20, 16, 16, 16, 16, 16, 16, 16, 16,  5,  5,  5,  5,  5,
    16, 16, 20, 20,  5, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5, 12,
    12,  5, 12, 12,  5, 12, 12, 12, 12, 12,  5, 16, 16, 12, 16, 20,
    16, 20, 20, 20, 20,  5,  5, 20, 20,  5,  5, 20, 20, 16,  5,  5,
    12,  5,  5,  5,  5,  5,  5, 16,  5,  5,  5,  5,  5, 12, 12, 12,
    12, 12, 20, 20,  5,  5, 16, 16, 16, 16, 16, 16, 16,  5,  5,  5,
    16, 16, 16, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    21, 21, 21, 21, 21, 21, 21, 21, 21, 21,  5, 21,  5,  5, 21,  5,
    21, 21, 21, 21, 21, 21,  5, 12, 16, 20, 20, 16, 16, 16, 16, 16,
    16,  5, 16,  5,  5, 16,  5, 16, 16, 16, 20,  5, 20, 20, 16, 16,
    22, 19, 16, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 20, 20, 20, 16, 16, 16, 16, 16, 16, 16, 16,
    20, 20, 16, 16, 16, 20, 16, 12, 12, 12, 12,  5,  5,  5,  5,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10,  5,  5,  5,  5, 16, 12,
    16, 20, 20, 16, 16, 16, 16, 16, 16, 20, 16, 20, 20, 16, 20, 16,
    16, 20, 16, 16, 12, 12,  5, 12,  5,  5,  5,  5,  5,  5,  5,  5,
    20, 20, 16, 16, 16, 16,  5,  5, 20, 20, 20, 20, 16, 16, 20, 16,
     5,  5,  5,  5,  5,  5,  5,  5, 12, 12, 12, 12, 16, 16,  5,  5,
    20, 20, 20, 16, 16, 16, 16, 16, 16, 16, 16, 20, 20, 16, 20, 16,
    16,  5,  5,  5, 12,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 16, 20, 16, 20, 20,
    16, 16, 16, 16, 16, 16, 16, 16, 12,  5,  5,  5,  5,  5,  5,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,
    10, 10, 10, 10,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,  5,  5, 16, 20, 16,
    26, 26, 16, 16, 16, 16, 20, 16, 16, 16, 16, 16,  5,  5,  5,  5,
    23, 23, 23, 23, 23, 23, 23,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    16, 16, 16, 16, 16, 16, 16, 16, 20, 16, 16,  5,  5,  5,  5,  5,
    21, 21, 21, 21, 21, 21, 21,  5,  5, 21,  5,  5, 21, 21, 21, 21,
    21, 21, 21, 21,  5, 21, 21,  5, 21, 21, 21, 21, 21, 21, 21, 21,
    16, 20, 20, 20, 20, 20,  5, 20, 20,  5,  5, 16, 16, 16, 22, 19,
    20, 19, 20, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12,  5,  5, 12, 12, 12, 12, 12, 12,
    12, 20, 20, 20, 16, 16, 16, 16,  5,  5, 16, 16, 20, 20, 20, 20,
    16, 12,  5, 12, 20,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    21, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 21, 21, 21, 21, 21,
    21, 21, 21, 16, 16, 16, 16, 16, 16, 20, 12, 16, 16, 16, 16,  5,
     5,  5,  5,  5,  5,  5,  5, 22,  5,  5,  5,  5,  5,  5,  5,  5,
    21, 16, 16, 16, 16, 16, 16, 20, 20, 16, 16, 16, 21, 21, 21, 21,
    21, 21, 21, 21, 19, 19, 19, 19, 19, 19, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 20, 16, 22,  5,  5,  5, 12,  5,  5,
    16, 20, 16, 16, 16, 20, 16, 20,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 20,
    16, 16, 16, 16, 16, 16, 16,  5, 16, 16, 16, 16, 16, 16, 20, 16,
     5,  5, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16,  5, 20, 16, 16, 16, 16, 16, 16,
    16, 20, 16, 16, 20, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12,  5, 12, 12,  5, 12, 12, 12, 12, 12,
    12, 16, 16, 16, 16, 16, 16,  5,  5,  5, 16,  5, 16, 16,  5, 16,
    16, 16, 16, 16, 16, 16, 19, 16,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12,  5, 12, 12,  5, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 20, 20, 20, 20, 20,  5,
    16, 16,  5, 20, 20, 16, 20, 16, 12,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 16, 16, 20, 20,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    16, 16, 19, 20, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
    21,  5, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
    21, 21, 21, 21, 20, 20, 16, 16, 16, 16, 16,  5,  5,  5, 20, 20,
    16, 16, 22,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 16,  5,  5,  5,  5,  5,
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
    16, 12, 12, 12, 12, 12, 12, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 20, 20, 20, 16, 16, 16,
    12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5, 12, 12, 12,
    12, 12, 12, 28, 12, 12, 12, 28, 28, 28, 28, 12, 12,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5, 16,
    12, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20,  5,  5,  5,  5,  5,  5,  5, 16,
    16, 16, 16, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12,  5, 12, 36,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    16, 16, 23, 23, 23, 23, 23,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    23, 23, 23, 23, 23, 23,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 23,
    23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,  5,
    23, 23, 23,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    33, 33, 33, 33,  5, 33, 33, 33, 33, 33, 33, 33,  5, 33, 33,  5,
    33, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
    33, 33, 33,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5, 23,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    23, 23, 23,  5,  5, 33,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5, 33, 33, 33, 33,  5,  5,  5,  5,  5,  5,  5,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5, 16, 16,  5,
    15, 15, 15, 15,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5, 16, 16, 16, 16, 16,  5,  5,  5, 16, 16, 16,
    16, 16, 16, 15, 15, 15, 15, 15, 15, 15, 15, 16, 16, 16, 16, 16,
    16, 16, 16,  5,  5, 16, 16, 16, 16, 16, 16, 16,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 16, 16, 16, 16,  5,  5,
     5,  5, 16, 16, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5, 12,  5,  5, 12, 12,  5,  5, 12, 12, 12, 12,  5, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12,  5, 12, 12, 12,
    12, 12, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12,  5,  5, 12, 12, 12,
    12, 12, 12, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12,  5,
    12, 12, 12, 12, 12,  5, 12,  5,  5,  5, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12,  5,  5, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12,  5, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5, 10, 10,
    16, 16, 16, 16, 16, 16, 16,  5,  5,  5,  5, 16, 16, 16, 16, 16,
     5,  5,  5,  5,  5, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5, 16,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5,  5,
    16, 16, 16, 16, 16, 16, 16,  5, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16,  5,  5, 16, 16, 16, 16, 16,
    16, 16,  5, 16, 16,  5, 16, 16, 16, 16, 16,  5,  5,  5,  5,  5,
    16, 16, 16, 16, 16, 16, 16, 12, 12, 12, 12, 12, 12, 12,  5,  5,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10,  5,  5,  5,  5, 12,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 16,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 16, 16, 16, 16,
    12, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,  5,  5,  5,  5,  5,
    12, 12, 12, 16, 12, 12, 16, 12, 12, 12, 12, 12, 12, 12, 16, 16,
    12, 12, 12, 12, 12, 16,  5,  5,  5,  5,  5,  5,  5,  5, 12, 12,
    12, 12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12,  5, 12, 12,  5,
    12, 12, 12, 12, 16, 16, 16, 16, 16, 16, 16, 12,  5,  5,  5,  5,
     5, 12, 12,  5, 12,  5,  5, 12,  5, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12,  5, 12, 12, 12, 12,  5, 12,  5, 12,  5,  5,  5,  5,
     5,  5, 12,  5,  5,  5,  5, 12,  5, 12,  5, 12,  5, 12, 12, 12,
     5, 12, 12,  5, 12,  5,  5, 12,  5, 12,  5, 12,  5, 12,  5, 12,
     5, 12, 12,  5, 12,  5,  5, 12, 12, 12, 12,  5, 12, 12, 12, 12,
    12, 12, 12,  5, 12, 12, 12, 12,  5, 12, 12, 12, 12,  5, 12,  5,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12, 12,
     5, 12, 12, 12,  5, 12, 12, 12, 12, 12,  5, 12, 12, 12, 12, 12,
     5,  5,  5,  5, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14, 14, 14,
     5,  5,  5,  5, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
     5,  5,  5,  5,  5,  5, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
    32, 32, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 32, 32,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12,  5,  5,  5,  5, 14,  5,
     5, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14,
    14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
    14, 14, 14, 14, 14, 14, 37, 37, 37, 37, 37, 37, 37, 37, 37, 37,
    37, 37, 37, 37, 37, 37, 37, 37, 37, 37, 37, 37, 37, 37, 37, 37,
     5, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14,  5,  5,  5,  5,  5,
     5,  5, 14, 14, 14, 14, 14, 14, 14, 14, 14,  5, 14, 14, 14, 14,
    14, 14,  5,  5, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
    14, 14, 14, 14,  5,  5, 14, 14,  5, 14, 14, 14,  5,  5, 14, 14,
    14,  5,  5, 14, 14, 14,  5, 14, 14, 14, 14, 16, 16, 16, 16, 16,
    14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,  5, 14,
    14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,  5,  5,
     5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14, 14, 14, 14, 14,  5,
    14, 14, 14, 14, 14, 14, 14, 14,  5,  5,  5,  5,  5,  5,  5, 14,
    14,  5,  5, 14, 14, 14, 14, 14, 14, 14, 14,  5,  5,  5,  5,  5,
     5,  5,  5,  5,  5,  5,  5, 14,  5,  5, 14, 14, 14, 14,  5,  5,
    14,  5,  5,  5,  5, 14, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5,  5,  5,  5, 14, 14,  5,  5, 14,  5,  5,  5,  5,  5,  5,  5,
     5, 14, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14,  5,  5,  5,
     5,  5, 14, 14, 14,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
     5, 14, 14, 14,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14, 14,  5,
     5, 14,  5, 14,  5,  5,  5,  5, 14,  5,  5,  5,  5,  5,  5, 14,
     5,  5,  5, 14,  5,  5,  5,  5,  5,  5, 14, 14, 14, 14, 14, 14,
    14, 14, 14, 14, 14, 14,  5,  5,  5,  5,  5, 14, 14, 14, 14, 14,
    14, 14, 14,  5,  5, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
    14, 14, 14, 14, 14, 14,  5,  5,  5, 14,  5, 14, 14, 14, 14, 14,
    14,  5,  5, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
     5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 14, 14, 14, 14, 14, 14,
     5,  5,  5,  5,  5,  5,  5,  5, 14, 14, 14, 14, 14, 14, 14, 14,
     5,  5, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
    14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,  5, 14, 14, 14, 14,
    14, 14, 14, 14, 14, 14,  5, 14, 14, 14, 14, 14, 14, 14, 14, 14,
    23,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
    23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,  5,  5,  5,  5,  5,
     0, 15,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
};
/* END GENERATED UAX29 TABLES */

wui_tk_uax29_prop wui_tk_uax29_prop_for(uint32_t cp) {
    if (cp > 0x10FFFFu) {
        cp = 0xFFFDu;
    }
    uint8_t b0 = g_wui_tk_uax29_stage0[cp >> 9];
    uint16_t b1 = g_wui_tk_uax29_stage1[((size_t)b0 << 5) | ((cp >> 4) & 0x1Fu)];
    return g_wui_tk_uax29_props[g_wui_tk_uax29_stage2[((size_t)b1 << 4) | (cp & 0xFu)]];
}

static size_t uax29_decode_next(wui_tk_str s, size_t pos, uint32_t *cp) {
    if (pos >= s.len || !s.data) {
        *cp = 0u;
        return 0u;
    }
    int n = wui_tk_utf8_decode_one(wui_tk_str_from(s.data + pos, s.len - pos), cp);
    if (n <= 0) {
        *cp = 0xFFFDu;
        return 1u;
    }
    return (size_t)n;
}

size_t wui_tk_utf8_clamp_boundary(wui_tk_str s, size_t offset) {
    if (wui_tk_str_is_empty(s)) {
        return 0u;
    }
    if (offset >= s.len) {
        return s.len;
    }
    if (((unsigned char)s.data[offset] & 0xC0u) != 0x80u) {
        return offset;
    }
    size_t start = offset;
    while (start > 0u && (offset - start) < 3u &&
           ((unsigned char)s.data[start] & 0xC0u) == 0x80u) {
        start--;
    }
    uint32_t cp = 0u;
    int n = wui_tk_utf8_decode_one(wui_tk_str_from(s.data + start, s.len - start), &cp);
    if (n > 0 && start + (size_t)n > offset) {
        return start;
    }
    return offset;
}

static size_t uax29_utf8_prev(wui_tk_str s, size_t pos, uint32_t *cp) {
    if (pos == 0u || wui_tk_str_is_empty(s)) {
        *cp = 0u;
        return 0u;
    }
    if (((unsigned char)s.data[pos - 1u] & 0x80u) == 0u) {
        *cp = (unsigned char)s.data[pos - 1u];
        return pos - 1u;
    }
    size_t start = pos - 1u;
    while (start > 0u && (pos - start) < 4u &&
           ((unsigned char)s.data[start] & 0xC0u) == 0x80u) {
        start--;
    }
    int n = wui_tk_utf8_decode_one(wui_tk_str_from(s.data + start, s.len - start), cp);
    if (n > 0 && start + (size_t)n == pos) {
        return start;
    }
    *cp = 0xFFFDu;
    return pos - 1u;
}

static bool uax29_grapheme_guaranteed_break(wui_tk_uax29_prop left, wui_tk_uax29_prop right) {
    if (left.gcb == WUI_TK_GCB_OTHER && right.gcb == WUI_TK_GCB_OTHER &&
        right.incb != WUI_TK_INCB_CONSONANT) {
        return true;
    }
    /* GB9c, GB11, and GB12/13 can suppress a break based on earlier code points.
     * Assume each possible joining context until the forward scan can resolve it. */
    wui_tk_uax29_grapheme_state possible = {
        .prev_gcb = left.gcb,
        .incb_state = left.incb == WUI_TK_INCB_EXTEND || left.incb == WUI_TK_INCB_LINKER ? 2u : 0u,
        .ep_state = left.gcb == WUI_TK_GCB_ZWJ ? 2u : 0u,
        .ri_odd = left.gcb == WUI_TK_GCB_RI,
    };
    return wui_tk_uax29_grapheme_should_break(&possible, right);
}

static size_t uax29_grapheme_anchor(wui_tk_str s, size_t pos, bool want_before) {
    size_t cur = wui_tk_utf8_clamp_boundary(s, pos);
    if (want_before && cur == pos) {
        uint32_t dummy = 0u;
        cur = uax29_utf8_prev(s, cur, &dummy);
    }
    if (cur == 0u) {
        return 0u;
    }
    uint32_t right_cp = 0u;
    uax29_decode_next(s, cur, &right_cp);
    wui_tk_uax29_prop right = wui_tk_uax29_prop_for(right_cp);
    while (cur > 0u) {
        uint32_t left_cp = 0u;
        size_t prev = uax29_utf8_prev(s, cur, &left_cp);
        wui_tk_uax29_prop left = wui_tk_uax29_prop_for(left_cp);
        if (uax29_grapheme_guaranteed_break(left, right)) {
            break;
        }
        if (left.gcb == WUI_TK_GCB_RI && right.gcb == WUI_TK_GCB_RI) {
            /* Pair indicators from the start of the run. A preceding Prepend
             * joins the first pair, so keep walking for that pair. */
            size_t start = prev;
            bool odd = true;
            while (start > 0u) {
                size_t p = uax29_utf8_prev(s, start, &left_cp);
                if (!wui_tk_grapheme_regional_indicator(left_cp)) break;
                odd = !odd;
                start = p;
            }
            if (start < prev) {
                return odd ? prev : cur;
            }
        }
        cur = prev;
        right = left;
    }
    return cur;
}

void wui_tk_uax29_grapheme_reset(wui_tk_uax29_grapheme_state *st, wui_tk_uax29_prop cur) {
    if (!st) {
        return;
    }
    st->prev_gcb = cur.gcb;
    st->incb_state = cur.incb == WUI_TK_INCB_CONSONANT ? 1u : 0u;
    st->ep_state = (cur.flags & WUI_TK_UAX29_PROP_EXT_PICT) != 0u ? 1u : 0u;
    st->ri_odd = cur.gcb == WUI_TK_GCB_RI;
}

bool wui_tk_uax29_grapheme_should_break(
    const wui_tk_uax29_grapheme_state *st,
    wui_tk_uax29_prop cur) {
    if (!st) {
        return true;
    }
    if (st->prev_gcb == WUI_TK_GCB_CR && cur.gcb == WUI_TK_GCB_LF) {
        return false; /* GB3 */
    }
    if (st->prev_gcb == WUI_TK_GCB_CONTROL || st->prev_gcb == WUI_TK_GCB_CR ||
        st->prev_gcb == WUI_TK_GCB_LF) {
        return true; /* GB4 */
    }
    if (cur.gcb == WUI_TK_GCB_CONTROL || cur.gcb == WUI_TK_GCB_CR ||
        cur.gcb == WUI_TK_GCB_LF) {
        return true; /* GB5 */
    }
    if (st->prev_gcb == WUI_TK_GCB_L &&
        (cur.gcb == WUI_TK_GCB_L || cur.gcb == WUI_TK_GCB_V ||
         cur.gcb == WUI_TK_GCB_LV || cur.gcb == WUI_TK_GCB_LVT)) {
        return false; /* GB6 */
    }
    if ((st->prev_gcb == WUI_TK_GCB_LV || st->prev_gcb == WUI_TK_GCB_V) &&
        (cur.gcb == WUI_TK_GCB_V || cur.gcb == WUI_TK_GCB_T)) {
        return false; /* GB7 */
    }
    if ((st->prev_gcb == WUI_TK_GCB_LVT || st->prev_gcb == WUI_TK_GCB_T) &&
        cur.gcb == WUI_TK_GCB_T) {
        return false; /* GB8 */
    }
    if (cur.gcb == WUI_TK_GCB_EXTEND || cur.gcb == WUI_TK_GCB_ZWJ) {
        return false; /* GB9 */
    }
    if (cur.gcb == WUI_TK_GCB_SPACING_MARK) {
        return false; /* GB9a */
    }
    if (st->prev_gcb == WUI_TK_GCB_PREPEND) {
        return false; /* GB9b */
    }
    if (st->incb_state == 2u && cur.incb == WUI_TK_INCB_CONSONANT) {
        return false; /* GB9c */
    }
    if (st->ep_state == 2u && (cur.flags & WUI_TK_UAX29_PROP_EXT_PICT) != 0u) {
        return false; /* GB11 */
    }
    if (st->ri_odd && cur.gcb == WUI_TK_GCB_RI) {
        return false; /* GB12, GB13 */
    }
    return true; /* GB999 */
}

void wui_tk_uax29_grapheme_advance(wui_tk_uax29_grapheme_state *st, wui_tk_uax29_prop cur) {
    if (!st) {
        return;
    }
    st->prev_gcb = cur.gcb;
    if (cur.incb == WUI_TK_INCB_CONSONANT) {
        st->incb_state = 1u;
    } else if (cur.incb == WUI_TK_INCB_LINKER) {
        st->incb_state = st->incb_state > 0u ? 2u : 0u;
    } else if (cur.incb != WUI_TK_INCB_EXTEND) {
        st->incb_state = 0u;
    }

    if ((cur.flags & WUI_TK_UAX29_PROP_EXT_PICT) != 0u) {
        st->ep_state = 1u;
    } else if (st->ep_state == 1u && cur.gcb == WUI_TK_GCB_EXTEND) {
        st->ep_state = 1u;
    } else if (st->ep_state == 1u && cur.gcb == WUI_TK_GCB_ZWJ) {
        st->ep_state = 2u;
    } else {
        st->ep_state = 0u;
    }

    st->ri_odd = cur.gcb == WUI_TK_GCB_RI ? !st->ri_odd : false;
}

static void uax29_grapheme_scan(wui_tk_str s, size_t start_pos,
                                wui_tk_utf8_grapheme_fn fn, void *userdata) {
    uint32_t cp = 0u;
    size_t step = uax29_decode_next(s, start_pos, &cp);
    wui_tk_uax29_grapheme_state st = {0};
    wui_tk_uax29_grapheme_reset(&st, wui_tk_uax29_prop_for(cp));

    size_t cluster_start = start_pos;
    size_t pos = start_pos + step;
    while (pos < s.len) {
        step = uax29_decode_next(s, pos, &cp);
        wui_tk_uax29_prop cur = wui_tk_uax29_prop_for(cp);
        if (wui_tk_uax29_grapheme_should_break(&st, cur)) {
            if (!fn(cluster_start, pos, userdata)) {
                return;
            }
            cluster_start = pos;
            wui_tk_uax29_grapheme_reset(&st, cur);
        } else {
            wui_tk_uax29_grapheme_advance(&st, cur);
        }
        pos += step;
    }
    fn(cluster_start, s.len, userdata);
}

void wui_tk_utf8_each_grapheme(wui_tk_str s, wui_tk_utf8_grapheme_fn fn, void *userdata) {
    if (wui_tk_str_is_empty(s) || !fn) {
        return;
    }
    uax29_grapheme_scan(s, 0u, fn, userdata);
}

typedef struct uax29_grapheme_seek {
    size_t target;
    size_t result;
    bool backward;
} uax29_grapheme_seek;

static bool uax29_grapheme_seek_cb(size_t start, size_t end, void *userdata) {
    uax29_grapheme_seek *seek = (uax29_grapheme_seek *)userdata;
    if (seek->backward) {
        if (start < seek->target) {
            seek->result = start;
        }
        return end < seek->target;
    }
    if (end > seek->target) {
        seek->result = end;
        return false;
    }
    return true;
}

size_t wui_tk_utf8_next_grapheme(wui_tk_str s, size_t pos) {
    if (wui_tk_str_is_empty(s)) {
        return 0u;
    }
    if (pos >= s.len) {
        return s.len;
    }
    size_t anchor = uax29_grapheme_anchor(s, pos, false);
    uax29_grapheme_seek seek = { .target = pos, .result = s.len, .backward = false };
    uax29_grapheme_scan(s, anchor, uax29_grapheme_seek_cb, &seek);
    return seek.result;
}

size_t wui_tk_utf8_prev_grapheme(wui_tk_str s, size_t pos) {
    if (wui_tk_str_is_empty(s) || pos == 0u) {
        return 0u;
    }
    if (pos > s.len) {
        pos = s.len;
    }
    size_t anchor = uax29_grapheme_anchor(s, pos, true);
    uax29_grapheme_seek seek = { .target = pos, .result = 0u, .backward = true };
    uax29_grapheme_scan(s, anchor, uax29_grapheme_seek_cb, &seek);
    return seek.result;
}

static bool uax29_wb_is_ignorable(uint8_t wb) {
    return wb == WUI_TK_WB_EXTEND || wb == WUI_TK_WB_FORMAT || wb == WUI_TK_WB_ZWJ;
}

static bool uax29_wb_is_nl_cr_lf(uint8_t wb) {
    return wb == WUI_TK_WB_NEWLINE || wb == WUI_TK_WB_CR || wb == WUI_TK_WB_LF;
}

static bool uax29_wb_is_ah(uint8_t wb) {
    return wb == WUI_TK_WB_ALETTER || wb == WUI_TK_WB_HEBREW_LETTER;
}

static bool uax29_wb_is_mid_letter_q(uint8_t wb) {
    return wb == WUI_TK_WB_MIDLETTER || wb == WUI_TK_WB_MIDNUMLET ||
           wb == WUI_TK_WB_SINGLE_QUOTE;
}

static bool uax29_wb_is_mid_num_q(uint8_t wb) {
    return wb == WUI_TK_WB_MIDNUM || wb == WUI_TK_WB_MIDNUMLET ||
           wb == WUI_TK_WB_SINGLE_QUOTE;
}

static bool uax29_wb_is_joiner(uint8_t wb) {
    return wb == WUI_TK_WB_ALETTER || wb == WUI_TK_WB_HEBREW_LETTER ||
           wb == WUI_TK_WB_NUMERIC || wb == WUI_TK_WB_KATAKANA;
}

static uint8_t uax29_next_non_ignorable(wui_tk_str rest) {
    size_t pos = 0u;
    while (pos < rest.len) {
        uint32_t cp = 0u;
        size_t step = uax29_decode_next(rest, pos, &cp);
        uint8_t wb = wui_tk_uax29_prop_for(cp).wb;
        if (!uax29_wb_is_ignorable(wb)) {
            return wb;
        }
        pos += step;
    }
    return WUI_TK_WB_NONE;
}

void wui_tk_uax29_word_reset(wui_tk_uax29_word_state *st, wui_tk_uax29_prop cur) {
    if (!st) {
        return;
    }
    st->raw_prev_wb = cur.wb;
    st->eff_wb = cur.wb;
    st->prev2_wb = 0u;
    st->has_prev2 = false;
    st->ri_odd = cur.wb == WUI_TK_WB_RI;
    st->has_word = (cur.flags & WUI_TK_UAX29_PROP_IS_WORD) != 0u;
}

bool wui_tk_uax29_word_should_break(
    const wui_tk_uax29_word_state *st,
    wui_tk_uax29_prop cur,
    wui_tk_str rest,
    bool *out_merged_wb4) {
    if (out_merged_wb4) {
        *out_merged_wb4 = false;
    }
    if (!st) {
        return true;
    }
    uint8_t wb = cur.wb;
    if (st->raw_prev_wb == WUI_TK_WB_CR && wb == WUI_TK_WB_LF) {
        return false; /* WB3 */
    }
    if (uax29_wb_is_nl_cr_lf(st->raw_prev_wb) || uax29_wb_is_nl_cr_lf(wb)) {
        return true; /* WB3a, WB3b */
    }
    if (st->raw_prev_wb == WUI_TK_WB_ZWJ && (cur.flags & WUI_TK_UAX29_PROP_EXT_PICT) != 0u) {
        return false; /* WB3c */
    }
    if (st->raw_prev_wb == WUI_TK_WB_WSEGSPACE && wb == WUI_TK_WB_WSEGSPACE) {
        return false; /* WB3d */
    }
    if (uax29_wb_is_ignorable(wb)) {
        if (out_merged_wb4) {
            *out_merged_wb4 = true; /* WB4 */
        }
        return false;
    }

    if (uax29_wb_is_ah(st->eff_wb) && uax29_wb_is_ah(wb)) {
        return false; /* WB5 */
    }
    if (st->has_prev2 && uax29_wb_is_ah(st->prev2_wb) &&
        uax29_wb_is_mid_letter_q(st->eff_wb) && uax29_wb_is_ah(wb)) {
        return false; /* WB7 */
    }
    if (st->eff_wb == WUI_TK_WB_HEBREW_LETTER && wb == WUI_TK_WB_SINGLE_QUOTE) {
        return false; /* WB7a */
    }
    if (st->has_prev2 && st->prev2_wb == WUI_TK_WB_HEBREW_LETTER &&
        st->eff_wb == WUI_TK_WB_DOUBLE_QUOTE && wb == WUI_TK_WB_HEBREW_LETTER) {
        return false; /* WB7c */
    }
    if (st->eff_wb == WUI_TK_WB_NUMERIC && wb == WUI_TK_WB_NUMERIC) {
        return false; /* WB8 */
    }
    if (uax29_wb_is_ah(st->eff_wb) && wb == WUI_TK_WB_NUMERIC) {
        return false; /* WB9 */
    }
    if (st->eff_wb == WUI_TK_WB_NUMERIC && uax29_wb_is_ah(wb)) {
        return false; /* WB10 */
    }
    if (st->has_prev2 && st->prev2_wb == WUI_TK_WB_NUMERIC &&
        uax29_wb_is_mid_num_q(st->eff_wb) && wb == WUI_TK_WB_NUMERIC) {
        return false; /* WB11 */
    }
    if (st->eff_wb == WUI_TK_WB_KATAKANA && wb == WUI_TK_WB_KATAKANA) {
        return false; /* WB13 */
    }
    if ((uax29_wb_is_joiner(st->eff_wb) || st->eff_wb == WUI_TK_WB_EXTENDNUMLET) &&
        wb == WUI_TK_WB_EXTENDNUMLET) {
        return false; /* WB13a */
    }
    if (st->eff_wb == WUI_TK_WB_EXTENDNUMLET && uax29_wb_is_joiner(wb)) {
        return false; /* WB13b */
    }
    if (st->ri_odd && wb == WUI_TK_WB_RI) {
        return false; /* WB15, WB16 */
    }

    bool need_ah = uax29_wb_is_ah(st->eff_wb) && uax29_wb_is_mid_letter_q(wb);
    bool need_hl_dq = st->eff_wb == WUI_TK_WB_HEBREW_LETTER && wb == WUI_TK_WB_DOUBLE_QUOTE;
    bool need_num = st->eff_wb == WUI_TK_WB_NUMERIC && uax29_wb_is_mid_num_q(wb);
    if (need_ah || need_hl_dq || need_num) {
        uint8_t next_wb = uax29_next_non_ignorable(rest);
        if (need_ah && uax29_wb_is_ah(next_wb)) {
            return false; /* WB6 */
        }
        if (need_hl_dq && next_wb == WUI_TK_WB_HEBREW_LETTER) {
            return false; /* WB7b */
        }
        if (need_num && next_wb == WUI_TK_WB_NUMERIC) {
            return false; /* WB12 */
        }
    }
    return true; /* WB999 */
}

void wui_tk_uax29_word_advance(wui_tk_uax29_word_state *st, wui_tk_uax29_prop cur,
                               bool merged_wb4) {
    if (!st) {
        return;
    }
    if ((cur.flags & WUI_TK_UAX29_PROP_IS_WORD) != 0u) {
        st->has_word = true;
    }
    if (!merged_wb4) {
        st->has_prev2 = true;
        st->prev2_wb = st->eff_wb;
        st->eff_wb = cur.wb;
        st->ri_odd = cur.wb == WUI_TK_WB_RI ? !st->ri_odd : false;
    }
    st->raw_prev_wb = cur.wb;
}

void wui_tk_utf8_each_word(wui_tk_str s, wui_tk_utf8_word_fn fn, void *userdata) {
    if (wui_tk_str_is_empty(s) || !fn) {
        return;
    }
    uint32_t cp = 0u;
    size_t step = uax29_decode_next(s, 0u, &cp);
    wui_tk_uax29_word_state st = {0};
    wui_tk_uax29_word_reset(&st, wui_tk_uax29_prop_for(cp));

    size_t seg_start = 0u;
    size_t pos = step;
    while (pos < s.len) {
        step = uax29_decode_next(s, pos, &cp);
        wui_tk_uax29_prop cur = wui_tk_uax29_prop_for(cp);
        wui_tk_str rest = wui_tk_str_from(s.data + pos + step, s.len - (pos + step));
        bool merged_wb4 = false;
        if (wui_tk_uax29_word_should_break(&st, cur, rest, &merged_wb4)) {
            if (!fn(seg_start, pos, st.has_word, userdata)) {
                return;
            }
            seg_start = pos;
            wui_tk_uax29_word_reset(&st, cur);
        } else {
            wui_tk_uax29_word_advance(&st, cur, merged_wb4);
        }
        pos += step;
    }
    fn(seg_start, s.len, st.has_word, userdata);
}

typedef struct uax29_word_move_ctx {
    size_t pos;
    size_t result;
    bool backward;
    bool want_end;
} uax29_word_move_ctx;

static bool uax29_word_move_cb(size_t start, size_t end, bool is_word, void *userdata) {
    uax29_word_move_ctx *ctx = (uax29_word_move_ctx *)userdata;
    if (!is_word) {
        return true;
    }
    if (ctx->backward) {
        if (start < ctx->pos) {
            ctx->result = start;
            return true;
        }
        return false;
    }
    size_t target = ctx->want_end ? end : start;
    if (target > ctx->pos) {
        ctx->result = target;
        return false;
    }
    return true;
}

size_t wui_tk_utf8_next_word(wui_tk_str s, size_t pos) {
    if (wui_tk_str_is_empty(s)) {
        return 0u;
    }
    if (pos >= s.len) {
        return s.len;
    }
    uax29_word_move_ctx ctx = { .pos = pos, .result = s.len, .backward = false, .want_end = false };
    wui_tk_utf8_each_word(s, uax29_word_move_cb, &ctx);
    return ctx.result;
}

size_t wui_tk_utf8_next_word_end(wui_tk_str s, size_t pos) {
    if (wui_tk_str_is_empty(s)) {
        return 0u;
    }
    if (pos >= s.len) {
        return s.len;
    }
    uax29_word_move_ctx ctx = { .pos = pos, .result = s.len, .backward = false, .want_end = true };
    wui_tk_utf8_each_word(s, uax29_word_move_cb, &ctx);
    return ctx.result;
}

size_t wui_tk_utf8_prev_word(wui_tk_str s, size_t pos) {
    if (wui_tk_str_is_empty(s) || pos == 0u) {
        return 0u;
    }
    if (pos > s.len) {
        pos = s.len;
    }
    uax29_word_move_ctx ctx = { .pos = pos, .result = 0u, .backward = true, .want_end = false };
    wui_tk_utf8_each_word(s, uax29_word_move_cb, &ctx);
    return ctx.result;
}

void wui_tk_utf8_grapheme_range(wui_tk_str s, size_t pos, size_t *out_start, size_t *out_end) {
    if (!out_start || !out_end) {
        return;
    }
    if (wui_tk_str_is_empty(s)) {
        *out_start = 0u;
        *out_end = 0u;
        return;
    }
    if (pos > s.len) {
        pos = s.len;
    }
    if (pos == s.len) {
        pos = wui_tk_utf8_prev_grapheme(s, s.len);
    }
    *out_end = wui_tk_utf8_next_grapheme(s, pos);
    *out_start = wui_tk_utf8_prev_grapheme(s, *out_end);
}

typedef struct uax29_word_range_ctx {
    size_t pos;
    size_t start;
    size_t end;
} uax29_word_range_ctx;

static bool uax29_word_range_cb(size_t start, size_t end, bool is_word, void *userdata) {
    (void)is_word;
    uax29_word_range_ctx *ctx = (uax29_word_range_ctx *)userdata;
    if (ctx->pos < start || ctx->pos >= end) {
        return true;
    }
    ctx->start = start;
    ctx->end = end;
    return false;
}

void wui_tk_utf8_word_range(wui_tk_str s, size_t pos, size_t *out_start, size_t *out_end) {
    if (!out_start || !out_end) {
        return;
    }
    if (wui_tk_str_is_empty(s)) {
        *out_start = 0u;
        *out_end = 0u;
        return;
    }
    if (pos > s.len) {
        pos = s.len;
    }
    if (pos == s.len) {
        pos = wui_tk_utf8_prev_grapheme(s, s.len);
    }
    uax29_word_range_ctx ctx = { .pos = pos, .start = 0u, .end = 0u };
    wui_tk_utf8_each_word(s, uax29_word_range_cb, &ctx);
    *out_start = ctx.start;
    *out_end = ctx.end;
}

void wui_tk_utf8_line_range(wui_tk_str s, size_t pos, size_t *out_start, size_t *out_end) {
    if (!out_start || !out_end) {
        return;
    }
    if (wui_tk_str_is_empty(s)) {
        *out_start = 0u;
        *out_end = 0u;
        return;
    }
    if (pos > s.len) {
        pos = s.len;
    }
    if (pos == s.len) {
        pos = wui_tk_utf8_prev_grapheme(s, s.len);
    }
    *out_start = 0u;
    for (size_t i = pos; i > 0u; i--) {
        if (s.data[i - 1u] == '\n') {
            *out_start = i;
            break;
        }
    }
    *out_end = s.len;
    for (size_t i = pos; i < s.len; i++) {
        if (s.data[i] == '\n') {
            *out_end = i + 1u;
            break;
        }
    }
}

static bool uax29_is_wrap_space(uint32_t cp) {
    return cp == '\t' || cp == '-' || cp == 0x2010u ||
           wui_tk_uax29_prop_for(cp).wb == WUI_TK_WB_WSEGSPACE;
}

size_t wui_tk_utf8_break_before(wui_tk_str s, size_t start, size_t limit) {
    if (wui_tk_str_is_empty(s) || start >= limit) {
        return start;
    }
    if (limit > s.len) {
        limit = s.len;
    }
    size_t result = start;
    size_t pos = start;
    /* One more code point reveals whether a combining mark joins the
     * separator at the limit, without scanning the rest of the line. */
    size_t lookahead = s.len - limit < WUI_TK_UTF8_MAX_BYTES ? s.len : limit + WUI_TK_UTF8_MAX_BYTES;
    wui_tk_str bounded = wui_tk_str_from(s.data, lookahead);
    while (pos < limit) {
        uint32_t cp = 0u;
        size_t step = uax29_decode_next(bounded, pos, &cp);
        if (uax29_is_wrap_space(cp)) {
            pos = wui_tk_utf8_cluster_next(bounded, pos, NULL);
            if (pos > limit) break;
            result = pos;
        } else {
            pos += step;
        }
    }
    return result;
}

int wui_tk_utf8_run_next(wui_tk_str s, uint32_t *out_cp, int32_t *out_cells) {
    if (wui_tk_str_is_empty(s)) {
        if (out_cp) {
            *out_cp = 0u;
        }
        if (out_cells) {
            *out_cells = 0;
        }
        return 0;
    }
    unsigned char b0 = (unsigned char)s.data[0];
    if (b0 >= 0x20u && b0 <= 0x7Eu) {
        if (out_cp) {
            *out_cp = b0;
        }
        if (out_cells) {
            *out_cells = 1;
        }
        return 1;
    }
    uint32_t cp = 0u;
    int n = wui_tk_utf8_decode_one(s, &cp);
    if (n <= 0) {
        cp = 0xFFFDu;
        n = 1;
    }
    int w = wui_tk_unicode_width(cp);
    if (w < 0) {
        cp = 0xFFFDu;
        w = 1;
    }
    if (out_cp) {
        *out_cp = cp;
    }
    if (out_cells) {
        *out_cells = (int32_t)w;
    }
    return n;
}

int32_t wui_tk_utf8_run_cells(wui_tk_str s) {
    if (wui_tk_str_is_empty(s)) {
        return 0;
    }
    size_t off = 0u;
    int32_t cells = 0;
    while (off < s.len) {
        wui_tk_str rem = wui_tk_str_from(s.data + off, s.len - off);
        size_t span = wui_tk_utf8_printable_span(rem, 0x7Fu);
        if (span > 0u) {
            if (span > (size_t)(INT32_MAX - cells)) {
                return INT32_MAX;
            }
            cells += (int32_t)span;
            off += span;
            if (off >= s.len) {
                break;
            }
            rem = wui_tk_str_from(s.data + off, s.len - off);
        }
        uint32_t cp = 0u;
        int32_t w = 0;
        int n = wui_tk_utf8_run_next(rem, &cp, &w);
        if (n <= 0) {
            break;
        }
        off += (size_t)n;
        if (w > 0 && w > INT32_MAX - cells) {
            return INT32_MAX;
        }
        cells += w;
    }
    return cells;
}

size_t wui_tk_utf8_cluster_next(wui_tk_str s, size_t pos, int *out_cells) {
    if (wui_tk_str_is_empty(s) || pos >= s.len) {
        if (out_cells) {
            *out_cells = 0;
        }
        return wui_tk_str_is_empty(s) ? 0u : s.len;
    }
    unsigned char b0 = (unsigned char)s.data[pos];
    if (b0 >= 0x20u && b0 <= 0x7Eu &&
        (pos + 1u == s.len || (unsigned char)s.data[pos + 1u] < 0x80u)) {
        if (out_cells) {
            *out_cells = 1;
        }
        return pos + 1u;
    }
    size_t end = wui_tk_utf8_next_grapheme(s, pos);
    if (out_cells) {
        *out_cells = (int)wui_tk_utf8_run_cells(wui_tk_str_from(s.data + pos, end - pos));
    }
    return end;
}

/* A known cluster boundary resets all grapheme state. Starting there avoids
 * rereading a growing prefix, even in a long run of regional indicators. */
static size_t uax29_cluster_from_boundary(wui_tk_str s, size_t off, int *cells) {
    return off + wui_tk_utf8_cluster_next(wui_tk_str_from(s.data + off, s.len - off), 0u, cells);
}

size_t wui_tk_utf8_fit_cells_ex(wui_tk_str s, int cap_cells, int32_t *out_cells);

size_t wui_tk_utf8_fit_cells_ex(wui_tk_str s, int cap_cells, int32_t *out_cells) {
    if (wui_tk_str_is_empty(s) || cap_cells <= 0) {
        if (out_cells) {
            *out_cells = 0;
        }
        return 0u;
    }
    size_t span = wui_tk_utf8_printable_span(s, 0x7Fu);
    if (span == s.len) {
        size_t fit = (size_t)cap_cells < s.len ? (size_t)cap_cells : s.len;
        if (out_cells) {
            *out_cells = (int32_t)fit;
        }
        return fit;
    }
    size_t off = 0u;
    int used = 0;
    if (span > 0u) {
        /* When the byte at span is non-ASCII (>= 0x80), the preceding ASCII byte may
         * start a multi-codepoint grapheme cluster (e.g. 'a' + combining mark), so
         * leave it for UAX #29 clustering. */
        size_t safe = ((unsigned char)s.data[span] < 0x80u) ? span : (span - 1u);
        if (safe > 0u) {
            size_t take = safe < (size_t)cap_cells ? safe : (size_t)cap_cells;
            off = take;
            used = (int)take;
            if (off < span && used == cap_cells) {
                /* Next byte is printable ASCII (width >= 1), so no more clusters can fit. */
                if (out_cells) {
                    *out_cells = (int32_t)used;
                }
                return off;
            }
        }
    }
    while (off < s.len) {
        int cells = 0;
        size_t next = uax29_cluster_from_boundary(s, off, &cells);
        if (cells > cap_cells - used) {
            break;
        }
        used += cells;
        off = next;
    }
    if (out_cells) {
        *out_cells = (int32_t)used;
    }
    return off;
}

size_t wui_tk_utf8_fit_cells(wui_tk_str s, int cap_cells) {
    return wui_tk_utf8_fit_cells_ex(s, cap_cells, NULL);
}

size_t wui_tk_utf8_offset_at_x(wui_tk_str s, int32_t rel_x, int32_t cell_advance) {
    if (wui_tk_str_is_empty(s)) {
        return 0u;
    }
    size_t off = 0u;
    int64_t left = 0;
    while (off < s.len) {
        int cells = 0;
        size_t next = uax29_cluster_from_boundary(s, off, &cells);
        int64_t width = (int64_t)cells * (int64_t)cell_advance;
        if ((int64_t)rel_x < left + (width + 1) / 2) {
            break;
        }
        left += width;
        off = next;
    }
    return off;
}
