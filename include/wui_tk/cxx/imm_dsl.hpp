/* Header-only C++20 immediate-mode DSL matching AutoEdit UI toolkit conventions. */

#ifndef WUI_TK_CXX_IMM_DSL_HPP
#define WUI_TK_CXX_IMM_DSL_HPP

#include "wui_tk/audit.h"
#include "wui_tk/chrome.h"
#include "wui_tk/cxx/base.hpp"
#include "wui_tk/cxx/render.hpp"
#include "wui_tk/cxx/scene.hpp"
#include "wui_tk/cxx/ui.hpp"
#include "wui_tk/icons.h"

#if defined(__has_include)
#  if __has_include("wui_tk/dialog.h") && __has_include("wui_tk/host_sdl3.h")
#    include "wui_tk/cxx/sdl3.hpp"
#    define WUI_TK_DSL_HAS_SDL3 1
#  else
#    define WUI_TK_DSL_HAS_SDL3 0
#  endif
#else
#  define WUI_TK_DSL_HAS_SDL3 0
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

struct SDL_Window;
union SDL_Event;

namespace wui_tk {

/* ============================================================================
 * 1. Geometry, Packed Color, Identifiers, and Scene Primitives
 * ============================================================================ */

struct Vec2 {
    float X = 0.0f;
    float Y = 0.0f;

    constexpr Vec2() = default;
    constexpr Vec2(float x, float y) : X(x), Y(y) {}
    constexpr Vec2(wui_tk_vec2f v) : X(v.x), Y(v.y) {}

    [[nodiscard]] constexpr operator wui_tk_vec2f() const noexcept { return wui_tk_vec2f{ X, Y }; }
    [[nodiscard]] constexpr Vec2 operator+(const Vec2 &other) const noexcept {
        return { X + other.X, Y + other.Y };
    }
    [[nodiscard]] constexpr Vec2 operator-(const Vec2 &other) const noexcept {
        return { X - other.X, Y - other.Y };
    }
    [[nodiscard]] constexpr Vec2 operator*(float scale) const noexcept {
        return { X * scale, Y * scale };
    }
    [[nodiscard]] constexpr bool operator==(const Vec2 &) const = default;
};

struct Vec4 {
    float R = 0.0f;
    float G = 0.0f;
    float B = 0.0f;
    float A = 1.0f;

    constexpr Vec4() = default;
    constexpr Vec4(float r, float g, float b, float a = 1.0f) : R(r), G(g), B(b), A(a) {}
    [[nodiscard]] constexpr bool operator==(const Vec4 &) const = default;
};

struct RectF {
    float MinX = 0.0f;
    float MinY = 0.0f;
    float MaxX = 0.0f;
    float MaxY = 0.0f;

    constexpr RectF() = default;
    constexpr RectF(float min_x, float min_y, float max_x, float max_y)
        : MinX(min_x), MinY(min_y), MaxX(max_x), MaxY(max_y) {}
    constexpr RectF(Vec2 min, Vec2 max)
        : MinX(min.X), MinY(min.Y), MaxX(max.X), MaxY(max.Y) {}
    constexpr RectF(wui_tk_rect2f r)
        : MinX(r.x), MinY(r.y), MaxX(r.x + r.width), MaxY(r.y + r.height) {}

    [[nodiscard]] constexpr operator wui_tk_rect2f() const noexcept {
        return wui_tk_rect2f{ MinX, MinY, MaxX - MinX, MaxY - MinY };
    }

    [[nodiscard]] constexpr Vec2 GetMin() const noexcept { return { MinX, MinY }; }
    [[nodiscard]] constexpr Vec2 GetMax() const noexcept { return { MaxX, MaxY }; }
    [[nodiscard]] constexpr float GetWidth() const noexcept { return MaxX - MinX; }
    [[nodiscard]] constexpr float GetHeight() const noexcept { return MaxY - MinY; }
    [[nodiscard]] constexpr float GetCenterX() const noexcept { return (MinX + MaxX) * 0.5f; }
    [[nodiscard]] constexpr float GetCenterY() const noexcept { return (MinY + MaxY) * 0.5f; }
    [[nodiscard]] constexpr Vec2 GetCenter() const noexcept { return { GetCenterX(), GetCenterY() }; }
    [[nodiscard]] constexpr bool IsEmpty() const noexcept { return !(MinX < MaxX) || !(MinY < MaxY); }

    [[nodiscard]] constexpr bool Contains(float x, float y) const noexcept {
        return x >= MinX && x <= MaxX && y >= MinY && y <= MaxY;
    }
    [[nodiscard]] constexpr bool Contains(Vec2 point) const noexcept { return Contains(point.X, point.Y); }

    [[nodiscard]] constexpr bool Overlaps(const RectF &other) const noexcept {
        return MinX < other.MaxX && MaxX > other.MinX && MinY < other.MaxY && MaxY > other.MinY;
    }

    [[nodiscard]] constexpr RectF ClippedTo(const RectF &clip) const noexcept {
        return {
            std::max(MinX, clip.MinX),
            std::max(MinY, clip.MinY),
            std::min(MaxX, clip.MaxX),
            std::min(MaxY, clip.MaxY)
        };
    }

    [[nodiscard]] constexpr bool operator==(const RectF &) const = default;
};

using ColorRgba8 = uint32_t;

[[nodiscard]] constexpr ColorRgba8 PackRgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) noexcept {
    return static_cast<uint32_t>(r) |
           (static_cast<uint32_t>(g) << 8) |
           (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(a) << 24);
}

[[nodiscard]] constexpr uint8_t UnpackRed(ColorRgba8 color) noexcept {
    return static_cast<uint8_t>(color & 0xFFu);
}
[[nodiscard]] constexpr uint8_t UnpackGreen(ColorRgba8 color) noexcept {
    return static_cast<uint8_t>((color >> 8) & 0xFFu);
}
[[nodiscard]] constexpr uint8_t UnpackBlue(ColorRgba8 color) noexcept {
    return static_cast<uint8_t>((color >> 16) & 0xFFu);
}
[[nodiscard]] constexpr uint8_t UnpackAlpha(ColorRgba8 color) noexcept {
    return static_cast<uint8_t>((color >> 24) & 0xFFu);
}

[[nodiscard]] constexpr wui_tk_color ToWuiColor(ColorRgba8 color) noexcept {
    return wui_tk_color{ UnpackRed(color), UnpackGreen(color), UnpackBlue(color), UnpackAlpha(color) };
}

[[nodiscard]] constexpr ColorRgba8 FromWuiColor(wui_tk_color color) noexcept {
    return PackRgba(color.r, color.g, color.b, color.a);
}

inline constexpr ColorRgba8 ColorTransparent = PackRgba(0, 0, 0, 0);
inline constexpr ColorRgba8 ColorBlack = PackRgba(0, 0, 0, 255);
inline constexpr ColorRgba8 ColorWhite = PackRgba(255, 255, 255, 255);

[[nodiscard]] inline float SrgbByteToLinear(uint8_t channel) noexcept {
    return wui_tk_srgb_u8_to_linear(channel);
}

[[nodiscard]] inline float RelativeLuminance(ColorRgba8 color) noexcept {
    return wui_tk_relative_luminance(ToWuiColor(color));
}

[[nodiscard]] inline float ContrastRatio(ColorRgba8 a, ColorRgba8 b) noexcept {
    return wui_tk_contrast_ratio(ToWuiColor(a), ToWuiColor(b));
}

using UiId = wui_tk_id;
inline constexpr UiId UiIdSeed = UINT64_C(14695981039346656037);

[[nodiscard]] constexpr UiId HashUiId(std::string_view text, UiId seed = UiIdSeed) noexcept {
    UiId hash = seed;
    for (unsigned char byte : text) {
        hash ^= static_cast<UiId>(byte);
        hash *= UINT64_C(1099511628211);
    }
    return hash == 0 ? 1 : hash;
}

[[nodiscard]] constexpr UiId HashUiInt(int64_t value, UiId seed = UiIdSeed) noexcept {
    const uint64_t bits = static_cast<uint64_t>(value);
    UiId hash = seed;
    for (int i = 0; i < 8; i++) {
        hash ^= (bits >> (i * 8)) & 0xFFu;
        hash *= UINT64_C(1099511628211);
    }
    return hash == 0 ? 1 : hash;
}

struct UiParsedLabel {
    std::string_view Display;
    std::string_view IdText;
    bool GlobalScope = false;
};

[[nodiscard]] constexpr UiParsedLabel SplitUiLabel(std::string_view raw) noexcept {
    const size_t triple = raw.find("###");
    if (triple != std::string_view::npos) {
        return { raw.substr(0, triple), raw.substr(triple + 3), true };
    }
    const size_t pair = raw.find("##");
    if (pair != std::string_view::npos) {
        return { raw.substr(0, pair), raw, false };
    }
    return { raw, raw, false };
}

enum class UiMouseButton : uint8_t {
    Left = 0,
    Right = 1,
    Middle = 2,
    Count = 3
};

enum class UiCursor : uint8_t {
    Arrow = WUI_TK_CURSOR_ARROW,
    TextInput = WUI_TK_CURSOR_TEXT_INPUT,
    ResizeAll = WUI_TK_CURSOR_RESIZE_ALL,
    ResizeNS = WUI_TK_CURSOR_RESIZE_NS,
    ResizeEW = WUI_TK_CURSOR_RESIZE_EW,
    ResizeNESW = WUI_TK_CURSOR_RESIZE_NESW,
    ResizeNWSE = WUI_TK_CURSOR_RESIZE_NWSE,
    Hand = WUI_TK_CURSOR_HAND,
    NotAllowed = WUI_TK_CURSOR_NOT_ALLOWED
};

enum UiModFlags : uint8_t {
    UiMod_None = 0,
    UiMod_Ctrl = WUI_TK_MOD_CTRL,
    UiMod_Shift = WUI_TK_MOD_SHIFT,
    UiMod_Alt = WUI_TK_MOD_ALT,
    UiMod_Super = WUI_TK_MOD_SUPER
};

enum UiInputTextFlags : uint32_t {
    UiInputText_None = 0,
    UiInputText_EnterReturnsTrue = WUI_TK_INPUT_ENTER_RETURNS_TRUE,
    UiInputText_AutoSelectAll = WUI_TK_INPUT_AUTO_SELECT_ALL,
    UiInputText_ReadOnly = WUI_TK_INPUT_READ_ONLY,
    UiInputText_Multiline = WUI_TK_INPUT_MULTILINE,
    UiInputText_WordWrap = 1u << 4
};

enum UiSliderFlags : uint32_t {
    UiSlider_None = 0,
    UiSlider_AlwaysClamp = WUI_TK_SCRUB_ALWAYS_CLAMP,
    UiSlider_Logarithmic = 1u << 1
};

enum class UiPrimitiveKind : uint8_t {
    SolidRect = WUI_TK_PRIM_SOLID_RECT,
    Textured = WUI_TK_PRIM_TEXTURED,
    Glyph = WUI_TK_PRIM_GLYPH,
    Shadow = WUI_TK_PRIM_SHADOW,
    Chevron = WUI_TK_PRIM_CHEVRON,
    Spinner = WUI_TK_PRIM_SPINNER,
    PlayheadCap = WUI_TK_PRIM_PLAYHEAD_CAP,
    WaveformRect = WUI_TK_PRIM_WAVEFORM_RECT
};

enum class UiEasing : uint8_t {
    Linear = WUI_TK_EASING_LINEAR,
    EaseOutCubic = WUI_TK_EASING_EASE_OUT_CUBIC,
    EaseInOut = WUI_TK_EASING_EASE_IN_OUT,
    SpringSnappy = WUI_TK_EASING_SPRING_SNAPPY,
    SpringBouncy = WUI_TK_EASING_SPRING_BOUNCY
};

enum UiCornerMask : uint8_t {
    UiCorner_None = WUI_TK_CORNER_NONE,
    UiCorner_TopLeft = WUI_TK_CORNER_TOP_LEFT,
    UiCorner_TopRight = WUI_TK_CORNER_TOP_RIGHT,
    UiCorner_BottomRight = WUI_TK_CORNER_BOTTOM_RIGHT,
    UiCorner_BottomLeft = WUI_TK_CORNER_BOTTOM_LEFT,
    UiCorner_All = WUI_TK_CORNER_ALL
};

inline constexpr uint8_t UiTexSlotGlyphAtlas = static_cast<uint8_t>(WUI_TK_TEX_SLOT_GLYPH_ATLAS);
inline constexpr uint8_t UiTexSlotFirstDynamic = static_cast<uint8_t>(WUI_TK_TEX_SLOT_FIRST_DYNAMIC);
inline constexpr uint8_t UiTexSlotProgramMonitor = static_cast<uint8_t>(WUI_TK_TEX_SLOT_PROGRAM_MONITOR);
inline constexpr uint8_t UiTexSlotSourceMonitor = static_cast<uint8_t>(WUI_TK_TEX_SLOT_SOURCE_MONITOR);
inline constexpr uint8_t UiTexSlotThumbnailArray = static_cast<uint8_t>(WUI_TK_TEX_SLOT_THUMBNAIL_ARRAY);
inline constexpr size_t UiMaxTransforms = WUI_TK_MAX_TRANSFORMS;
inline constexpr size_t UiMaxClipRects = WUI_TK_MAX_CLIP_RECTS;

struct alignas(16) UiInstance {
    float X = 0.0f;
    float Y = 0.0f;
    float Width = 0.0f;
    float Height = 0.0f;

    float DeltaX = 0.0f;
    float DeltaY = 0.0f;
    uint16_t UvMinX = 0;
    uint16_t UvMinY = 0;
    uint16_t UvMaxX = 65535;
    uint16_t UvMaxY = 65535;

    ColorRgba8 FillFrom = 0;
    ColorRgba8 FillTo = 0;
    ColorRgba8 BorderFrom = 0;
    ColorRgba8 BorderTo = 0;

    uint32_t AnimStartMs = 0;
    uint16_t AnimDurationMs = 0;
    uint16_t RadiusQ4 = 0;
    uint16_t BorderWidthQ4 = 0;
    int8_t AngleFromDeg2 = 0;
    int8_t AngleToDeg2 = 0;
    uint8_t TransformSlot = 0;
    uint8_t ClipSlot = 0;
    uint8_t KindAndCorners = static_cast<uint8_t>(UiCorner_All << 4);
    uint8_t EasingAndTexture = 0;
};

struct alignas(16) UiTransform {
    float ScaleX = 1.0f;
    float ScaleY = 1.0f;
    float TranslateX = 0.0f;
    float TranslateY = 0.0f;
    float OriginX = 0.0f;
    float OriginY = 0.0f;
    float Opacity = 1.0f;
    uint32_t Flags = 0;
};

struct alignas(16) UiClipRect {
    float MinX = 0.0f;
    float MinY = 0.0f;
    float MaxX = 32768.0f;
    float MaxY = 32768.0f;
};

struct alignas(16) UiWaveformDraw {
    uint32_t SampleOffset = 0;
    uint32_t SampleCount = 0;
    float SourceStartSample = 0.0f;
    float SamplesPerLogicalPx = 1.0f;
};

struct alignas(16) UiPushConstants {
    float InvViewportWidth = 0.0f;
    float InvViewportHeight = 0.0f;
    float DevicePixelRatio = 1.0f;
    uint32_t FrameTimeMs = 0;
};

static_assert(sizeof(UiInstance) == 64);
static_assert(sizeof(UiInstance) == sizeof(wui_tk_instance));
static_assert(offsetof(UiInstance, KindAndCorners) == offsetof(wui_tk_instance, kind_and_corners));
static_assert(offsetof(UiInstance, EasingAndTexture) == offsetof(wui_tk_instance, easing_and_texture));
static_assert(sizeof(UiTransform) == 32);
static_assert(sizeof(UiClipRect) == 16);
static_assert(sizeof(UiClipRect) == sizeof(wui_tk_clip_rect));
static_assert(sizeof(UiWaveformDraw) == 16);
static_assert(sizeof(UiWaveformDraw) == sizeof(wui_tk_waveform_draw));
static_assert(sizeof(UiPushConstants) == 16);
static_assert(sizeof(UiPushConstants) == sizeof(wui_tk_push_constants));

[[nodiscard]] constexpr wui_tk_instance ToWuiInstance(const UiInstance &inst) noexcept {
    return wui_tk_instance{
        inst.X, inst.Y, inst.Width, inst.Height,
        inst.DeltaX, inst.DeltaY,
        inst.UvMinX, inst.UvMinY, inst.UvMaxX, inst.UvMaxY,
        ToWuiColor(inst.FillFrom), ToWuiColor(inst.FillTo),
        ToWuiColor(inst.BorderFrom), ToWuiColor(inst.BorderTo),
        inst.AnimStartMs, inst.AnimDurationMs, inst.RadiusQ4, inst.BorderWidthQ4,
        inst.AngleFromDeg2, inst.AngleToDeg2, inst.TransformSlot, inst.ClipSlot,
        inst.KindAndCorners, inst.EasingAndTexture
    };
}

[[nodiscard]] constexpr UiInstance FromWuiInstance(const wui_tk_instance &inst) noexcept {
    UiInstance out{};
    out.X = inst.x;
    out.Y = inst.y;
    out.Width = inst.width;
    out.Height = inst.height;
    out.DeltaX = inst.delta_x;
    out.DeltaY = inst.delta_y;
    out.UvMinX = inst.uv_min_x;
    out.UvMinY = inst.uv_min_y;
    out.UvMaxX = inst.uv_max_x;
    out.UvMaxY = inst.uv_max_y;
    out.FillFrom = FromWuiColor(inst.fill_from);
    out.FillTo = FromWuiColor(inst.fill_to);
    out.BorderFrom = FromWuiColor(inst.border_from);
    out.BorderTo = FromWuiColor(inst.border_to);
    out.AnimStartMs = inst.anim_start_ms;
    out.AnimDurationMs = inst.anim_duration_ms;
    out.RadiusQ4 = inst.radius_q4;
    out.BorderWidthQ4 = inst.border_width_q4;
    out.AngleFromDeg2 = inst.angle_from_deg2;
    out.AngleToDeg2 = inst.angle_to_deg2;
    out.TransformSlot = inst.transform_slot;
    out.ClipSlot = inst.clip_slot;
    out.KindAndCorners = inst.kind_and_corners;
    out.EasingAndTexture = inst.easing_and_texture;
    return out;
}

[[nodiscard]] inline wui_tk_xform ToWuiXform(const UiTransform &xf) noexcept {
    wui_tk_xform out{};
    out.xx = xf.ScaleX - 1.0f;
    out.yy = xf.ScaleY - 1.0f;
    out.dx = (1.0f - xf.ScaleX) * xf.OriginX + xf.TranslateX;
    out.dy = (1.0f - xf.ScaleY) * xf.OriginY + xf.TranslateY;
    out.fade = 1.0f - std::clamp(xf.Opacity, 0.0f, 1.0f);
    return out;
}

[[nodiscard]] inline UiTransform FromWuiXform(wui_tk_xform xf) noexcept {
    UiTransform out{};
    out.ScaleX = 1.0f + xf.xx;
    out.ScaleY = 1.0f + xf.yy;
    out.TranslateX = xf.dx;
    out.TranslateY = xf.dy;
    out.OriginX = 0.0f;
    out.OriginY = 0.0f;
    out.Opacity = wui_tk_xform_opacity(xf);
    return out;
}

[[nodiscard]] constexpr uint8_t PackKindAndCorners(UiPrimitiveKind kind, uint8_t corners = UiCorner_All) noexcept {
    return static_cast<uint8_t>((static_cast<uint8_t>(kind) & 0x0Fu) | ((corners & 0x0Fu) << 4));
}

[[nodiscard]] constexpr UiPrimitiveKind UnpackPrimitiveKind(uint8_t packed) noexcept {
    return static_cast<UiPrimitiveKind>(packed & 0x0Fu);
}

[[nodiscard]] constexpr uint8_t UnpackCornerMask(uint8_t packed) noexcept {
    return static_cast<uint8_t>((packed >> 4) & 0x0Fu);
}

[[nodiscard]] constexpr uint8_t PackEasingAndTexture(UiEasing easing, uint8_t textureSlot = 0) noexcept {
    return static_cast<uint8_t>((static_cast<uint8_t>(easing) & 0x07u) | ((textureSlot & 0x1Fu) << 3));
}

[[nodiscard]] constexpr UiEasing UnpackUiEasing(uint8_t packed) noexcept {
    return static_cast<UiEasing>(packed & 0x07u);
}

[[nodiscard]] constexpr uint8_t UnpackTextureSlot(uint8_t packed) noexcept {
    return static_cast<uint8_t>((packed >> 3) & 0x1Fu);
}

[[nodiscard]] inline uint16_t ToFixedQ4(float pixels) noexcept { return wui_tk_to_fixed_q4(pixels); }
[[nodiscard]] constexpr float FromFixedQ4(uint16_t q4) noexcept { return static_cast<float>(q4) / 16.0f; }
[[nodiscard]] inline uint16_t ToUnorm16(float uv) noexcept { return wui_tk_to_unorm16(uv); }
[[nodiscard]] constexpr float FromUnorm16(uint16_t value) noexcept {
    return static_cast<float>(value) / 65535.0f;
}

struct UiWindowSceneView {
    struct SDL_Window *Window = nullptr;
    float LogicalWidth = 0.0f;
    float LogicalHeight = 0.0f;
    float DevicePixelRatio = 1.0f;
    uint32_t FrameTimeMs = 0;
    ColorRgba8 ClearColor = PackRgba(17, 17, 18, 255);

    std::span<const UiInstance> Instances;
    std::span<const UiTransform> Transforms;
    std::span<const UiClipRect> ClipRects;
    std::span<const UiWaveformDraw> WaveformDraws;
    std::span<const uint16_t> WaveformPeaks;

    bool HasActiveGpuTransitions = false;
    uint32_t TransitionsEndMs = 0;
    const void *LateLatchPlayer = nullptr;
    int LateLatchPlayheadTransformSlot = -1;
    double LateLatchScrollFrame = 0.0;
    double LateLatchPixelsPerFrame = 0.0;
    float LateLatchLanesLeft = 0.0f;
    const wui_tk_scene *RawScene = nullptr;
};

/* ============================================================================
 * 2. Motion, Springs, Animation Tables, and Audio Meter Ballistics
 * ============================================================================ */

enum class UiMotionPreset : uint8_t {
    Snappy = WUI_TK_MOTION_SNAPPY,
    Expressive = WUI_TK_MOTION_EXPRESSIVE,
    Off = WUI_TK_MOTION_OFF
};

[[nodiscard]] inline std::string_view GetUiMotionPresetName(UiMotionPreset preset) noexcept {
    return to_sv(wui_tk_motion_preset_name(static_cast<wui_tk_motion_preset>(preset)));
}

[[nodiscard]] inline std::optional<UiMotionPreset> ParseUiMotionPreset(std::string_view text) noexcept {
    wui_tk_motion_preset out = WUI_TK_MOTION_SNAPPY;
    if (!wui_tk_motion_preset_parse(to_str(text), &out)) {
        return std::nullopt;
    }
    return static_cast<UiMotionPreset>(out);
}

[[nodiscard]] inline float EvaluateUiEasing(UiEasing easing, float t) noexcept {
    return wui_tk_easing_eval(static_cast<wui_tk_easing>(easing), t);
}

[[nodiscard]] inline uint16_t GetTransitionDurationMs(
    UiMotionPreset preset,
    uint16_t snappyMs,
    uint16_t expressiveMs) noexcept {
    return wui_tk_motion_duration_ms(
        static_cast<wui_tk_motion_preset>(preset), snappyMs, expressiveMs);
}

[[nodiscard]] inline UiEasing SelectMotionEasing(
    UiMotionPreset preset,
    bool allowBounce = false) noexcept {
    return static_cast<UiEasing>(
        wui_tk_motion_easing(static_cast<wui_tk_motion_preset>(preset), allowBounce));
}

[[nodiscard]] inline ColorRgba8 LerpColorRgba8(ColorRgba8 from, ColorRgba8 to, float t) noexcept {
    return FromWuiColor(wui_tk_color_lerp(ToWuiColor(from), ToWuiColor(to), t));
}

struct UiColorTransition {
    ColorRgba8 From = 0;
    ColorRgba8 To = 0;
    uint32_t StartMs = 0;
    uint16_t DurationMs = 0;
    UiEasing Easing = UiEasing::EaseOutCubic;
    bool Initialized = false;

    [[nodiscard]] ColorRgba8 Sample(uint32_t nowMs) const noexcept {
        const wui_tk_color_anim ca = to_raw();
        return FromWuiColor(wui_tk_color_anim_sample(&ca, nowMs));
    }

    void Retarget(
        ColorRgba8 target,
        uint32_t nowMs,
        uint16_t durationMs,
        UiEasing easing = UiEasing::EaseOutCubic) noexcept {
        wui_tk_color_anim ca = to_raw();
        wui_tk_color_anim_retarget(
            &ca, ToWuiColor(target), nowMs, durationMs, static_cast<wui_tk_easing>(easing));
        from_raw(ca);
    }

    [[nodiscard]] bool IsActive(uint32_t nowMs) const noexcept {
        const wui_tk_color_anim ca = to_raw();
        return wui_tk_color_anim_is_active(&ca, nowMs);
    }

private:
    wui_tk_color_anim to_raw() const noexcept {
        wui_tk_color_anim ca{};
        ca.from = ToWuiColor(From);
        ca.to = ToWuiColor(To);
        ca.start_ms = StartMs;
        ca.duration_ms = DurationMs;
        ca.easing = static_cast<uint8_t>(Easing);
        ca.initialized = Initialized;
        return ca;
    }

    void from_raw(const wui_tk_color_anim &ca) noexcept {
        From = FromWuiColor(ca.from);
        To = FromWuiColor(ca.to);
        StartMs = ca.start_ms;
        DurationMs = ca.duration_ms;
        Easing = static_cast<UiEasing>(ca.easing);
        Initialized = ca.initialized;
    }
};

struct UiScalarTransition {
    float OffsetAtStart = 0.0f;
    float Target = 0.0f;
    uint32_t StartMs = 0;
    uint16_t DurationMs = 0;
    UiEasing Easing = UiEasing::SpringSnappy;
    bool Initialized = false;

    [[nodiscard]] float Sample(uint32_t nowMs) const noexcept {
        const wui_tk_scalar_anim sa = to_raw();
        return wui_tk_scalar_anim_sample(&sa, nowMs);
    }

    [[nodiscard]] float SampleOffset(uint32_t nowMs) const noexcept {
        const wui_tk_scalar_anim sa = to_raw();
        return wui_tk_scalar_anim_sample_offset(&sa, nowMs);
    }

    void Retarget(
        float target,
        uint32_t nowMs,
        uint16_t durationMs,
        UiEasing easing = UiEasing::SpringSnappy) noexcept {
        wui_tk_scalar_anim sa = to_raw();
        wui_tk_scalar_anim_retarget(
            &sa, target, nowMs, durationMs, static_cast<wui_tk_easing>(easing));
        from_raw(sa);
    }

    [[nodiscard]] bool IsActive(uint32_t nowMs) const noexcept {
        const wui_tk_scalar_anim sa = to_raw();
        return wui_tk_scalar_anim_is_active(&sa, nowMs);
    }

private:
    wui_tk_scalar_anim to_raw() const noexcept {
        wui_tk_scalar_anim sa{};
        sa.offset_at_start = OffsetAtStart;
        sa.target = Target;
        sa.start_ms = StartMs;
        sa.duration_ms = DurationMs;
        sa.easing = static_cast<uint8_t>(Easing);
        sa.initialized = Initialized;
        return sa;
    }

    void from_raw(const wui_tk_scalar_anim &sa) noexcept {
        OffsetAtStart = sa.offset_at_start;
        Target = sa.target;
        StartMs = sa.start_ms;
        DurationMs = sa.duration_ms;
        Easing = static_cast<UiEasing>(sa.easing);
        Initialized = sa.initialized;
    }
};

struct UiSpring1D {
    float Position = 0.0f;
    float Velocity = 0.0f;
    float Target = 0.0f;
    bool Initialized = false;

    void Snap(float value) noexcept {
        wui_tk_spring_state st = to_raw();
        wui_tk_spring_snap(&st, value);
        from_raw(st);
    }

    void SetTarget(float target) noexcept {
        wui_tk_spring_state st = to_raw();
        wui_tk_spring_set_target(&st, target);
        from_raw(st);
    }

    bool Step(
        float dtSeconds,
        UiMotionPreset preset,
        bool allowBounce = false,
        float settleEpsilon = 0.25f) noexcept {
        wui_tk_spring_state st = to_raw();
        const bool moved = wui_tk_spring_step_preset(
            &st, static_cast<wui_tk_motion_preset>(preset), allowBounce, dtSeconds, settleEpsilon);
        from_raw(st);
        return moved;
    }

    [[nodiscard]] bool IsSettled(float epsilon = 0.25f) const noexcept {
        const wui_tk_spring_state st = to_raw();
        return wui_tk_spring_is_settled(&st, epsilon);
    }

private:
    wui_tk_spring_state to_raw() const noexcept {
        wui_tk_spring_state st{};
        st.position = Position;
        st.velocity = Velocity;
        st.target = Target;
        st.initialized = Initialized;
        return st;
    }

    void from_raw(const wui_tk_spring_state &st) noexcept {
        Position = st.position;
        Velocity = st.velocity;
        Target = st.target;
        Initialized = st.initialized;
    }
};

struct UiSpring2D {
    UiSpring1D X;
    UiSpring1D Y;

    void Snap(Vec2 value) noexcept {
        X.Snap(value.X);
        Y.Snap(value.Y);
    }
    void SetTarget(Vec2 target) noexcept {
        X.SetTarget(target.X);
        Y.SetTarget(target.Y);
    }
    [[nodiscard]] Vec2 GetPosition() const noexcept { return { X.Position, Y.Position }; }
    bool Step(
        float dtSeconds,
        UiMotionPreset preset,
        bool allowBounce = false,
        float settleEpsilon = 0.25f) noexcept {
        const bool mx = X.Step(dtSeconds, preset, allowBounce, settleEpsilon);
        const bool my = Y.Step(dtSeconds, preset, allowBounce, settleEpsilon);
        return mx || my;
    }
    [[nodiscard]] bool IsSettled(float epsilon = 0.25f) const noexcept {
        return X.IsSettled(epsilon) && Y.IsSettled(epsilon);
    }
};

struct AudioMeterBallistics {
    float DisplayLinear = 0.0f;
    float PeakHoldLinear = 0.0f;
    float PeakHoldRemainingSeconds = 0.0f;
    bool Clipped = false;

    void Update(float currentPeakLinear, float dtSeconds) noexcept {
        wui_tk_meter_ballistics m{ DisplayLinear, PeakHoldLinear, PeakHoldRemainingSeconds, Clipped };
        wui_tk_meter_ballistics_update(&m, currentPeakLinear, dtSeconds);
        DisplayLinear = m.display_linear;
        PeakHoldLinear = m.peak_hold_linear;
        PeakHoldRemainingSeconds = m.peak_hold_remaining_s;
        Clipped = m.clipped;
    }

    void ResetClip() noexcept { Clipped = false; }

    [[nodiscard]] bool IsAnimating(float currentPeakLinear) const noexcept {
        const wui_tk_meter_ballistics m{ DisplayLinear, PeakHoldLinear, PeakHoldRemainingSeconds, Clipped };
        return wui_tk_meter_ballistics_is_animating(&m, currentPeakLinear);
    }
};

class UiWidgetAnimTable {
public:
    UiWidgetAnimTable() noexcept : m_owning(true) { wui_tk_anim_table_init(&m_owned); }
    explicit UiWidgetAnimTable(wui_tk_anim_table *borrowed) noexcept
        : m_borrowed(borrowed), m_owning(false) {}

    ~UiWidgetAnimTable() noexcept {
        if (m_owning) {
            wui_tk_anim_table_destroy(&m_owned);
        }
    }

    UiWidgetAnimTable(const UiWidgetAnimTable &) = delete;
    UiWidgetAnimTable &operator=(const UiWidgetAnimTable &) = delete;

    void RebindBorrowed(wui_tk_anim_table *borrowed) noexcept {
        if (m_owning) {
            wui_tk_anim_table_destroy(&m_owned);
            m_owning = false;
        }
        m_borrowed = borrowed;
    }

    void BeginFrame(uint64_t frameIndex, uint32_t nowMs, UiMotionPreset preset) noexcept {
        m_preset = preset;
        m_now_ms = nowMs;
        wui_tk_anim_table_begin_frame(
            raw(), frameIndex, nowMs, static_cast<wui_tk_motion_preset>(preset));
    }

    void PruneStale(uint64_t maxAgeFrames = 240) noexcept {
        wui_tk_anim_table_prune_stale(raw(), maxAgeFrames);
    }

    [[nodiscard]] UiMotionPreset GetPreset() const noexcept { return m_preset; }
    [[nodiscard]] uint32_t GetNowMs() const noexcept { return m_now_ms; }

    void ApplyBoxColors(
        UiId id,
        ColorRgba8 fillTarget,
        ColorRgba8 borderTarget,
        uint16_t snappyMs,
        uint16_t expressiveMs,
        UiEasing easing,
        uint8_t textureSlot,
        UiInstance &inst) noexcept {
        wui_tk_instance w = ToWuiInstance(inst);
        wui_tk_anim_table_apply_box_colors(
            raw(), id, ToWuiColor(fillTarget), ToWuiColor(borderTarget),
            snappyMs, expressiveMs, static_cast<wui_tk_easing>(easing), textureSlot, &w);
        inst = FromWuiInstance(w);
    }

    void ApplySpatialGlide(
        UiId id,
        float targetX,
        float targetY,
        uint16_t snappyMs,
        uint16_t expressiveMs,
        bool allowBounce,
        uint8_t textureSlot,
        UiInstance &inst) noexcept {
        wui_tk_instance w = ToWuiInstance(inst);
        wui_tk_anim_table_apply_spatial_glide(
            raw(), id, targetX, targetY, snappyMs, expressiveMs, allowBounce, textureSlot, &w);
        inst = FromWuiInstance(w);
    }

    void ApplyRotation(
        UiId id,
        float targetAngleDeg,
        uint16_t snappyMs,
        uint16_t expressiveMs,
        UiInstance &inst) noexcept {
        wui_tk_instance w = ToWuiInstance(inst);
        wui_tk_anim_table_apply_rotation(raw(), id, targetAngleDeg, snappyMs, expressiveMs, &w);
        inst = FromWuiInstance(w);
    }

    ColorRgba8 AnimateTextColor(
        UiId id,
        ColorRgba8 target,
        uint16_t snappyMs = 90,
        uint16_t expressiveMs = 160) noexcept {
        return FromWuiColor(wui_tk_anim_table_animate_text_color(
            raw(), id, ToWuiColor(target), snappyMs, expressiveMs));
    }

    [[nodiscard]] bool HasActiveTransitions(uint32_t nowMs) const noexcept {
        return wui_tk_anim_table_has_active_transitions(raw(), nowMs);
    }

    [[nodiscard]] uint32_t LatestTransitionEndMs() const noexcept {
        return wui_tk_anim_table_latest_end_ms(raw());
    }

    void Clear() noexcept { wui_tk_anim_table_clear(raw()); }

    [[nodiscard]] wui_tk_anim_table *raw() noexcept {
        return m_owning ? &m_owned : m_borrowed;
    }
    [[nodiscard]] const wui_tk_anim_table *raw() const noexcept {
        return m_owning ? &m_owned : m_borrowed;
    }

private:
    wui_tk_anim_table m_owned{};
    wui_tk_anim_table *m_borrowed = nullptr;
    bool m_owning = false;
    UiMotionPreset m_preset = UiMotionPreset::Snappy;
    uint32_t m_now_ms = 0;
};

/* ============================================================================
 * 3. Fonts, Diagnostic Severity, ThemePalette, ThemeBuilder, and Theme State
 * ============================================================================ */

enum class UiFontRole : uint8_t {
    Regular = WUI_TK_FONT_REGULAR,
    Bold = WUI_TK_FONT_BOLD,
    Mono = WUI_TK_FONT_MONO,
    MonoBold = WUI_TK_FONT_MONO_BOLD,
    Icon = WUI_TK_FONT_ICON
};

struct UiCodepointRange {
    char32_t First = 0;
    char32_t Last = 0;
};

struct UiFontSourceSettings {
    bool MergeMode = false;
    bool CenterOnLine = false;
    Vec2 GlyphOffset{ 0.0f, 0.0f };
    std::span<const UiCodepointRange> ExcludeRanges{};
};

struct UiBakedGlyph {
    char32_t Codepoint = 0;
    uint32_t GlyphIndex = 0;
    uint8_t SourceIndex = 0;
    bool Missing = false;
    bool Visible = false;
    bool IsColor = false;
    bool IsSubpixel = false;
    float AdvanceX = 0.0f;
    float OffsetX = 0.0f;
    float OffsetY = 0.0f;
    float Width = 0.0f;
    float Height = 0.0f;
    int AtlasX = 0;
    int AtlasY = 0;
    int AtlasWidth = 0;
    int AtlasHeight = 0;
    uint16_t UvMinX = 0;
    uint16_t UvMinY = 0;
    uint16_t UvMaxX = 0;
    uint16_t UvMaxY = 0;
    RectF LocalInk{};
    float CapTopOffset = 0.0f;
    float CapBottomOffset = 0.0f;
};

struct UiFont {
    UiFontRole Role = UiFontRole::Regular;
    std::string PrimaryName;
    int Weight = 400;
};

enum class Severity : uint8_t {
    Info = WUI_TK_SEVERITY_INFO,
    Warning = WUI_TK_SEVERITY_WARNING,
    Error = WUI_TK_SEVERITY_ERROR
};

struct ThemePalette {
    ColorRgba8 Background = PackRgba(17, 17, 18, 255);
    ColorRgba8 Surface = PackRgba(30, 30, 31, 255);
    ColorRgba8 SurfaceRaised = PackRgba(39, 39, 41, 255);
    ColorRgba8 SurfaceHover = PackRgba(46, 47, 50, 255);
    ColorRgba8 Border = PackRgba(58, 59, 62, 255);
    ColorRgba8 BorderStrong = PackRgba(118, 120, 125, 255);
    ColorRgba8 Monitor = PackRgba(13, 13, 14, 255);
    ColorRgba8 Field = PackRgba(22, 22, 24, 255);

    ColorRgba8 TextPrimary = PackRgba(232, 233, 235, 255);
    ColorRgba8 TextSecondary = PackRgba(183, 186, 191, 255);
    ColorRgba8 TextMuted = PackRgba(150, 153, 160, 255);

    ColorRgba8 Accent = PackRgba(89, 159, 255, 255);
    ColorRgba8 AccentHover = PackRgba(132, 186, 255, 255);
    ColorRgba8 AccentSoft = PackRgba(89, 159, 255, 48);

    ColorRgba8 Action = PackRgba(28, 88, 182, 255);
    ColorRgba8 ActionHover = PackRgba(35, 101, 198, 255);
    ColorRgba8 ActionActive = PackRgba(23, 72, 149, 255);

    ColorRgba8 Success = PackRgba(64, 210, 140, 255);
    ColorRgba8 Warning = PackRgba(245, 184, 65, 255);
    ColorRgba8 Danger = PackRgba(255, 96, 96, 255);

    ColorRgba8 WindowCloseHover = PackRgba(196, 43, 28, 255);
    ColorRgba8 WindowCloseActive = PackRgba(160, 36, 24, 255);

    ColorRgba8 ClipSelected = PackRgba(255, 255, 255, 235);
    ColorRgba8 ClipFull = PackRgba(42, 91, 154, 255);
    ColorRgba8 ClipSplit = PackRgba(123, 82, 46, 255);
    ColorRgba8 ClipMaterial = PackRgba(99, 66, 137, 255);
    ColorRgba8 ClipSequence = PackRgba(69, 80, 99, 255);
    ColorRgba8 ClipAudio = PackRgba(39, 83, 68, 255);
    ColorRgba8 ClipCaption = PackRgba(104, 92, 44, 255);
    ColorRgba8 ClipGenerated = PackRgba(126, 62, 104, 255);
    ColorRgba8 ClipEffect = PackRgba(150, 92, 40, 255);
    ColorRgba8 ClipNested = PackRgba(46, 112, 116, 255);

    std::array<ColorRgba8, 16> ColorLabels = {
        PackRgba(112, 88, 150, 255), PackRgba(74, 82, 150, 255), PackRgba(24, 116, 96, 255),
        PackRgba(140, 98, 146, 255), PackRgba(30, 96, 152, 255), PackRgba(66, 102, 40, 255),
        PackRgba(152, 60, 86, 255), PackRgba(150, 98, 34, 255), PackRgba(100, 48, 134, 255),
        PackRgba(42, 54, 150, 255), PackRgba(28, 94, 94, 255), PackRgba(140, 28, 100, 255),
        PackRgba(128, 104, 72, 255), PackRgba(42, 116, 48, 255), PackRgba(100, 64, 36, 255),
        PackRgba(136, 126, 30, 255)
    };

    std::array<ColorRgba8, 8> MarkerColors = {
        PackRgba(224, 74, 82, 255), PackRgba(235, 139, 61, 255), PackRgba(226, 191, 68, 255),
        PackRgba(86, 190, 112, 255), PackRgba(78, 187, 205, 255), PackRgba(82, 136, 235, 255),
        PackRgba(158, 105, 224, 255), PackRgba(226, 105, 168, 255)
    };

    ColorRgba8 MarkedRange = PackRgba(89, 159, 255, 60);
    ColorRgba8 Waveform = PackRgba(122, 192, 161, 255);

    [[nodiscard]] bool operator==(const ThemePalette &) const = default;
};

[[nodiscard]] inline wui_tk_palette ToWuiPalette(const ThemePalette &p) noexcept {
    wui_tk_palette out{};
    out.background = ToWuiColor(p.Background);
    out.surface = ToWuiColor(p.Surface);
    out.surface_raised = ToWuiColor(p.SurfaceRaised);
    out.surface_hover = ToWuiColor(p.SurfaceHover);
    out.border = ToWuiColor(p.Border);
    out.border_strong = ToWuiColor(p.BorderStrong);
    out.monitor = ToWuiColor(p.Monitor);
    out.field = ToWuiColor(p.Field);
    out.text_primary = ToWuiColor(p.TextPrimary);
    out.text_secondary = ToWuiColor(p.TextSecondary);
    out.text_muted = ToWuiColor(p.TextMuted);
    out.accent = ToWuiColor(p.Accent);
    out.accent_hover = ToWuiColor(p.AccentHover);
    out.accent_soft = ToWuiColor(p.AccentSoft);
    out.action = ToWuiColor(p.Action);
    out.action_hover = ToWuiColor(p.ActionHover);
    out.action_active = ToWuiColor(p.ActionActive);
    out.success = ToWuiColor(p.Success);
    out.warning = ToWuiColor(p.Warning);
    out.danger = ToWuiColor(p.Danger);
    out.window_close_hover = ToWuiColor(p.WindowCloseHover);
    out.window_close_active = ToWuiColor(p.WindowCloseActive);
    out.clip_selected = ToWuiColor(p.ClipSelected);
    out.clip_full = ToWuiColor(p.ClipFull);
    out.clip_split = ToWuiColor(p.ClipSplit);
    out.clip_material = ToWuiColor(p.ClipMaterial);
    out.clip_sequence = ToWuiColor(p.ClipSequence);
    out.clip_audio = ToWuiColor(p.ClipAudio);
    out.clip_caption = ToWuiColor(p.ClipCaption);
    out.clip_generated = ToWuiColor(p.ClipGenerated);
    out.clip_effect = ToWuiColor(p.ClipEffect);
    out.clip_nested = ToWuiColor(p.ClipNested);
    for (size_t i = 0; i < 16; i++) {
        out.color_labels[i] = ToWuiColor(p.ColorLabels[i]);
    }
    for (size_t i = 0; i < 8; i++) {
        out.marker_colors[i] = ToWuiColor(p.MarkerColors[i]);
    }
    out.marked_range = ToWuiColor(p.MarkedRange);
    out.waveform = ToWuiColor(p.Waveform);
    return out;
}

[[nodiscard]] inline ThemePalette FromWuiPalette(const wui_tk_palette &p) noexcept {
    ThemePalette out{};
    out.Background = FromWuiColor(p.background);
    out.Surface = FromWuiColor(p.surface);
    out.SurfaceRaised = FromWuiColor(p.surface_raised);
    out.SurfaceHover = FromWuiColor(p.surface_hover);
    out.Border = FromWuiColor(p.border);
    out.BorderStrong = FromWuiColor(p.border_strong);
    out.Monitor = FromWuiColor(p.monitor);
    out.Field = FromWuiColor(p.field);
    out.TextPrimary = FromWuiColor(p.text_primary);
    out.TextSecondary = FromWuiColor(p.text_secondary);
    out.TextMuted = FromWuiColor(p.text_muted);
    out.Accent = FromWuiColor(p.accent);
    out.AccentHover = FromWuiColor(p.accent_hover);
    out.AccentSoft = FromWuiColor(p.accent_soft);
    out.Action = FromWuiColor(p.action);
    out.ActionHover = FromWuiColor(p.action_hover);
    out.ActionActive = FromWuiColor(p.action_active);
    out.Success = FromWuiColor(p.success);
    out.Warning = FromWuiColor(p.warning);
    out.Danger = FromWuiColor(p.danger);
    out.WindowCloseHover = FromWuiColor(p.window_close_hover);
    out.WindowCloseActive = FromWuiColor(p.window_close_active);
    out.ClipSelected = FromWuiColor(p.clip_selected);
    out.ClipFull = FromWuiColor(p.clip_full);
    out.ClipSplit = FromWuiColor(p.clip_split);
    out.ClipMaterial = FromWuiColor(p.clip_material);
    out.ClipSequence = FromWuiColor(p.clip_sequence);
    out.ClipAudio = FromWuiColor(p.clip_audio);
    out.ClipCaption = FromWuiColor(p.clip_caption);
    out.ClipGenerated = FromWuiColor(p.clip_generated);
    out.ClipEffect = FromWuiColor(p.clip_effect);
    out.ClipNested = FromWuiColor(p.clip_nested);
    for (size_t i = 0; i < 16; i++) {
        out.ColorLabels[i] = FromWuiColor(p.color_labels[i]);
    }
    for (size_t i = 0; i < 8; i++) {
        out.MarkerColors[i] = FromWuiColor(p.marker_colors[i]);
    }
    out.MarkedRange = FromWuiColor(p.marked_range);
    out.Waveform = FromWuiColor(p.waveform);
    return out;
}

enum class ThemePresetId : uint8_t {
    Dark = WUI_TK_THEME_DARK,
    Midnight = WUI_TK_THEME_MIDNIGHT,
    HighContrast = WUI_TK_THEME_HIGH_CONTRAST,
    Light = WUI_TK_THEME_LIGHT
};

[[nodiscard]] inline std::string_view GetThemePresetName(ThemePresetId preset) noexcept {
    return to_sv(wui_tk_theme_preset_name(static_cast<wui_tk_theme_preset>(preset)));
}

[[nodiscard]] inline std::optional<ThemePresetId> ParseThemePreset(std::string_view name) noexcept {
    wui_tk_theme_preset out = WUI_TK_THEME_DARK;
    if (!wui_tk_theme_preset_parse(to_str(name), &out)) {
        return std::nullopt;
    }
    return static_cast<ThemePresetId>(out);
}

[[nodiscard]] inline ThemePalette MakeThemePreset(ThemePresetId preset) noexcept {
    return FromWuiPalette(wui_tk_palette_preset(static_cast<wui_tk_theme_preset>(preset)));
}

class ThemeBuilder {
public:
    ThemeBuilder() noexcept { wui_tk_palette_builder_init(&m_builder, nullptr); }
    explicit ThemeBuilder(const ThemePalette &base) noexcept {
        const wui_tk_palette raw_base = ToWuiPalette(base);
        wui_tk_palette_builder_init(&m_builder, &raw_base);
    }

    ThemeBuilder &Surfaces(ColorRgba8 background, ColorRgba8 surface, ColorRgba8 surfaceRaised) noexcept {
        wui_tk_palette_builder_surfaces(
            &m_builder, ToWuiColor(background), ToWuiColor(surface), ToWuiColor(surfaceRaised));
        return *this;
    }
    ThemeBuilder &SurfaceHover(ColorRgba8 hover) noexcept {
        wui_tk_palette_builder_surface_hover(&m_builder, ToWuiColor(hover));
        return *this;
    }
    ThemeBuilder &Field(ColorRgba8 field) noexcept {
        wui_tk_palette_builder_field(&m_builder, ToWuiColor(field));
        return *this;
    }
    ThemeBuilder &Monitor(ColorRgba8 monitor) noexcept {
        wui_tk_palette_builder_monitor(&m_builder, ToWuiColor(monitor));
        return *this;
    }
    ThemeBuilder &Borders(ColorRgba8 border, ColorRgba8 borderStrong) noexcept {
        wui_tk_palette_builder_borders(&m_builder, ToWuiColor(border), ToWuiColor(borderStrong));
        return *this;
    }
    ThemeBuilder &Text(ColorRgba8 primary, ColorRgba8 secondary, ColorRgba8 muted) noexcept {
        wui_tk_palette_builder_text(
            &m_builder, ToWuiColor(primary), ToWuiColor(secondary), ToWuiColor(muted));
        return *this;
    }
    ThemeBuilder &Accent(ColorRgba8 accent) noexcept {
        wui_tk_palette_builder_accent(&m_builder, ToWuiColor(accent));
        return *this;
    }
    ThemeBuilder &AccentDerived(
        ColorRgba8 hover,
        ColorRgba8 soft,
        ColorRgba8 markedRange) noexcept {
        wui_tk_palette_builder_accent_derived(
            &m_builder, ToWuiColor(hover), ToWuiColor(soft), ToWuiColor(markedRange));
        return *this;
    }
    ThemeBuilder &Actions(ColorRgba8 action, ColorRgba8 hover, ColorRgba8 active) noexcept {
        wui_tk_palette_builder_actions(
            &m_builder, ToWuiColor(action), ToWuiColor(hover), ToWuiColor(active));
        return *this;
    }
    ThemeBuilder &Semantics(ColorRgba8 success, ColorRgba8 warning, ColorRgba8 danger) noexcept {
        wui_tk_palette_builder_semantics(
            &m_builder, ToWuiColor(success), ToWuiColor(warning), ToWuiColor(danger));
        return *this;
    }
    ThemeBuilder &ClipColor(
        ColorRgba8 full,
        ColorRgba8 split,
        ColorRgba8 material,
        ColorRgba8 sequence,
        ColorRgba8 audio) noexcept {
        wui_tk_palette_builder_clip_colors(
            &m_builder, ToWuiColor(full), ToWuiColor(split), ToWuiColor(material),
            ToWuiColor(sequence), ToWuiColor(audio));
        return *this;
    }
    ThemeBuilder &ColorLabel(size_t index, ColorRgba8 color) noexcept {
        wui_tk_palette_builder_color_label(&m_builder, index, ToWuiColor(color));
        return *this;
    }

    bool Build(ThemePalette &outPalette, std::string *outError = nullptr) const {
        wui_tk_palette built{};
        wui_tk_str err{};
        const wui_tk_status st = wui_tk_palette_builder_build(
            &m_builder, &built, outError ? &err : nullptr);
        if (st != WUI_TK_OK) {
            if (outError) {
                *outError = (err.data && err.len > 0) ? std::string(err.data, err.len) : std::string{};
            }
            return false;
        }
        outPalette = FromWuiPalette(built);
        return true;
    }

    [[nodiscard]] std::optional<ThemePalette> Build(std::string *outError = nullptr) const {
        ThemePalette built;
        if (!Build(built, outError)) {
            return std::nullopt;
        }
        return built;
    }

private:
    wui_tk_palette_builder m_builder{};
};

namespace detail {

struct FontSysDeleter {
    void operator()(wui_tk_font_system *sys) const noexcept {
        if (sys) {
            wui_tk_font_system_destroy(sys);
        }
    }
};

struct SharedFontHolder {
    std::unique_ptr<wui_tk_font_system, FontSysDeleter> owned;
    wui_tk_font_system *external = nullptr;
    UiFont regular{ UiFontRole::Regular, "Regular", 400 };
    UiFont bold{ UiFontRole::Bold, "Bold", 700 };
};

inline SharedFontHolder &shared_font_state() noexcept {
    static SharedFontHolder holder;
    return holder;
}

} /* namespace detail */

namespace Theme {

[[nodiscard]] inline const ThemePalette &Get() noexcept {
    thread_local uint64_t cached_epoch = 0;
    thread_local ThemePalette cached_palette{};
    const uint64_t cur = wui_tk_theme_epoch();
    if (cur != cached_epoch) {
        cached_palette = FromWuiPalette(wui_tk_theme_get());
        cached_epoch = cur;
    }
    return cached_palette;
}

inline void Set(const ThemePalette &palette) noexcept {
    const wui_tk_palette raw = ToWuiPalette(palette);
    wui_tk_theme_set(&raw);
    if (wui_tk_imm_ctx *cur = wui_tk_imm_current()) {
        wui_tk_imm_set_palette(cur, &raw);
    }
}

[[nodiscard]] inline uint64_t GetEpoch() noexcept { return wui_tk_theme_epoch(); }

[[nodiscard]] inline ColorRgba8 Background() noexcept { return Get().Background; }
[[nodiscard]] inline ColorRgba8 Surface() noexcept { return Get().Surface; }
[[nodiscard]] inline ColorRgba8 SurfaceRaised() noexcept { return Get().SurfaceRaised; }
[[nodiscard]] inline ColorRgba8 SurfaceHover() noexcept { return Get().SurfaceHover; }
[[nodiscard]] inline ColorRgba8 Border() noexcept { return Get().Border; }
[[nodiscard]] inline ColorRgba8 BorderStrong() noexcept { return Get().BorderStrong; }
[[nodiscard]] inline ColorRgba8 Monitor() noexcept { return Get().Monitor; }
[[nodiscard]] inline ColorRgba8 Field() noexcept { return Get().Field; }
[[nodiscard]] inline ColorRgba8 TextPrimary() noexcept { return Get().TextPrimary; }
[[nodiscard]] inline ColorRgba8 TextSecondary() noexcept { return Get().TextSecondary; }
[[nodiscard]] inline ColorRgba8 TextMuted() noexcept { return Get().TextMuted; }
[[nodiscard]] inline ColorRgba8 Accent() noexcept { return Get().Accent; }
[[nodiscard]] inline ColorRgba8 AccentHover() noexcept { return Get().AccentHover; }
[[nodiscard]] inline ColorRgba8 AccentSoft() noexcept { return Get().AccentSoft; }
[[nodiscard]] inline ColorRgba8 Action() noexcept { return Get().Action; }
[[nodiscard]] inline ColorRgba8 ActionHover() noexcept { return Get().ActionHover; }
[[nodiscard]] inline ColorRgba8 ActionActive() noexcept { return Get().ActionActive; }
[[nodiscard]] inline ColorRgba8 Success() noexcept { return Get().Success; }
[[nodiscard]] inline ColorRgba8 Warning() noexcept { return Get().Warning; }
[[nodiscard]] inline ColorRgba8 Danger() noexcept { return Get().Danger; }
[[nodiscard]] inline ColorRgba8 WindowCloseHover() noexcept { return Get().WindowCloseHover; }
[[nodiscard]] inline ColorRgba8 WindowCloseActive() noexcept { return Get().WindowCloseActive; }
[[nodiscard]] inline ColorRgba8 ClipSelected() noexcept { return Get().ClipSelected; }
[[nodiscard]] inline ColorRgba8 ClipFull() noexcept { return Get().ClipFull; }
[[nodiscard]] inline ColorRgba8 ClipSplit() noexcept { return Get().ClipSplit; }
[[nodiscard]] inline ColorRgba8 ClipMaterial() noexcept { return Get().ClipMaterial; }
[[nodiscard]] inline ColorRgba8 ClipSequence() noexcept { return Get().ClipSequence; }
[[nodiscard]] inline ColorRgba8 ClipAudio() noexcept { return Get().ClipAudio; }
[[nodiscard]] inline ColorRgba8 ClipCaption() noexcept { return Get().ClipCaption; }
[[nodiscard]] inline ColorRgba8 ClipGenerated() noexcept { return Get().ClipGenerated; }
[[nodiscard]] inline ColorRgba8 ClipEffect() noexcept { return Get().ClipEffect; }
[[nodiscard]] inline ColorRgba8 ClipNested() noexcept { return Get().ClipNested; }
[[nodiscard]] inline std::span<const ColorRgba8, 16> ColorLabels() noexcept {
    return Get().ColorLabels;
}
[[nodiscard]] inline std::span<const ColorRgba8, 8> MarkerColors() noexcept {
    return Get().MarkerColors;
}
[[nodiscard]] inline ColorRgba8 MarkedRange() noexcept { return Get().MarkedRange; }
[[nodiscard]] inline ColorRgba8 Waveform() noexcept { return Get().Waveform; }

inline constexpr float BodySize = 13.0f;
inline constexpr float SmallSize = 12.0f;
inline constexpr float TitleSize = 16.0f;
inline constexpr float HeroSize = 24.0f;

inline constexpr float TopBarHeight = 46.0f;
inline constexpr float PanelHeaderHeight = 32.0f;
inline constexpr float PanelGap = 6.0f;
inline constexpr float FramePaddingX = 10.0f;
inline constexpr float FramePaddingY = 5.0f;
inline constexpr float FrameRounding = 5.0f;

inline void SetSharedFonts(wui_tk_font_system *fonts) noexcept {
    detail::shared_font_state().external = fonts;
    if (wui_tk_imm_ctx *cur = wui_tk_imm_current()) {
        wui_tk_imm_set_fonts(cur, fonts ? fonts : detail::shared_font_state().owned.get());
    }
}

[[nodiscard]] inline wui_tk_font_system *GetSharedFonts() noexcept {
    auto &st = detail::shared_font_state();
    if (st.external) {
        return st.external;
    }
    if (!st.owned) {
        wui_tk_font_system_desc desc{};
        desc.device_pixel_ratio = 1.0f;
        st.owned.reset(wui_tk_font_system_create(&desc));
    }
    return st.owned.get();
}

inline void LoadFonts() noexcept {
    wui_tk_font_system *sys = GetSharedFonts();
    if (wui_tk_imm_ctx *cur = wui_tk_imm_current()) {
        wui_tk_imm_set_fonts(cur, sys);
    }
}

[[nodiscard]] inline const UiFont *GetRegularFont() noexcept {
    return &detail::shared_font_state().regular;
}
[[nodiscard]] inline const UiFont *GetBoldFont() noexcept {
    return &detail::shared_font_state().bold;
}

inline void Apply(float scale) noexcept {
    wui_tk_theme_set_scale(scale);
    if (wui_tk_imm_ctx *cur = wui_tk_imm_current()) {
        const wui_tk_metrics m = wui_tk_theme_metrics();
        wui_tk_imm_set_metrics(cur, &m);
    }
}

[[nodiscard]] inline float GetScale() noexcept { return wui_tk_theme_scale(); }
[[nodiscard]] inline float Px(float pixels) noexcept { return wui_tk_theme_px(pixels); }
[[nodiscard]] inline float GetFrameHeight() noexcept { return wui_tk_theme_frame_height(); }

[[nodiscard]] inline Vec4 ToVec4(ColorRgba8 color) noexcept {
    return {
        static_cast<float>(UnpackRed(color)) / 255.0f,
        static_cast<float>(UnpackGreen(color)) / 255.0f,
        static_cast<float>(UnpackBlue(color)) / 255.0f,
        static_cast<float>(UnpackAlpha(color)) / 255.0f
    };
}

[[nodiscard]] inline ColorRgba8 WithAlpha(ColorRgba8 color, float alpha) noexcept {
    return FromWuiColor(wui_tk_color_with_alpha(ToWuiColor(color), alpha));
}

[[nodiscard]] inline ColorRgba8 Lighten(ColorRgba8 color, float amount) noexcept {
    return FromWuiColor(wui_tk_color_lerp(ToWuiColor(color), ToWuiColor(ColorWhite), amount));
}

[[nodiscard]] inline float GetCapCenter(UiFontRole role, float scaledSizePx) noexcept {
    return wui_tk_font_cap_center(
        GetSharedFonts(), static_cast<wui_tk_font_role>(role), scaledSizePx);
}

[[nodiscard]] inline uint64_t GetFontFallbackEpoch() noexcept {
    return wui_tk_font_fallback_epoch(GetSharedFonts());
}

inline void StartInstalledFontScan() noexcept {
    wui_tk_font_start_system_scan(GetSharedFonts(), nullptr, nullptr);
}

inline void UpdateInstalledFontFallback() noexcept {
    (void)wui_tk_font_poll_system_scan(GetSharedFonts());
}

inline void SetDevicePixelRatio(float dpr) noexcept {
    wui_tk_font_system_set_dpr(GetSharedFonts(), dpr);
}

[[nodiscard]] inline float GetDevicePixelRatio() noexcept {
    return wui_tk_font_system_get_dpr(GetSharedFonts());
}

[[nodiscard]] inline Vec2 MeasureText(
    UiFontRole role,
    float scaledSizePx,
    std::string_view utf8,
    float wrapWidth = 0.0f) noexcept {
    return Vec2(wui_tk_ui_measure_text(
        GetSharedFonts(), static_cast<wui_tk_font_role>(role), scaledSizePx, to_str(utf8), wrapWidth));
}

[[nodiscard]] inline std::optional<wui_tk_shaped_glyph> FindGlyph(
    UiFontRole role,
    float scaledSizePx,
    char32_t codepoint,
    bool allowFallback = true) noexcept {
    wui_tk_shaped_glyph out{};
    if (wui_tk_font_find_glyph(
            GetSharedFonts(), static_cast<uint32_t>(role), scaledSizePx,
            static_cast<uint32_t>(codepoint), allowFallback, &out) != WUI_TK_OK) {
        return std::nullopt;
    }
    return out;
}

} /* namespace Theme */

inline const UiFont *AddEngineFont(
    UiFontRole role,
    std::span<const unsigned char> data,
    const char *name,
    float sizePx,
    const UiFontSourceSettings &settings = {}) {
    std::vector<wui_tk_codepoint_range> ex;
    ex.reserve(settings.ExcludeRanges.size());
    for (const UiCodepointRange &r : settings.ExcludeRanges) {
        ex.push_back(wui_tk_codepoint_range{ static_cast<uint32_t>(r.First), static_cast<uint32_t>(r.Last) });
    }
    wui_tk_font_source_desc desc{};
    desc.name = detail::StrArg(name).c_str();
    desc.base_size_px = sizePx;
    desc.glyph_offset = settings.GlyphOffset;
    desc.exclude_ranges = ex.empty() ? nullptr : ex.data();
    desc.exclude_range_count = static_cast<uint32_t>(ex.size());
    desc.flags = WUI_TK_FONT_SOURCE_BORROW_BYTES;
    if (settings.MergeMode) {
        desc.flags |= WUI_TK_FONT_SOURCE_MERGE;
    }
    if (settings.CenterOnLine) {
        desc.flags |= WUI_TK_FONT_SOURCE_CENTER_ON_LINE;
    }
    wui_tk_font_face out = wui_tk_font_face_nil();
    (void)wui_tk_font_add_bytes(
        Theme::GetSharedFonts(), static_cast<uint32_t>(role),
        wui_tk_bytes_from(data.data(), data.size()), &desc, &out);
    if (role == UiFontRole::Bold) {
        return Theme::GetBoldFont();
    }
    return Theme::GetRegularFont();
}

[[nodiscard]] inline float GetCapCenter(UiFontRole role, float scaledSizePx) noexcept {
    return Theme::GetCapCenter(role, scaledSizePx);
}

inline void AddInstalledFontFallback(UiFontRole role, int weight) noexcept {
    (void)wui_tk_font_enable_system_fallback(
        Theme::GetSharedFonts(), static_cast<uint32_t>(role), static_cast<uint32_t>(weight > 0 ? weight : 400));
}

inline void StartInstalledFontScan() noexcept { Theme::StartInstalledFontScan(); }
inline void UpdateInstalledFontFallback() noexcept { Theme::UpdateInstalledFontFallback(); }
[[nodiscard]] inline uint64_t GetFontFallbackEpoch() noexcept { return Theme::GetFontFallbackEpoch(); }
[[nodiscard]] inline Vec2 MeasureText(
    UiFontRole role,
    float scaledSizePx,
    std::string_view utf8,
    float wrapWidth = 0.0f) noexcept {
    return Theme::MeasureText(role, scaledSizePx, utf8, wrapWidth);
}
[[nodiscard]] inline std::optional<wui_tk_shaped_glyph> FindGlyph(
    UiFontRole role,
    float scaledSizePx,
    char32_t codepoint,
    bool allowFallback = true) noexcept {
    return Theme::FindGlyph(role, scaledSizePx, codepoint, allowFallback);
}

/* ============================================================================
 * 4. RGBA8 Image Texture Registry Wrapper
 * ============================================================================ */

class ImageTexture {
public:
    ImageTexture() noexcept { wui_tk_ui_texture_init(&m_tex); }
    ~ImageTexture() noexcept { wui_tk_ui_texture_release(&m_tex); }

    ImageTexture(const ImageTexture &) = delete;
    ImageTexture &operator=(const ImageTexture &) = delete;

    ImageTexture(ImageTexture &&other) noexcept
        : m_tex(std::exchange(other.m_tex, wui_tk_ui_texture{})) {}

    ImageTexture &operator=(ImageTexture &&other) noexcept {
        if (this != &other) {
            wui_tk_ui_texture_release(&m_tex);
            m_tex = std::exchange(other.m_tex, wui_tk_ui_texture{});
        }
        return *this;
    }

    bool Update(const uint8_t *rgba, int width, int height, uint64_t serial) noexcept {
        return wui_tk_ui_texture_update_rgba(&m_tex, rgba, width, height, serial);
    }

    [[nodiscard]] wui_tk_ui_texture_data *Get() const noexcept { return m_tex.data; }
    [[nodiscard]] uint64_t GetTextureId() const noexcept { return m_tex.data ? m_tex.data->id : 0u; }
    [[nodiscard]] int GetWidth() const noexcept { return m_tex.data ? m_tex.data->width : 0; }
    [[nodiscard]] int GetHeight() const noexcept { return m_tex.data ? m_tex.data->height : 0; }

    void Release() noexcept { wui_tk_ui_texture_release(&m_tex); }
    void Retire() noexcept { wui_tk_ui_texture_retire(&m_tex); }

    [[nodiscard]] wui_tk_ui_texture *raw() noexcept { return &m_tex; }
    [[nodiscard]] const wui_tk_ui_texture *raw() const noexcept { return &m_tex; }

private:
    wui_tk_ui_texture m_tex{};
};

enum class UiTextureStatus : uint8_t {
    WantCreate = WUI_TK_UI_TEX_WANT_CREATE,
    WantUpdate = WUI_TK_UI_TEX_WANT_UPDATE,
    Ready = WUI_TK_UI_TEX_READY,
    WantDestroy = WUI_TK_UI_TEX_WANT_DESTROY,
    Destroyed = WUI_TK_UI_TEX_DESTROYED
};

class UiTextureRecord {
public:
    UiTextureRecord() noexcept = default;
    explicit UiTextureRecord(wui_tk_ui_texture_data *ptr, bool retain = true) noexcept : m_ptr(ptr) {
        if (m_ptr && retain) {
            wui_tk_ui_texture_data_retain(m_ptr);
        }
    }
    ~UiTextureRecord() noexcept {
        if (m_ptr) {
            wui_tk_ui_texture_data_release(m_ptr);
        }
    }
    UiTextureRecord(const UiTextureRecord &other) noexcept : m_ptr(other.m_ptr) {
        if (m_ptr) {
            wui_tk_ui_texture_data_retain(m_ptr);
        }
    }
    UiTextureRecord &operator=(const UiTextureRecord &other) noexcept {
        if (this != &other) {
            if (other.m_ptr) {
                wui_tk_ui_texture_data_retain(other.m_ptr);
            }
            if (m_ptr) {
                wui_tk_ui_texture_data_release(m_ptr);
            }
            m_ptr = other.m_ptr;
        }
        return *this;
    }
    UiTextureRecord(UiTextureRecord &&other) noexcept
        : m_ptr(std::exchange(other.m_ptr, nullptr)) {}
    UiTextureRecord &operator=(UiTextureRecord &&other) noexcept {
        if (this != &other) {
            if (m_ptr) {
                wui_tk_ui_texture_data_release(m_ptr);
            }
            m_ptr = std::exchange(other.m_ptr, nullptr);
        }
        return *this;
    }

    [[nodiscard]] wui_tk_ui_texture_data *Get() const noexcept { return m_ptr; }
    [[nodiscard]] wui_tk_ui_texture_data *operator->() const noexcept { return m_ptr; }
    [[nodiscard]] explicit operator bool() const noexcept { return m_ptr != nullptr; }

    [[nodiscard]] uint64_t Id() const noexcept { return m_ptr ? m_ptr->id : 0u; }
    [[nodiscard]] int Width() const noexcept { return m_ptr ? m_ptr->width : 0; }
    [[nodiscard]] int Height() const noexcept { return m_ptr ? m_ptr->height : 0; }
    [[nodiscard]] uint64_t Serial() const noexcept { return m_ptr ? m_ptr->serial : UINT64_MAX; }
    [[nodiscard]] int ArrayLayer() const noexcept { return m_ptr ? m_ptr->array_layer : -1; }
    [[nodiscard]] UiTextureStatus Status() const noexcept {
        return m_ptr ? static_cast<UiTextureStatus>(m_ptr->status) : UiTextureStatus::Destroyed;
    }

private:
    wui_tk_ui_texture_data *m_ptr = nullptr;
};

inline void SetImageTextureRendererActive(bool active) noexcept {
    wui_tk_ui_texture_set_renderer_active(active);
}
[[nodiscard]] inline bool IsImageTextureRendererActive() noexcept {
    return wui_tk_ui_texture_is_renderer_active();
}
[[nodiscard]] inline std::vector<UiTextureRecord> SnapshotPendingImageTextures() {
    std::vector<UiTextureRecord> out;
    wui_tk_ui_texture_data **items = nullptr;
    size_t count = 0u;
    if (!wui_tk_ui_texture_snapshot_pending(&items, &count) || !items) {
        return out;
    }
    out.reserve(count);
    for (size_t i = 0u; i < count; i++) {
        out.emplace_back(items[i], true);
    }
    wui_tk_ui_texture_snapshot_free(items, count);
    return out;
}
inline void AcknowledgeDestroyedImageTextures() noexcept {
    wui_tk_ui_texture_acknowledge_destroyed();
}

/* ============================================================================
 * 5. Retained Panel Slices, Input Snapshot, Drag-Drop, Builder, and UiContext
 * ============================================================================ */

struct UiHitTable {
    std::vector<UiId> Ids;
    std::vector<RectF> Rects;
    std::vector<uint8_t> TransformSlots;
    std::vector<uint8_t> ClipSlots;
    std::vector<UiCursor> Cursors;
    std::vector<uint8_t> Enabled;

    void Clear() noexcept {
        Ids.clear();
        Rects.clear();
        TransformSlots.clear();
        ClipSlots.clear();
        Cursors.clear();
        Enabled.clear();
    }

    [[nodiscard]] size_t Size() const noexcept { return Ids.size(); }

    void Add(UiId id, RectF rect, uint8_t transformSlot, uint8_t clipSlot, UiCursor cursor, bool enabled) {
        Ids.push_back(id);
        Rects.push_back(rect);
        TransformSlots.push_back(transformSlot);
        ClipSlots.push_back(clipSlot);
        Cursors.push_back(cursor);
        Enabled.push_back(enabled ? 1u : 0u);
    }
};

struct UiGlyphAuditEntry {
    size_t InstanceIndex = 0;
    char32_t Codepoint = 0;
    bool IsIcon = false;
    RectF InkRect{};
    RectF VisualRect{};
    std::string FontName;
    float FontSize = 0.0f;
};

struct UiPanelSlice {
    std::string Name;
    RectF Bounds{};
    uint64_t ThemeEpoch = 0;
    uint64_t FontEpoch = 0;
    float Scale = 0.0f;
    bool Dirty = true;

    std::vector<UiInstance> Instances;
    std::vector<UiWaveformDraw> WaveformDraws;
    std::vector<UiClipRect> Clips;
    std::vector<UiTransform> Transforms;
    UiHitTable Hits;
    std::vector<UiGlyphAuditEntry> GlyphAudits;
    uint32_t GlobalClipBase = 0;
    uint32_t GlobalTransformBase = 0;

    void ClearGeometry() noexcept {
        Instances.clear();
        WaveformDraws.clear();
        Clips.clear();
        Transforms.clear();
        Hits.Clear();
        GlyphAudits.clear();
    }

    [[nodiscard]] static UiPanelSlice FromRaw(const wui_tk_slice *raw) {
        UiPanelSlice out;
        if (!raw) {
            return out;
        }
        out.Bounds = RectF(raw->bounds);
        out.ThemeEpoch = raw->theme_epoch;
        out.FontEpoch = raw->font_epoch;
        out.Scale = raw->scale;
        out.Dirty = (raw->dirty != 0u);
        out.Instances.reserve(raw->instance_count);
        for (uint32_t i = 0u; i < raw->instance_count; i++) {
            out.Instances.push_back(FromWuiInstance(raw->instances[i]));
        }
        out.WaveformDraws.reserve(raw->waveform_count);
        for (uint32_t i = 0u; i < raw->waveform_count; i++) {
            wui_tk_waveform_draw wd = raw->waveforms[i];
            out.WaveformDraws.push_back(UiWaveformDraw{
                wd.sample_offset, wd.sample_count, wd.source_start_sample, wd.samples_per_logical_px
            });
        }
        out.Clips.reserve(raw->clip_count);
        for (uint32_t i = 0u; i < raw->clip_count; i++) {
            wui_tk_clip_rect cr = raw->clips[i];
            out.Clips.push_back(UiClipRect{ cr.min_x, cr.min_y, cr.max_x, cr.max_y });
        }
        out.Transforms.reserve(raw->xform_count);
        for (uint32_t i = 0u; i < raw->xform_count; i++) {
            out.Transforms.push_back(FromWuiXform(raw->xforms[i]));
        }
        out.GlyphAudits.reserve(raw->glyph_audit_count);
        for (uint32_t i = 0u; i < raw->glyph_audit_count; i++) {
            const wui_tk_slice_glyph_audit &ga = raw->glyph_audits[i];
            out.GlyphAudits.push_back(UiGlyphAuditEntry{
                ga.instance_index,
                static_cast<char32_t>(ga.codepoint),
                ga.is_icon != 0u,
                RectF(ga.ink_rect),
                RectF(ga.visual_rect),
                (ga.font_role == WUI_TK_FONT_BOLD) ? "Bold" : "Regular",
                ga.font_size
            });
        }
        return out;
    }
};

struct UiInputState {
    Vec2 MousePos{ -10000.0f, -10000.0f };
    Vec2 MouseDelta{ 0.0f, 0.0f };
    std::array<bool, static_cast<size_t>(UiMouseButton::Count)> MouseDown{};
    std::array<bool, static_cast<size_t>(UiMouseButton::Count)> MouseClicked{};
    std::array<bool, static_cast<size_t>(UiMouseButton::Count)> MouseDoubleClicked{};
    std::array<bool, static_cast<size_t>(UiMouseButton::Count)> MouseReleased{};
    std::array<Vec2, static_cast<size_t>(UiMouseButton::Count)> MouseClickOrigin{};
    float WheelX = 0.0f;
    float WheelY = 0.0f;
    uint8_t Mods = UiMod_None;

    struct KeyPress {
        uint32_t Keycode = 0;
        bool Repeat = false;
    };
    std::vector<KeyPress> KeysPressed;
    std::vector<uint32_t> KeysDown;
    std::string TextInput;
    std::string ImeComposition;
    int ImeCursor = 0;
    int ImeSelectionLen = 0;

    [[nodiscard]] bool IsModCtrl() const noexcept { return (Mods & UiMod_Ctrl) != 0; }
    [[nodiscard]] bool IsModShift() const noexcept { return (Mods & UiMod_Shift) != 0; }
    [[nodiscard]] bool IsModAlt() const noexcept { return (Mods & UiMod_Alt) != 0; }
    [[nodiscard]] bool IsModSuper() const noexcept { return (Mods & UiMod_Super) != 0; }
    [[nodiscard]] bool IsPrimaryModifierDown() const noexcept {
#ifdef __APPLE__
        return IsModSuper();
#else
        return IsModCtrl();
#endif
    }
};

struct UiDragDropPayload {
    std::string Type;
    std::vector<uint8_t> Data;
    std::string PreviewLabel;
    UiId SourceId = 0;
    bool Active = false;
    bool Delivered = false;

    [[nodiscard]] bool IsType(std::string_view expected) const noexcept {
        return Active && Type == expected;
    }
};

struct UiTextFieldState {
    size_t CursorByte = 0;
    size_t SelectionAnchorByte = 0;
    float ScrollX = 0.0f;
    float ScrollY = 0.0f;
    std::string InitialValue;
    std::vector<std::string> UndoStack;
    uint32_t LastBlinkResetMs = 0;
    bool Initialized = false;
};

struct UiScrollAxis {
    float Position = 0.0f;
    float Velocity = 0.0f;
    float Target = 0.0f;
    bool Initialized = false;

    UiScrollAxis() noexcept = default;
    UiScrollAxis(const UiScrollAxis &other) noexcept
        : Position(other.Position),
          Velocity(other.Velocity),
          Target(other.Target),
          Initialized(other.Initialized) {}
    UiScrollAxis &operator=(const UiScrollAxis &other) noexcept {
        Position = other.Position;
        Velocity = other.Velocity;
        Target = other.Target;
        Initialized = other.Initialized;
        return *this;
    }

    [[nodiscard]] operator UiSpring1D() const noexcept {
        UiSpring1D out{};
        out.Position = Position;
        out.Velocity = Velocity;
        out.Target = Target;
        out.Initialized = Initialized;
        return out;
    }

    [[nodiscard]] bool HasTarget() const noexcept { return Initialized && std::abs(Target - Position) > 1e-4f; }
    [[nodiscard]] bool IsSettled(float epsilon = 0.25f) const noexcept {
        const wui_tk_spring_state st = to_raw();
        return wui_tk_spring_is_settled(&st, epsilon);
    }
    [[nodiscard]] bool IsActive(float epsilon = 0.25f) const noexcept {
        return !IsSettled(epsilon);
    }

    void Snap(float value) noexcept {
        wui_tk_spring_state st = to_raw();
        wui_tk_spring_snap(&st, value);
        from_raw(st);
        write_to_c();
    }

    void SetTarget(float target) noexcept {
        wui_tk_spring_state st = to_raw();
        wui_tk_spring_set_target(&st, target);
        from_raw(st);
        write_to_c();
    }

    bool Step(float dt, UiMotionPreset preset = UiMotionPreset::Snappy, bool allowBounce = false, float epsilon = 0.25f) noexcept {
        wui_tk_spring_state st = to_raw();
        const bool moved = wui_tk_spring_step_preset(
            &st, static_cast<wui_tk_motion_preset>(preset), allowBounce, dt, epsilon);
        from_raw(st);
        write_to_c();
        return moved;
    }

private:
    friend class UiContext;

    [[nodiscard]] wui_tk_spring_state to_raw() const noexcept {
        wui_tk_spring_state st{};
        st.position = Position;
        st.velocity = Velocity;
        st.target = Target;
        st.initialized = Initialized ? 1u : 0u;
        return st;
    }

    void from_raw(const wui_tk_spring_state &st) noexcept {
        Position = st.position;
        Velocity = st.velocity;
        Target = st.target;
        Initialized = (st.initialized != 0u);
    }

    void write_to_c() noexcept {
        if (!m_ctx) {
            return;
        }
        wui_tk_imm_scroll_state cur{};
        if (!wui_tk_imm_get_scroll_state(m_ctx, m_id, &cur)) {
            return;
        }
        const wui_tk_spring_state raw_axis = to_raw();
        if (m_is_x) {
            cur.scroll_x = raw_axis;
        } else {
            cur.scroll_y = raw_axis;
        }
        (void)wui_tk_imm_set_scroll_state(m_ctx, m_id, &cur);
        if (m_snapshot_axis) {
            *m_snapshot_axis = raw_axis;
        }
    }

    wui_tk_imm_ctx *m_ctx = nullptr;
    UiId m_id = 0;
    bool m_is_x = false;
    wui_tk_spring_state *m_snapshot_axis = nullptr;
};

struct UiScrollState {
    UiScrollAxis ScrollY;
    UiScrollAxis ScrollX;
    float ContentHeight = 0.0f;
    float ContentWidth = 0.0f;
};

class UiContext;

class UiSliceBuilder {
public:
    UiSliceBuilder(UiContext &context, wui_tk_imm_ctx *imm, wui_tk_slice *slice, RectF bounds) noexcept
        : m_context(&context), m_imm(imm), m_slice(slice), m_bounds(bounds) {}

    [[nodiscard]] UiContext &GetContext() const noexcept { return *m_context; }
    [[nodiscard]] wui_tk_slice *GetRawSlice() const noexcept { return m_slice; }
    [[nodiscard]] UiPanelSlice GetSlice() const {
        UiPanelSlice out = UiPanelSlice::FromRaw(m_slice);
        wui_tk_imm_slice_meta meta{};
        if (m_imm && m_slice && wui_tk_imm_slice_info(m_imm, m_slice, &meta)) {
            out.Name = std::string(to_sv(meta.name));
            out.GlobalClipBase = meta.global_clip_base;
            out.GlobalTransformBase = meta.global_xform_base;
        }
        return out;
    }
    [[nodiscard]] RectF GetBounds() const noexcept { return m_bounds; }
    [[nodiscard]] uint8_t GetCurrentClipSlot() const noexcept {
        return m_slice ? static_cast<uint8_t>(m_slice->current_clip_slot) : uint8_t{ 0 };
    }
    [[nodiscard]] uint8_t GetCurrentTransformSlot() const noexcept {
        return m_slice ? static_cast<uint8_t>(m_slice->current_xform_slot) : uint8_t{ 0 };
    }
    [[nodiscard]] size_t GetSliceClipBase() const noexcept { return 1u; }
    [[nodiscard]] size_t GetSliceTransformBase() const noexcept { return 1u; }

    [[nodiscard]] Vec2 GetCursorScreenPos() const noexcept { return wui_tk_imm_cursor_pos(m_imm); }
    [[nodiscard]] Vec2 GetLocalMousePos() const noexcept { return wui_tk_imm_local_mouse_pos(m_imm); }
    void SetCursorScreenPos(Vec2 pos) noexcept { wui_tk_imm_set_cursor_pos(m_imm, pos); }
    [[nodiscard]] Vec2 GetCursorPos() const noexcept { return wui_tk_imm_cursor_local_pos(m_imm); }
    void SetCursorPos(Vec2 localPos) noexcept { wui_tk_imm_set_cursor_local_pos(m_imm, localPos); }
    void SetCursorPosX(float localX) noexcept { wui_tk_imm_set_cursor_local_x(m_imm, localX); }
    void SetCursorPosY(float localY) noexcept { wui_tk_imm_set_cursor_local_y(m_imm, localY); }
    [[nodiscard]] Vec2 GetContentRegionAvail() const noexcept {
        return wui_tk_imm_content_region_avail(m_imm);
    }

    void SameLine(float offsetFromStartX = 0.0f, float spacing = -1.0f) noexcept {
        wui_tk_imm_same_line(m_imm, offsetFromStartX, spacing);
    }
    void NewLine() noexcept { wui_tk_imm_new_line(m_imm); }
    void Dummy(Vec2 size) noexcept { wui_tk_imm_dummy(m_imm, size); }
    void Indent(float width) noexcept { wui_tk_imm_indent(m_imm, width); }
    void Unindent(float width) noexcept { wui_tk_imm_unindent(m_imm, width); }
    void SetNextItemWidth(float width) noexcept { wui_tk_imm_set_next_item_width(m_imm, width); }

    [[nodiscard]] Vec2 GetWindowPos() const noexcept { return wui_tk_imm_window_pos(m_imm); }
    [[nodiscard]] float GetWindowWidth() const noexcept { return wui_tk_imm_window_size(m_imm).x; }
    [[nodiscard]] float GetWindowHeight() const noexcept { return wui_tk_imm_window_size(m_imm).y; }
    [[nodiscard]] Vec2 GetPadding() const noexcept { return wui_tk_imm_padding(m_imm); }
    [[nodiscard]] Vec2 GetItemSpacing() const noexcept { return wui_tk_imm_item_spacing(m_imm); }
    void PushPadding(Vec2 padding) noexcept { wui_tk_imm_push_padding(m_imm, padding); }
    void PopPadding() noexcept { wui_tk_imm_pop_padding(m_imm); }
    void PushItemSpacing(Vec2 spacing) noexcept { wui_tk_imm_push_item_spacing(m_imm, spacing); }
    void PopItemSpacing() noexcept { wui_tk_imm_pop_item_spacing(m_imm); }

    void PushId(std::string_view id) noexcept { wui_tk_imm_push_id(m_imm, to_str(id)); }
    void PushId(int intId) noexcept { wui_tk_imm_push_id_int(m_imm, static_cast<int64_t>(intId)); }
    void PopId() noexcept { wui_tk_imm_pop_id(m_imm); }
    [[nodiscard]] UiId ResolveId(std::string_view labelOrId) const noexcept {
        return wui_tk_imm_resolve_id(m_imm, to_str(labelOrId));
    }

    void PushFont(UiFontRole role, float unscaledSizePx = 0.0f) noexcept {
        wui_tk_imm_push_font(m_imm, static_cast<wui_tk_font_role>(role), unscaledSizePx);
    }
    void PushFont(const UiFont *font, float unscaledSizePx = 0.0f) noexcept {
        PushFont(font ? font->Role : UiFontRole::Regular, unscaledSizePx);
    }
    void PopFont() noexcept { wui_tk_imm_pop_font(m_imm); }
    [[nodiscard]] UiFontRole GetFontRole() const noexcept {
        return static_cast<UiFontRole>(wui_tk_imm_font_role(m_imm));
    }
    [[nodiscard]] float GetScaledFontSize() const noexcept { return wui_tk_imm_scaled_font_size(m_imm); }

    void BeginDisabled(bool disabled = true) noexcept { wui_tk_imm_begin_disabled(m_imm, disabled); }
    void EndDisabled() noexcept { wui_tk_imm_end_disabled(m_imm); }
    [[nodiscard]] bool IsDisabled() const noexcept { return wui_tk_imm_is_disabled(m_imm); }

    uint8_t PushClipRect(RectF clip, bool intersectWithCurrent = true) noexcept {
        return wui_tk_imm_push_clip_rect(m_imm, clip, intersectWithCurrent);
    }
    void PopClipRect() noexcept { wui_tk_imm_pop_clip_rect(m_imm); }
    [[nodiscard]] RectF GetCurrentClipRect() const noexcept {
        return RectF(wui_tk_imm_current_clip_rect(m_imm));
    }

    uint8_t PushTransform(const UiTransform &transform) noexcept {
        return wui_tk_imm_push_transform(m_imm, ToWuiXform(transform));
    }
    void PopTransform() noexcept { wui_tk_imm_pop_transform(m_imm); }

    void SubmitItem(RectF rect, UiId id = 0, UiCursor cursor = UiCursor::Arrow) noexcept {
        wui_tk_imm_submit_item(m_imm, rect, id, static_cast<wui_tk_cursor>(cursor));
    }
    void SubmitHitBox(RectF rect, UiId id, UiCursor cursor = UiCursor::Arrow) noexcept {
        wui_tk_imm_submit_hit_box(m_imm, rect, id, static_cast<wui_tk_cursor>(cursor));
    }
    [[nodiscard]] RectF GetLastItemRect() const noexcept {
        return RectF(wui_tk_imm_last_item_rect(m_imm));
    }
    [[nodiscard]] UiId GetLastItemId() const noexcept { return wui_tk_imm_last_item_id(m_imm); }
    [[nodiscard]] bool IsItemHovered(bool allowWhenDisabled = false) const noexcept {
        return wui_tk_imm_is_item_hovered(m_imm, allowWhenDisabled);
    }
    [[nodiscard]] bool IsItemActive() const noexcept { return wui_tk_imm_is_item_active(m_imm); }
    [[nodiscard]] bool IsItemClicked(UiMouseButton button = UiMouseButton::Left) const noexcept {
        return wui_tk_imm_is_item_clicked(m_imm, static_cast<wui_tk_mouse_button>(button));
    }
    [[nodiscard]] bool IsItemDeactivated() const noexcept {
        return wui_tk_imm_is_item_deactivated(m_imm);
    }
    [[nodiscard]] bool IsItemDeactivatedAfterEdit() const noexcept {
        return wui_tk_imm_is_item_deactivated_after_edit(m_imm);
    }

    size_t AddInstance(const UiInstance &instance) noexcept {
        return wui_tk_imm_add_instance(m_imm, ToWuiInstance(instance));
    }

    size_t AddSolidRect(
        RectF rect,
        ColorRgba8 fill,
        float roundingPx = 0.0f,
        ColorRgba8 border = 0,
        float borderWidthPx = 0.0f,
        uint8_t corners = UiCorner_All) noexcept {
        return wui_tk_imm_add_solid_rect(
            m_imm, rect, ToWuiColor(fill), roundingPx, ToWuiColor(border), borderWidthPx, corners);
    }

    size_t AddAnimatedBox(
        UiId animId,
        RectF rect,
        ColorRgba8 fillTarget,
        ColorRgba8 borderTarget,
        float roundingPx,
        float borderWidthPx,
        uint16_t snappyMs = 110,
        uint16_t expressiveMs = 190,
        UiEasing easing = UiEasing::EaseOutCubic,
        uint8_t corners = UiCorner_All) noexcept {
        return wui_tk_imm_add_animated_box(
            m_imm, animId, rect, ToWuiColor(fillTarget), ToWuiColor(borderTarget),
            roundingPx, borderWidthPx, snappyMs, expressiveMs,
            static_cast<wui_tk_easing>(easing), corners);
    }

    size_t AddShadow(RectF rect, float roundingPx, float blurPx, ColorRgba8 color) noexcept {
        return wui_tk_imm_add_shadow(m_imm, rect, roundingPx, blurPx, ToWuiColor(color));
    }

    size_t AddTexturedRect(
        RectF rect,
        uint8_t textureSlot,
        ColorRgba8 tint = ColorWhite,
        float roundingPx = 0.0f,
        Vec2 uvMin = { 0.0f, 0.0f },
        Vec2 uvMax = { 1.0f, 1.0f },
        uint16_t arrayLayer = 0) noexcept {
        return wui_tk_imm_add_textured_rect(
            m_imm, rect, textureSlot, ToWuiColor(tint), roundingPx, uvMin, uvMax, arrayLayer);
    }

    size_t AddImage(
        const ImageTexture &texture,
        RectF rect,
        ColorRgba8 tint = ColorWhite,
        float roundingPx = 0.0f,
        Vec2 uvMin = { 0.0f, 0.0f },
        Vec2 uvMax = { 1.0f, 1.0f }) noexcept {
        wui_tk_ui_texture_data *data = texture.Get();
        wui_tk_slice *sl = wui_tk_imm_active_slice(m_imm);
        const size_t fallback_idx = sl ? static_cast<size_t>(sl->instance_count) : 0u;
        if (!data || data->width <= 0 || data->height <= 0 || rect.IsEmpty()) {
            return fallback_idx;
        }
        uint8_t slot = UiTexSlotFirstDynamic;
        uint16_t layer = 0;
        if (data->array_layer >= 0) {
            slot = UiTexSlotThumbnailArray;
            layer = static_cast<uint16_t>(data->array_layer);
        } else if (data->id > 0) {
            slot = static_cast<uint8_t>(
                UiTexSlotFirstDynamic +
                ((data->id - 1u) % (UiTexSlotProgramMonitor - UiTexSlotFirstDynamic)));
        }
        const size_t before = sl ? static_cast<size_t>(sl->instance_count) : 0u;
        const size_t index = AddTexturedRect(rect, slot, tint, roundingPx, uvMin, uvMax, layer);
        sl = wui_tk_imm_active_slice(m_imm);
        if (data->array_layer < 0 && data->id > 0 && sl && sl->instance_count > before &&
            index < sl->instance_count) {
            sl->instances[index].anim_start_ms = static_cast<uint32_t>(data->id);
        }
        return index;
    }

    size_t AddChevron(
        UiId animId,
        Vec2 center,
        float sizePx,
        float targetAngleDeg,
        ColorRgba8 color,
        float strokeWidthPx = 1.6f) noexcept {
        return wui_tk_imm_add_chevron(
            m_imm, animId, center, sizePx, targetAngleDeg, ToWuiColor(color), strokeWidthPx);
    }

    size_t AddSpinner(
        Vec2 center,
        float radiusPx,
        float strokeWidthPx,
        ColorRgba8 color) noexcept {
        return wui_tk_imm_add_spinner(m_imm, center, radiusPx, strokeWidthPx, ToWuiColor(color));
    }

    size_t AddPlayheadCap(
        Vec2 topCenter,
        float widthPx,
        float heightPx,
        ColorRgba8 color) noexcept {
        return wui_tk_imm_add_playhead_cap(m_imm, topCenter, widthPx, heightPx, ToWuiColor(color));
    }

    size_t AddLine(
        Vec2 a,
        Vec2 b,
        ColorRgba8 color,
        float thicknessPx = 1.0f) noexcept {
        return wui_tk_imm_add_line(m_imm, a, b, ToWuiColor(color), thicknessPx);
    }

    size_t AddWaveformRect(
        RectF rect,
        const UiWaveformDraw &descriptor,
        ColorRgba8 color,
        float gainScale = 1.0f) noexcept {
        const wui_tk_waveform_draw c_wd{
            descriptor.SampleOffset,
            descriptor.SampleCount,
            descriptor.SourceStartSample,
            descriptor.SamplesPerLogicalPx
        };
        return wui_tk_imm_add_waveform_rect(m_imm, rect, c_wd, ToWuiColor(color), gainScale);
    }

    Vec2 AddText(
        Vec2 pos,
        std::string_view utf8,
        ColorRgba8 color,
        float wrapWidth = 0.0f) noexcept {
        return Vec2(wui_tk_imm_add_text(m_imm, pos, to_str(utf8), ToWuiColor(color), wrapWidth));
    }

    [[nodiscard]] Vec2 MeasureText(std::string_view utf8, float wrapWidth = 0.0f) const noexcept {
        return Vec2(wui_tk_imm_measure_text(m_imm, to_str(utf8), wrapWidth));
    }

private:
    UiContext *m_context = nullptr;
    wui_tk_imm_ctx *m_imm = nullptr;
    wui_tk_slice *m_slice = nullptr;
    RectF m_bounds{};
};

namespace detail {

[[nodiscard]] inline uint32_t TranslateSyntheticKey(uint32_t keycode) noexcept {
    switch (keycode) {
        case 8u: return WUI_TK_KEY_BACKSPACE;
        case 13u: return WUI_TK_KEY_RETURN;
        case 27u: return WUI_TK_KEY_ESCAPE;
        case 127u: return WUI_TK_KEY_DELETE;
        case 0x4000004fu: return WUI_TK_KEY_RIGHT;
        case 0x40000050u: return WUI_TK_KEY_LEFT;
        case 0x40000051u: return WUI_TK_KEY_DOWN;
        case 0x40000052u: return WUI_TK_KEY_UP;
        case 0x4000004au: return WUI_TK_KEY_HOME;
        case 0x4000004du: return WUI_TK_KEY_END;
        case 0x4000004bu: return WUI_TK_KEY_PAGE_UP;
        case 0x4000004eu: return WUI_TK_KEY_PAGE_DOWN;
        case 0x4000004cu: return WUI_TK_KEY_DELETE;
        case 0x40000058u: return WUI_TK_KEY_RETURN;
        case 0x4000003au: return WUI_TK_KEY_F1;
        case 0x4000003bu: return WUI_TK_KEY_F2;
        case 0x4000003cu: return WUI_TK_KEY_F3;
        case 0x4000003du: return WUI_TK_KEY_F4;
        case 0x4000003eu: return WUI_TK_KEY_F5;
        case 0x4000003fu: return WUI_TK_KEY_F6;
        case 0x40000040u: return WUI_TK_KEY_F7;
        case 0x40000041u: return WUI_TK_KEY_F8;
        case 0x40000042u: return WUI_TK_KEY_F9;
        case 0x40000043u: return WUI_TK_KEY_F10;
        case 0x40000044u: return WUI_TK_KEY_F11;
        case 0x40000045u: return WUI_TK_KEY_F12;
        case 0x40000065u: return WUI_TK_KEY_MENU;
        default: return keycode;
    }
}

inline UiContext *&current_ui_ctx_slot() noexcept {
    static UiContext *slot = nullptr;
    return slot;
}

} /* namespace detail */

class UiContext {
private:
    struct BorrowTag {};

    explicit UiContext(BorrowTag, wui_tk_imm_ctx *borrowed) noexcept
        : m_borrowed_imm(borrowed),
          m_owning(false),
          m_anims(borrowed ? wui_tk_imm_anims(borrowed) : nullptr) {}

    friend UiContext *GetCurrentUiContext() noexcept;
    friend void SetCurrentUiContext(UiContext *context) noexcept;
    friend UiSliceBuilder &RequireActiveBuilder() noexcept;
#if WUI_TK_DSL_HAS_SDL3
    friend UiContext *GetActiveDialogContext() noexcept;
#endif

    void rebind_borrowed(wui_tk_imm_ctx *borrowed) noexcept {
        m_borrowed_imm = borrowed;
        m_anims.RebindBorrowed(borrowed ? wui_tk_imm_anims(borrowed) : nullptr);
        m_builder_stack.clear();
        m_fallback_builder.reset();
        m_scroll_cache.clear();
        m_text_cache.clear();
        m_slices_dirty = true;
    }

public:
    UiContext() : m_owning(true) {
        const wui_tk_palette pal = ToWuiPalette(Theme::Get());
        const wui_tk_metrics met = wui_tk_theme_metrics();
        wui_tk_font_system *sys = detail::shared_font_state().external
            ? detail::shared_font_state().external
            : detail::shared_font_state().owned.get();
        (void)wui_tk_imm_init(&m_owned_imm, &pal, &met, sys);
        m_anims.RebindBorrowed(wui_tk_imm_anims(&m_owned_imm));
#if WUI_TK_DSL_HAS_SDL3
        wui_tk_imm_clipboard_hooks clip = wui_tk_host_sdl3_clipboard_hooks();
        wui_tk_imm_set_clipboard(&m_owned_imm, &clip);
#endif
    }

    ~UiContext() noexcept {
        if (detail::current_ui_ctx_slot() == this) {
            detail::current_ui_ctx_slot() = nullptr;
            if (wui_tk_imm_current() == raw()) {
                wui_tk_imm_set_current(nullptr);
            }
        }
        m_deferred_storage.clear();
        m_fallback_builder.reset();
        m_builder_stack.clear();
        if (m_owning) {
#if WUI_TK_DSL_HAS_SDL3
            wui_tk_host_sdl3_destroy(&m_sdl_state);
#endif
            wui_tk_scene_destroy(&m_frame_scene);
            wui_tk_imm_destroy(&m_owned_imm);
        }
    }

    UiContext(const UiContext &) = delete;
    UiContext &operator=(const UiContext &) = delete;

    void SetWindow(struct SDL_Window *window, uint32_t viewportId = 1) noexcept {
        m_window = window;
        m_viewport_id = viewportId;
        wui_tk_imm_set_viewport_id(raw(), viewportId);
    }
    [[nodiscard]] struct SDL_Window *GetWindow() const noexcept { return m_window; }
    [[nodiscard]] uint32_t GetViewportId() const noexcept { return wui_tk_imm_viewport_id(raw()); }

    void SetDisplaySize(Vec2 logicalSize, float devicePixelRatio = 1.0f) noexcept {
        wui_tk_imm_set_display_size(raw(), logicalSize, devicePixelRatio);
    }
    [[nodiscard]] Vec2 GetDisplaySize() const noexcept { return Vec2(wui_tk_imm_display_size(raw())); }
    [[nodiscard]] float GetDevicePixelRatio() const noexcept {
        return wui_tk_imm_device_pixel_ratio(raw());
    }

    void SetMotionPreset(UiMotionPreset preset) noexcept {
        wui_tk_imm_set_motion_preset(raw(), static_cast<wui_tk_motion_preset>(preset));
    }
    [[nodiscard]] UiMotionPreset GetMotionPreset() const noexcept {
        return static_cast<UiMotionPreset>(wui_tk_imm_motion_preset(raw()));
    }
    void SetScriptForceMotionOff(bool forceOff) noexcept {
        wui_tk_imm_set_script_force_motion_off(raw(), forceOff);
    }

    void ProcessSdlEvent(const union SDL_Event &event) noexcept {
#if WUI_TK_DSL_HAS_SDL3
        if (wui_tk_host_sdl3_push_event(&m_sdl_state, &event)) {
            m_has_sdl_events = true;
        }
#else
        (void)event;
#endif
    }

    void AddMousePosEvent(float x, float y) noexcept {
        if (m_has_pending_mouse) {
            m_pending_input.MouseDelta.X += x - m_pending_input.MousePos.X;
            m_pending_input.MouseDelta.Y += y - m_pending_input.MousePos.Y;
        }
        m_pending_input.MousePos = { x, y };
        m_has_pending_mouse = true;
    }

    void AddMouseButtonEvent(UiMouseButton button, bool down) noexcept {
        const size_t b = static_cast<size_t>(button);
        if (b >= static_cast<size_t>(UiMouseButton::Count)) {
            return;
        }
        if (down) {
            if (!m_pending_input.MouseDown[b]) {
                m_pending_input.MouseClicked[b] = true;
                m_pending_input.MouseClickOrigin[b] = m_pending_input.MousePos;
                m_pending_press[b] = true;
                m_pending_press_pos[b] = m_pending_input.MousePos;
            }
            m_pending_input.MouseDown[b] = true;
        } else {
            if (m_pending_input.MouseDown[b]) {
                m_pending_input.MouseReleased[b] = true;
            }
            m_pending_input.MouseDown[b] = false;
        }
    }

    void AddMouseWheelEvent(float wheelX, float wheelY) noexcept {
        m_pending_input.WheelX += wheelX;
        m_pending_input.WheelY += wheelY;
    }

    void AddKeyEvent(uint32_t keycode, bool down, uint8_t mods = UiMod_None) noexcept {
        const uint32_t tr = detail::TranslateSyntheticKey(keycode);
        m_pending_input.Mods = mods;
        if (down) {
            m_pending_input.KeysPressed.push_back({ tr, false });
            if (std::find(m_pending_input.KeysDown.begin(), m_pending_input.KeysDown.end(), tr) ==
                m_pending_input.KeysDown.end()) {
                m_pending_input.KeysDown.push_back(tr);
            }
        } else {
            std::erase(m_pending_input.KeysDown, tr);
        }
    }

    void AddTextInput(std::string_view utf8) {
        m_pending_input.TextInput.append(utf8);
    }

    void BeginFrame(float dtSeconds, uint32_t nowMs) {
        FlushPendingStateSync();
        for (size_t b = 0; b < static_cast<size_t>(UiMouseButton::Count); b++) {
            if (!m_pending_press[b]) {
                continue;
            }
            const Vec2 pos = m_pending_press_pos[b];
            const float dx = pos.X - m_last_click_pos[b].X;
            const float dy = pos.Y - m_last_click_pos[b].Y;
            if (m_has_last_click[b] && nowMs >= m_last_click_ms[b] &&
                (nowMs - m_last_click_ms[b]) <= 400u && (dx * dx + dy * dy) <= 36.0f) {
                m_pending_input.MouseDoubleClicked[b] = true;
                m_has_last_click[b] = false;
                m_last_click_ms[b] = 0u;
            } else {
                m_has_last_click[b] = true;
                m_last_click_ms[b] = nowMs;
                m_last_click_pos[b] = pos;
            }
            m_pending_press[b] = false;
        }
        wui_tk_imm_input c_inp{};
#if WUI_TK_DSL_HAS_SDL3
        if (m_has_sdl_events && m_window) {
            wui_tk_host_sdl3_begin_frame(&m_sdl_state, m_window, nowMs, &c_inp);
        }
#endif
        c_inp.dt_seconds = dtSeconds;
        c_inp.now_ms = nowMs;

        m_active_keys_pressed.clear();
        m_active_keys_down.clear();
        m_active_text.clear();
        m_active_ime.clear();

        if (m_has_pending_mouse) {
            c_inp.mouse_pos = m_pending_input.MousePos;
            c_inp.mouse_delta.x += m_pending_input.MouseDelta.X;
            c_inp.mouse_delta.y += m_pending_input.MouseDelta.Y;
        }
        for (size_t b = 0; b < static_cast<size_t>(UiMouseButton::Count); b++) {
            c_inp.mouse_down[b] = (c_inp.mouse_down[b] != 0u || m_pending_input.MouseDown[b]) ? 1u : 0u;
            c_inp.mouse_clicked[b] =
                (c_inp.mouse_clicked[b] != 0u || m_pending_input.MouseClicked[b]) ? 1u : 0u;
            c_inp.mouse_double_clicked[b] =
                (c_inp.mouse_double_clicked[b] != 0u || m_pending_input.MouseDoubleClicked[b]) ? 1u : 0u;
            c_inp.mouse_released[b] =
                (c_inp.mouse_released[b] != 0u || m_pending_input.MouseReleased[b]) ? 1u : 0u;
            if (m_pending_input.MouseClicked[b] || m_has_pending_mouse) {
                c_inp.mouse_click_origin[b] = m_pending_input.MouseClickOrigin[b];
            }
        }
        c_inp.wheel_x += m_pending_input.WheelX;
        c_inp.wheel_y += m_pending_input.WheelY;
        c_inp.mods |= m_pending_input.Mods;

        if (c_inp.keys_pressed && c_inp.keys_pressed_count > 0u) {
            m_active_keys_pressed.insert(
                m_active_keys_pressed.end(), c_inp.keys_pressed, c_inp.keys_pressed + c_inp.keys_pressed_count);
        }
        for (const auto &kp : m_pending_input.KeysPressed) {
            m_active_keys_pressed.push_back(wui_tk_imm_key_event{
                kp.Keycode, static_cast<uint8_t>(kp.Repeat ? 1u : 0u), { 0, 0, 0 }
            });
        }
        if (c_inp.keys_down && c_inp.keys_down_count > 0u) {
            m_active_keys_down.insert(
                m_active_keys_down.end(), c_inp.keys_down, c_inp.keys_down + c_inp.keys_down_count);
        }
        for (uint32_t kd : m_pending_input.KeysDown) {
            if (std::find(m_active_keys_down.begin(), m_active_keys_down.end(), kd) == m_active_keys_down.end()) {
                m_active_keys_down.push_back(kd);
            }
        }
        if (c_inp.text_input.data && c_inp.text_input.len > 0u) {
            m_active_text.append(c_inp.text_input.data, c_inp.text_input.len);
        }
        m_active_text.append(m_pending_input.TextInput);
        if (c_inp.ime_composition.data && c_inp.ime_composition.len > 0u) {
            m_active_ime.append(c_inp.ime_composition.data, c_inp.ime_composition.len);
        } else {
            m_active_ime = m_pending_input.ImeComposition;
            c_inp.ime_cursor = m_pending_input.ImeCursor;
            c_inp.ime_selection_len = m_pending_input.ImeSelectionLen;
        }

        c_inp.keys_pressed = m_active_keys_pressed.empty() ? nullptr : m_active_keys_pressed.data();
        c_inp.keys_pressed_count = m_active_keys_pressed.size();
        c_inp.keys_down = m_active_keys_down.empty() ? nullptr : m_active_keys_down.data();
        c_inp.keys_down_count = m_active_keys_down.size();
        c_inp.text_input = to_str(m_active_text);
        c_inp.ime_composition = to_str(m_active_ime);

        const Vec2 disp = GetDisplaySize();
        const wui_tk_rect2f vp{ 0.0f, 0.0f, disp.X, disp.Y };
        (void)wui_tk_imm_begin_frame(raw(), &m_frame_scene, vp, &c_inp);

        /* Reset single-frame synthetic triggers after merging into c_inp. */
        m_pending_input.MouseDelta = { 0.0f, 0.0f };
        m_pending_input.MouseClicked.fill(false);
        m_pending_input.MouseDoubleClicked.fill(false);
        m_pending_input.MouseReleased.fill(false);
        m_pending_input.WheelX = 0.0f;
        m_pending_input.WheelY = 0.0f;
        m_pending_input.KeysPressed.clear();
        m_pending_input.TextInput.clear();

        /* Refresh UiInputState mirror from active C snapshot. */
        sync_input_mirror();
        m_builder_stack.clear();
        m_fallback_builder.reset();
        m_slices_dirty = true;
    }

    void EndFrame() {
        FlushPendingStateSync();
        (void)wui_tk_imm_end_frame(raw());
#if WUI_TK_DSL_HAS_SDL3
        if (m_has_sdl_events) {
            wui_tk_host_sdl3_end_frame(&m_sdl_state);
            m_has_sdl_events = false;
        }
#endif
        m_deferred_storage.clear();
        m_slices_dirty = true;
    }

    void FlushPendingStateSync() const noexcept {
        flush_modified_scroll_states();
        flush_modified_text_states();
    }

    [[nodiscard]] uint64_t GetFrameIndex() const noexcept { return wui_tk_imm_frame_index(raw()); }
    [[nodiscard]] float GetDeltaTime() const noexcept { return wui_tk_imm_delta_time(raw()); }
    [[nodiscard]] uint32_t GetNowMs() const noexcept { return wui_tk_imm_now_ms(raw()); }
    [[nodiscard]] double GetTimeSeconds() const noexcept { return wui_tk_imm_time_seconds(raw()); }

    [[nodiscard]] const UiInputState &GetInput() const noexcept {
        sync_input_mirror();
        return m_input_mirror;
    }
    [[nodiscard]] UiInputState &GetMutableInput() noexcept {
        sync_input_mirror();
        return m_input_mirror;
    }
    [[nodiscard]] UiWidgetAnimTable &GetAnimations() noexcept { return m_anims; }
    [[nodiscard]] const UiWidgetAnimTable &GetAnimations() const noexcept { return m_anims; }

    UiSliceBuilder &BeginSlice(std::string_view name, RectF bounds, bool forceRebuild = true) {
        wui_tk_slice *sl = wui_tk_imm_begin_named_slice(raw(), to_str(name), bounds, forceRebuild);
        m_builder_stack.emplace_back(*this, raw(), sl, bounds);
        return m_builder_stack.back();
    }

    void EndSlice() noexcept {
        FlushPendingStateSync();
        if (!m_builder_stack.empty()) {
            m_builder_stack.pop_back();
        }
        (void)wui_tk_imm_end_slice(raw());
        m_slices_dirty = true;
    }

    [[nodiscard]] UiPanelSlice *FindSlice(std::string_view name) {
        refresh_slices_cache();
        for (UiPanelSlice &s : m_slices_cache) {
            if (s.Name == name) {
                return &s;
            }
        }
        if (const wui_tk_slice *raw_sl = wui_tk_imm_find_slice(raw(), to_str(name))) {
            UiPanelSlice &slot = m_find_cache[std::string(name)];
            slot = UiPanelSlice::FromRaw(raw_sl);
            slot.Name = std::string(name);
            wui_tk_imm_slice_meta meta{};
            if (wui_tk_imm_slice_info(raw(), raw_sl, &meta)) {
                slot.GlobalClipBase = meta.global_clip_base;
                slot.GlobalTransformBase = meta.global_xform_base;
            }
            return &slot;
        }
        return nullptr;
    }

    [[nodiscard]] const UiPanelSlice *FindSlice(std::string_view name) const {
        return const_cast<UiContext *>(this)->FindSlice(name);
    }

    [[nodiscard]] const std::vector<UiPanelSlice> &GetSlices() const {
        refresh_slices_cache();
        return m_slices_cache;
    }

    [[nodiscard]] RectF GetClipSlot(uint8_t slot) const noexcept {
        const wui_tk_slice *active = wui_tk_imm_active_slice(raw());
        const wui_tk_clip_rect *clips = active ? active->clips : m_frame_scene.clips;
        const uint32_t count = active ? active->clip_count : m_frame_scene.clip_count;
        if (!clips || count == 0u) {
            const Vec2 disp = GetDisplaySize();
            return { 0.0f, 0.0f, disp.X, disp.Y };
        }
        const uint32_t idx = std::min<uint32_t>(slot, count - 1u);
        return RectF(wui_tk_clip_rect_to_rect2f(clips[idx]));
    }

    [[nodiscard]] UiTransform GetTransformSlot(uint8_t slot) const noexcept {
        const wui_tk_slice *active = wui_tk_imm_active_slice(raw());
        const wui_tk_xform *xfs = active ? active->xforms : m_frame_scene.xforms;
        const uint32_t count = active ? active->xform_count : m_frame_scene.xform_count;
        if (!xfs || count == 0u) {
            return UiTransform{};
        }
        const uint32_t idx = std::min<uint32_t>(slot, count - 1u);
        return FromWuiXform(xfs[idx]);
    }

    [[nodiscard]] UiSliceBuilder *GetActiveBuilder() noexcept {
        if (!m_builder_stack.empty()) {
            return &m_builder_stack.back();
        }
        if (wui_tk_slice *sl = wui_tk_imm_active_slice(raw())) {
            m_fallback_builder = UiSliceBuilder(*this, raw(), sl, RectF(sl->bounds));
            return &*m_fallback_builder;
        }
        return nullptr;
    }

    bool BeginChild(
        std::string_view id,
        Vec2 size,
        bool padded = false,
        bool scrollable = true) noexcept {
        FlushPendingStateSync();
        return wui_tk_imm_begin_child(raw(), to_str(id), size, padded, scrollable);
    }
    void EndChild() noexcept {
        FlushPendingStateSync();
        wui_tk_imm_end_child(raw());
        refresh_cached_scroll_states();
    }

    uint32_t UploadWaveformPeaks(
        const void *cacheKey,
        std::span<const float> normalizedSamples) noexcept {
        return wui_tk_imm_upload_waveform_peaks(
            raw(), cacheKey, normalizedSamples.data(), normalizedSamples.size());
    }

    [[nodiscard]] UiId GetHoveredId() const noexcept { return wui_tk_imm_hovered_id(raw()); }
    [[nodiscard]] UiId GetPreviousHoveredId() const noexcept { return wui_tk_imm_prev_hovered_id(raw()); }
    [[nodiscard]] UiId GetActiveId() const noexcept { return wui_tk_imm_active_id(raw()); }
    [[nodiscard]] UiId GetPreviousActiveId() const noexcept { return wui_tk_imm_prev_active_id(raw()); }
    [[nodiscard]] UiId GetFocusedFieldId() const noexcept { return wui_tk_imm_focused_field_id(raw()); }
    [[nodiscard]] bool HasActiveScrollSprings() const noexcept {
        return wui_tk_imm_has_active_scroll_springs(raw());
    }
    [[nodiscard]] bool WantsKeyboardCapture() const noexcept {
        return wui_tk_imm_wants_keyboard_capture(raw());
    }
    void SetActiveId(UiId id) noexcept { wui_tk_imm_set_active_id(raw(), id); }
    void ClearActiveId() noexcept { wui_tk_imm_clear_active_id(raw()); }
    void SetFocusedFieldId(UiId id) noexcept { wui_tk_imm_set_focused_field_id(raw(), id); }
    void RequestFocusNextItem() noexcept { wui_tk_imm_request_focus_next_item(raw()); }
    void MarkActiveEdited() noexcept { wui_tk_imm_mark_active_edited(raw()); }

    [[nodiscard]] bool IsMouseClicked(UiMouseButton button = UiMouseButton::Left) const noexcept {
        const wui_tk_imm_input *inp = wui_tk_imm_input_state(raw());
        const size_t b = static_cast<size_t>(button);
        return inp && b < static_cast<size_t>(UiMouseButton::Count) && inp->mouse_clicked[b] != 0u;
    }
    [[nodiscard]] bool IsMouseDoubleClicked(UiMouseButton button = UiMouseButton::Left) const noexcept {
        const wui_tk_imm_input *inp = wui_tk_imm_input_state(raw());
        const size_t b = static_cast<size_t>(button);
        return inp && b < static_cast<size_t>(UiMouseButton::Count) && inp->mouse_double_clicked[b] != 0u;
    }
    [[nodiscard]] bool IsMouseDown(UiMouseButton button = UiMouseButton::Left) const noexcept {
        const wui_tk_imm_input *inp = wui_tk_imm_input_state(raw());
        const size_t b = static_cast<size_t>(button);
        return inp && b < static_cast<size_t>(UiMouseButton::Count) && inp->mouse_down[b] != 0u;
    }
    [[nodiscard]] bool IsMouseReleased(UiMouseButton button = UiMouseButton::Left) const noexcept {
        const wui_tk_imm_input *inp = wui_tk_imm_input_state(raw());
        const size_t b = static_cast<size_t>(button);
        return inp && b < static_cast<size_t>(UiMouseButton::Count) && inp->mouse_released[b] != 0u;
    }
    [[nodiscard]] bool IsMouseDragging(
        UiMouseButton button = UiMouseButton::Left,
        float thresholdPx = 3.0f) const noexcept {
        return wui_tk_imm_is_mouse_dragging(
            raw(), static_cast<wui_tk_mouse_button>(button), thresholdPx);
    }

    [[nodiscard]] bool IsKeyPressed(uint32_t sdlKeycode, bool allowRepeat = true) const noexcept {
        const wui_tk_imm_input *inp = wui_tk_imm_input_state(raw());
        if (!inp || !inp->keys_pressed) {
            return false;
        }
        const uint32_t target = detail::TranslateSyntheticKey(sdlKeycode);
        for (size_t i = 0; i < inp->keys_pressed_count; i++) {
            const wui_tk_imm_key_event &ev = inp->keys_pressed[i];
            if (ev.keycode == target && (allowRepeat || ev.repeat == 0u)) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool IsKeyDown(uint32_t sdlKeycode) const noexcept {
        const wui_tk_imm_input *inp = wui_tk_imm_input_state(raw());
        if (!inp || !inp->keys_down) {
            return false;
        }
        const uint32_t target = detail::TranslateSyntheticKey(sdlKeycode);
        for (size_t i = 0; i < inp->keys_down_count; i++) {
            if (inp->keys_down[i] == target) {
                return true;
            }
        }
        return false;
    }

    void SetCursor(UiCursor cursor) noexcept {
        wui_tk_imm_set_cursor(raw(), static_cast<wui_tk_cursor>(cursor));
    }
    [[nodiscard]] UiCursor GetRequestedCursor() const noexcept {
        return static_cast<UiCursor>(wui_tk_imm_cursor(raw()));
    }

    [[nodiscard]] bool GetBoolState(UiId id, bool defaultValue) const noexcept {
        return wui_tk_imm_get_bool_state(raw(), id, defaultValue);
    }
    void SetBoolState(UiId id, bool value) noexcept { wui_tk_imm_set_bool_state(raw(), id, value); }

    [[nodiscard]] UiScrollState &GetScrollState(UiId id) {
        flush_modified_scroll_states();
        ScrollCacheEntry &entry = m_scroll_cache[id];
        wui_tk_imm_scroll_state cur{};
        if (wui_tk_imm_get_scroll_state(raw(), id, &cur)) {
            sync_scroll_entry_from_c(entry, id, cur);
        } else {
            bind_scroll_entry_links(entry, id);
        }
        return entry.Val;
    }

    [[nodiscard]] const UiScrollState &GetScrollState(UiId id) const {
        return const_cast<UiContext *>(this)->GetScrollState(id);
    }

    [[nodiscard]] UiTextFieldState &GetTextFieldState(UiId id) {
        flush_modified_text_states();
        TextCacheEntry &entry = m_text_cache[id];
        wui_tk_imm_text_field_info cur{};
        if (wui_tk_imm_get_text_field_state(raw(), id, &cur)) {
            entry.Val.CursorByte = cur.cursor_byte;
            entry.Val.SelectionAnchorByte = cur.selection_anchor_byte;
            entry.Val.ScrollX = cur.scroll_x;
            entry.Val.ScrollY = cur.scroll_y;
            entry.Val.LastBlinkResetMs = cur.last_blink_reset_ms;
            entry.Val.Initialized = (cur.initialized != 0u);
            entry.Snapshot = cur;
        }
        return entry.Val;
    }

    void SetTextFieldSelection(
        UiId id,
        size_t cursorByte,
        size_t anchorByte,
        uint32_t blinkResetMs) noexcept {
        wui_tk_imm_text_field_info cur{};
        (void)wui_tk_imm_get_text_field_state(raw(), id, &cur);
        cur.cursor_byte = cursorByte;
        cur.selection_anchor_byte = anchorByte;
        cur.last_blink_reset_ms = blinkResetMs;
        cur.initialized = 1u;
        (void)wui_tk_imm_set_text_field_state(raw(), id, &cur);
        auto it = m_text_cache.find(id);
        if (it != m_text_cache.end()) {
            it->second.Val.CursorByte = cursorByte;
            it->second.Val.SelectionAnchorByte = anchorByte;
            it->second.Val.LastBlinkResetMs = blinkResetMs;
            it->second.Val.Initialized = true;
            it->second.Snapshot = cur;
        }
    }

    void BeginDragDropPayload(
        std::string_view type,
        const void *data,
        size_t bytes,
        std::string_view previewLabel,
        UiId sourceId) noexcept {
        wui_tk_imm_begin_drag_drop_payload(
            raw(), to_str(type), data, bytes, to_str(previewLabel), sourceId);
    }

    [[nodiscard]] std::optional<UiDragDropPayload> GetDragDropPayload() const {
        return convert_payload(wui_tk_imm_get_drag_drop_payload(raw()));
    }

    [[nodiscard]] std::optional<UiDragDropPayload> AcceptDragDropPayload(std::string_view type) {
        return convert_payload(wui_tk_imm_accept_drag_drop_payload(raw(), to_str(type)));
    }

    void OpenPopup(std::string_view id, std::optional<Vec2> anchor = std::nullopt) noexcept {
        wui_tk_imm_open_popup(
            raw(), to_str(id),
            anchor.has_value() ? static_cast<wui_tk_vec2f>(*anchor) : wui_tk_vec2f{ 0.0f, 0.0f },
            anchor.has_value());
    }
    bool BeginPopup(std::string_view id, Vec2 minSize = { 160.0f, 0.0f }) noexcept {
        return wui_tk_imm_begin_popup(raw(), to_str(id), minSize);
    }
    void EndPopup() noexcept { wui_tk_imm_end_popup(raw()); }
    void CloseCurrentPopup() noexcept { wui_tk_imm_close_current_popup(raw()); }
    void CloseAllPopups() noexcept { wui_tk_imm_close_all_popups(raw()); }
    [[nodiscard]] bool IsPopupOpen(std::string_view id) const noexcept {
        return wui_tk_imm_is_popup_open(raw(), to_str(id));
    }
    [[nodiscard]] int GetPopupDepth() const noexcept { return wui_tk_imm_popup_depth(raw()); }
    [[nodiscard]] uint32_t GetTopPopupId() const noexcept { return wui_tk_imm_top_popup_id(raw()); }

    void SetTooltip(std::string_view text) noexcept { wui_tk_imm_set_tooltip(raw(), to_str(text)); }
    [[nodiscard]] bool HasPendingHoverDelay() const noexcept {
        return wui_tk_imm_has_pending_hover_delay(raw());
    }

    void DeferAction(std::function<void()> action) {
        if (!action) {
            return;
        }
        auto slot = std::make_unique<std::function<void()>>(std::move(action));
        if (m_owning) {
            std::function<void()> *raw_ptr = slot.get();
            m_deferred_storage.push_back(std::move(slot));
            wui_tk_imm_defer_action(raw(), &run_owned_deferred, raw_ptr);
        } else {
            wui_tk_imm_defer_action(raw(), &run_borrowed_deferred, slot.release());
        }
    }

    [[nodiscard]] bool NeedsAnimationFrame() const noexcept {
        FlushPendingStateSync();
        return wui_tk_imm_needs_animation_frame(raw());
    }

    [[nodiscard]] UiWindowSceneView BuildWindowSceneView(ColorRgba8 clearColor) const {
        const Vec2 disp = GetDisplaySize();
        m_view_instances.clear();
        m_view_instances.reserve(m_frame_scene.instance_count);
        for (uint32_t i = 0u; i < m_frame_scene.instance_count; i++) {
            m_view_instances.push_back(FromWuiInstance(m_frame_scene.instances[i]));
        }
        m_view_transforms.clear();
        m_view_transforms.reserve(m_frame_scene.xform_count);
        for (uint32_t i = 0u; i < m_frame_scene.xform_count; i++) {
            m_view_transforms.push_back(FromWuiXform(m_frame_scene.xforms[i]));
        }
        m_view_clips.clear();
        m_view_clips.reserve(m_frame_scene.clip_count);
        for (uint32_t i = 0u; i < m_frame_scene.clip_count; i++) {
            const wui_tk_clip_rect cr = m_frame_scene.clips[i];
            m_view_clips.push_back(UiClipRect{ cr.min_x, cr.min_y, cr.max_x, cr.max_y });
        }
        m_view_waveforms.clear();
        m_view_waveforms.reserve(m_frame_scene.waveform_count);
        for (uint32_t i = 0u; i < m_frame_scene.waveform_count; i++) {
            const wui_tk_waveform_draw wd = m_frame_scene.waveforms[i];
            m_view_waveforms.push_back(UiWaveformDraw{
                wd.sample_offset, wd.sample_count, wd.source_start_sample, wd.samples_per_logical_px
            });
        }
        size_t peak_count = 0u;
        const uint16_t *peaks = wui_tk_imm_waveform_peaks(raw(), &peak_count);

        UiWindowSceneView view{};
        view.Window = m_window;
        view.LogicalWidth = disp.X;
        view.LogicalHeight = disp.Y;
        view.DevicePixelRatio = GetDevicePixelRatio();
        view.FrameTimeMs = GetNowMs();
        view.ClearColor = clearColor;
        view.Instances = m_view_instances;
        view.Transforms = m_view_transforms;
        view.ClipRects = m_view_clips;
        view.WaveformDraws = m_view_waveforms;
        if (peaks && peak_count > 0u) {
            view.WaveformPeaks = std::span<const uint16_t>{ peaks, peak_count };
        }
        const uint32_t now = GetNowMs();
        view.HasActiveGpuTransitions = m_anims.HasActiveTransitions(now);
        view.TransitionsEndMs = m_anims.LatestTransitionEndMs();
        view.RawScene = &m_frame_scene;
        return view;
    }

    [[nodiscard]] wui_tk_imm_ctx *GetRawContext() noexcept { return raw(); }
    [[nodiscard]] const wui_tk_imm_ctx *GetRawContext() const noexcept { return raw(); }
    [[nodiscard]] wui_tk_scene &GetFrameScene() noexcept { return m_frame_scene; }
    [[nodiscard]] const wui_tk_scene &GetFrameScene() const noexcept { return m_frame_scene; }

private:
    [[nodiscard]] wui_tk_imm_ctx *raw() noexcept {
        return m_owning ? &m_owned_imm : m_borrowed_imm;
    }
    [[nodiscard]] const wui_tk_imm_ctx *raw() const noexcept {
        return m_owning ? &m_owned_imm : m_borrowed_imm;
    }

    static void run_owned_deferred(void *ud) {
        auto *fn = static_cast<std::function<void()> *>(ud);
        if (fn && *fn) {
            (*fn)();
        }
    }

    static void run_borrowed_deferred(void *ud) {
        std::unique_ptr<std::function<void()>> fn(static_cast<std::function<void()> *>(ud));
        if (fn && *fn) {
            (*fn)();
        }
    }

    static std::optional<UiDragDropPayload> convert_payload(const wui_tk_drag_drop_payload *p) {
        if (!p || p->active == 0u) {
            return std::nullopt;
        }
        UiDragDropPayload out;
        out.Type = std::string(to_sv(p->type));
        if (p->data && p->data_size > 0u) {
            out.Data.assign(p->data, p->data + p->data_size);
        }
        out.PreviewLabel = std::string(to_sv(p->preview_label));
        out.SourceId = p->source_id;
        out.Active = (p->active != 0u);
        out.Delivered = (p->delivered != 0u);
        return out;
    }

    void sync_input_mirror() const {
        const wui_tk_imm_input *inp = wui_tk_imm_input_state(raw());
        if (!inp) {
            return;
        }
        m_input_mirror.MousePos = Vec2(inp->mouse_pos);
        m_input_mirror.MouseDelta = Vec2(inp->mouse_delta);
        for (size_t b = 0; b < static_cast<size_t>(UiMouseButton::Count); b++) {
            m_input_mirror.MouseDown[b] = (inp->mouse_down[b] != 0u);
            m_input_mirror.MouseClicked[b] = (inp->mouse_clicked[b] != 0u);
            m_input_mirror.MouseDoubleClicked[b] = (inp->mouse_double_clicked[b] != 0u);
            m_input_mirror.MouseReleased[b] = (inp->mouse_released[b] != 0u);
            m_input_mirror.MouseClickOrigin[b] = Vec2(inp->mouse_click_origin[b]);
        }
        m_input_mirror.WheelX = inp->wheel_x;
        m_input_mirror.WheelY = inp->wheel_y;
        m_input_mirror.Mods = static_cast<uint8_t>(inp->mods);
        m_input_mirror.KeysPressed.clear();
        if (inp->keys_pressed && inp->keys_pressed_count > 0u) {
            m_input_mirror.KeysPressed.reserve(inp->keys_pressed_count);
            for (size_t i = 0; i < inp->keys_pressed_count; i++) {
                m_input_mirror.KeysPressed.push_back({
                    inp->keys_pressed[i].keycode,
                    inp->keys_pressed[i].repeat != 0u
                });
            }
        }
        m_input_mirror.KeysDown.clear();
        if (inp->keys_down && inp->keys_down_count > 0u) {
            m_input_mirror.KeysDown.assign(inp->keys_down, inp->keys_down + inp->keys_down_count);
        }
        m_input_mirror.TextInput = std::string(to_sv(inp->text_input));
        m_input_mirror.ImeComposition = std::string(to_sv(inp->ime_composition));
        m_input_mirror.ImeCursor = inp->ime_cursor;
        m_input_mirror.ImeSelectionLen = inp->ime_selection_len;
    }

    [[nodiscard]] static uint8_t map_slice_slot_to_global(
        uint32_t local_slot,
        uint32_t global_base,
        uint32_t local_count,
        uint32_t scene_count) noexcept {
        if (local_slot == 0u || local_count <= 1u || local_slot >= local_count || scene_count == 0u) {
            return 0u;
        }
        const uint32_t idx = global_base + (local_slot - 1u);
        const uint32_t max_valid = scene_count - 1u;
        return static_cast<uint8_t>(std::min<uint32_t>(idx, std::min<uint32_t>(max_valid, 255u)));
    }

    void refresh_slices_cache() const {
        if (!m_slices_dirty) {
            return;
        }
        m_slices_cache.clear();
        size_t n = 0u;
        const wui_tk_slice *const *arr = wui_tk_imm_ordered_slices(raw(), &n);
        if (arr && n > 0u) {
            m_slices_cache.reserve(n);
            for (size_t i = 0u; i < n; i++) {
                const wui_tk_slice *sl = arr[i];
                UiPanelSlice ps = UiPanelSlice::FromRaw(sl);
                wui_tk_imm_slice_meta meta{};
                if (wui_tk_imm_slice_info(raw(), sl, &meta)) {
                    ps.Name = std::string(to_sv(meta.name));
                    ps.GlobalClipBase = meta.global_clip_base;
                    ps.GlobalTransformBase = meta.global_xform_base;
                    for (UiInstance &inst : ps.Instances) {
                        inst.ClipSlot = map_slice_slot_to_global(
                            inst.ClipSlot, meta.global_clip_base, sl->clip_count, m_frame_scene.clip_count);
                        inst.TransformSlot = map_slice_slot_to_global(
                            inst.TransformSlot, meta.global_xform_base, sl->xform_count, m_frame_scene.xform_count);
                    }
                }
                m_slices_cache.push_back(std::move(ps));
            }
        }
        m_slices_dirty = false;
    }

    struct ScrollCacheEntry {
        UiScrollState Val{};
        wui_tk_imm_scroll_state Snapshot{};
    };

    struct TextCacheEntry {
        UiTextFieldState Val{};
        wui_tk_imm_text_field_info Snapshot{};
    };

    void bind_scroll_entry_links(ScrollCacheEntry &entry, UiId id) const noexcept {
        wui_tk_imm_ctx *im_ptr = const_cast<UiContext *>(this)->raw();
        entry.Val.ScrollY.m_ctx = im_ptr;
        entry.Val.ScrollY.m_id = id;
        entry.Val.ScrollY.m_is_x = false;
        entry.Val.ScrollY.m_snapshot_axis = &entry.Snapshot.scroll_y;
        entry.Val.ScrollX.m_ctx = im_ptr;
        entry.Val.ScrollX.m_id = id;
        entry.Val.ScrollX.m_is_x = true;
        entry.Val.ScrollX.m_snapshot_axis = &entry.Snapshot.scroll_x;
    }

    void sync_scroll_entry_from_c(ScrollCacheEntry &entry, UiId id, const wui_tk_imm_scroll_state &cur) const noexcept {
        entry.Val.ScrollY.from_raw(cur.scroll_y);
        entry.Val.ScrollX.from_raw(cur.scroll_x);
        entry.Val.ContentHeight = cur.content_height;
        entry.Val.ContentWidth = cur.content_width;
        entry.Snapshot = cur;
        bind_scroll_entry_links(entry, id);
    }

    [[nodiscard]] static bool spring_eq(const wui_tk_spring_state &a, const wui_tk_spring_state &b) noexcept {
        return a.position == b.position && a.velocity == b.velocity &&
               a.target == b.target && a.initialized == b.initialized;
    }

    void flush_modified_scroll_states() const noexcept {
        wui_tk_imm_ctx *im_ptr = const_cast<UiContext *>(this)->raw();
        if (!im_ptr) {
            return;
        }
        for (auto &[id, entry] : m_scroll_cache) {
            const wui_tk_spring_state ry = entry.Val.ScrollY.to_raw();
            const wui_tk_spring_state rx = entry.Val.ScrollX.to_raw();
            if (!spring_eq(ry, entry.Snapshot.scroll_y) ||
                !spring_eq(rx, entry.Snapshot.scroll_x) ||
                entry.Val.ContentHeight != entry.Snapshot.content_height ||
                entry.Val.ContentWidth != entry.Snapshot.content_width) {
                wui_tk_imm_scroll_state next{};
                next.scroll_y = ry;
                next.scroll_x = rx;
                next.content_height = entry.Val.ContentHeight;
                next.content_width = entry.Val.ContentWidth;
                if (wui_tk_imm_set_scroll_state(im_ptr, id, &next)) {
                    entry.Snapshot = next;
                }
            }
        }
    }

    void refresh_cached_scroll_states() const noexcept {
        wui_tk_imm_ctx *im_ptr = const_cast<UiContext *>(this)->raw();
        if (!im_ptr) {
            return;
        }
        for (auto &[id, entry] : m_scroll_cache) {
            wui_tk_imm_scroll_state cur{};
            if (wui_tk_imm_get_scroll_state(im_ptr, id, &cur)) {
                sync_scroll_entry_from_c(entry, id, cur);
            }
        }
    }

    void flush_modified_text_states() const noexcept {
        wui_tk_imm_ctx *im_ptr = const_cast<UiContext *>(this)->raw();
        if (!im_ptr) {
            return;
        }
        for (auto &[id, entry] : m_text_cache) {
            const uint8_t init_u8 = entry.Val.Initialized ? 1u : 0u;
            if (entry.Val.CursorByte != entry.Snapshot.cursor_byte ||
                entry.Val.SelectionAnchorByte != entry.Snapshot.selection_anchor_byte ||
                entry.Val.ScrollX != entry.Snapshot.scroll_x ||
                entry.Val.ScrollY != entry.Snapshot.scroll_y ||
                entry.Val.LastBlinkResetMs != entry.Snapshot.last_blink_reset_ms ||
                init_u8 != entry.Snapshot.initialized) {
                wui_tk_imm_text_field_info next{};
                next.cursor_byte = entry.Val.CursorByte;
                next.selection_anchor_byte = entry.Val.SelectionAnchorByte;
                next.scroll_x = entry.Val.ScrollX;
                next.scroll_y = entry.Val.ScrollY;
                next.last_blink_reset_ms = entry.Val.LastBlinkResetMs;
                next.initialized = init_u8;
                if (wui_tk_imm_set_text_field_state(im_ptr, id, &next)) {
                    entry.Snapshot = next;
                }
            }
        }
    }

    wui_tk_imm_ctx m_owned_imm{};
    wui_tk_imm_ctx *m_borrowed_imm = nullptr;
    bool m_owning = true;

    struct SDL_Window *m_window = nullptr;
    uint32_t m_viewport_id = 1u;
    wui_tk_scene m_frame_scene{};
    UiWidgetAnimTable m_anims{ nullptr };

#if WUI_TK_DSL_HAS_SDL3
    wui_tk_host_sdl3_state m_sdl_state{};
    bool m_has_sdl_events = false;
#endif
    UiInputState m_pending_input{};
    bool m_has_pending_mouse = false;
    std::array<bool, static_cast<size_t>(UiMouseButton::Count)> m_has_last_click{};
    std::array<uint32_t, static_cast<size_t>(UiMouseButton::Count)> m_last_click_ms{};
    std::array<Vec2, static_cast<size_t>(UiMouseButton::Count)> m_last_click_pos{};
    std::array<bool, static_cast<size_t>(UiMouseButton::Count)> m_pending_press{};
    std::array<Vec2, static_cast<size_t>(UiMouseButton::Count)> m_pending_press_pos{};

    std::vector<wui_tk_imm_key_event> m_active_keys_pressed;
    std::vector<uint32_t> m_active_keys_down;
    std::string m_active_text;
    std::string m_active_ime;
    mutable UiInputState m_input_mirror{};

    std::vector<UiSliceBuilder> m_builder_stack;
    std::optional<UiSliceBuilder> m_fallback_builder;
    mutable std::vector<UiPanelSlice> m_slices_cache;
    mutable std::unordered_map<std::string, UiPanelSlice> m_find_cache;
    mutable std::unordered_map<UiId, ScrollCacheEntry> m_scroll_cache;
    mutable std::unordered_map<UiId, TextCacheEntry> m_text_cache;
    mutable bool m_slices_dirty = true;

    std::vector<std::unique_ptr<std::function<void()>>> m_deferred_storage;
    mutable std::vector<UiInstance> m_view_instances;
    mutable std::vector<UiTransform> m_view_transforms;
    mutable std::vector<UiClipRect> m_view_clips;
    mutable std::vector<UiWaveformDraw> m_view_waveforms;
};

[[nodiscard]] inline UiContext *GetCurrentUiContext() noexcept {
    wui_tk_imm_ctx *c_cur = wui_tk_imm_current();
    UiContext *cur_slot = detail::current_ui_ctx_slot();
    if (!c_cur) {
        return cur_slot;
    }
    if (cur_slot && cur_slot->GetRawContext() == c_cur) {
        return cur_slot;
    }
    /* Return thread-local non-owning facade synchronized with active secondary dialog or raw C context. */
    thread_local UiContext borrowed_facade(UiContext::BorrowTag{}, nullptr);
    if (borrowed_facade.GetRawContext() != c_cur) {
        borrowed_facade.rebind_borrowed(c_cur);
    }
    return &borrowed_facade;
}

inline void SetCurrentUiContext(UiContext *context) noexcept {
    detail::current_ui_ctx_slot() = context;
    wui_tk_imm_set_current(context ? context->GetRawContext() : nullptr);
}

[[nodiscard]] inline UiSliceBuilder &RequireActiveBuilder() noexcept {
    thread_local wui_tk_slice dummy_slice{};
    if (UiContext *ctx = GetCurrentUiContext()) {
        if (UiSliceBuilder *b = ctx->GetActiveBuilder()) {
            return *b;
        }
        thread_local UiSliceBuilder fallback(*ctx, ctx->GetRawContext(), &dummy_slice, RectF{});
        fallback = UiSliceBuilder(*ctx, ctx->GetRawContext(), &dummy_slice, RectF{});
        return fallback;
    }
    thread_local UiContext detached_ctx(UiContext::BorrowTag{}, nullptr);
    thread_local UiSliceBuilder detached_builder(detached_ctx, nullptr, &dummy_slice, RectF{});
    return detached_builder;
}

/* ============================================================================
 * 6. Immediate-Mode Free Widget Functions (Operating on Active Imm Context)
 * ============================================================================ */

namespace detail {

[[nodiscard]] inline wui_tk_imm_ctx *imm_now() noexcept { return wui_tk_imm_current(); }

} /* namespace detail */

inline void SameLine(float offsetFromStartX = 0.0f, float spacing = -1.0f) noexcept {
    wui_tk_imm_same_line(detail::imm_now(), offsetFromStartX, spacing);
}
inline void NewLine() noexcept { wui_tk_imm_new_line(detail::imm_now()); }
inline void Dummy(Vec2 size) noexcept { wui_tk_imm_dummy(detail::imm_now(), size); }
inline void SeparatorLine() noexcept { wui_tk_imm_separator(detail::imm_now()); }
inline void BeginDisabled(bool disabled = true) noexcept {
    wui_tk_imm_begin_disabled(detail::imm_now(), disabled);
}
inline void EndDisabled() noexcept { wui_tk_imm_end_disabled(detail::imm_now()); }
inline void PushId(std::string_view id) noexcept { wui_tk_imm_push_id(detail::imm_now(), to_str(id)); }
inline void PushId(int intId) noexcept {
    wui_tk_imm_push_id_int(detail::imm_now(), static_cast<int64_t>(intId));
}
inline void PopId() noexcept { wui_tk_imm_pop_id(detail::imm_now()); }
inline void PushFont(UiFontRole role, float unscaledSizePx = 0.0f) noexcept {
    wui_tk_imm_push_font(detail::imm_now(), static_cast<wui_tk_font_role>(role), unscaledSizePx);
}
inline void PushFont(const UiFont *font, float unscaledSizePx = 0.0f) noexcept {
    PushFont(font ? font->Role : UiFontRole::Regular, unscaledSizePx);
}
inline void PopFont() noexcept { wui_tk_imm_pop_font(detail::imm_now()); }
inline void SetNextItemWidth(float width) noexcept {
    wui_tk_imm_set_next_item_width(detail::imm_now(), width);
}
[[nodiscard]] inline RectF GetLastItemRect() noexcept {
    return RectF(wui_tk_imm_last_item_rect(detail::imm_now()));
}

inline bool InputString(
    const char *label,
    std::string &value,
    uint32_t flags = UiInputText_None) {
    if (UiContext *ui = GetCurrentUiContext()) {
        ui->FlushPendingStateSync();
    }
    wui_tk_imm_input_desc desc{};
    desc.flags = flags;
    ScopedTextBuf buf(value);
    return wui_tk_imm_input_text(detail::imm_now(), wui_tk_cstr(label), &desc, buf.raw());
}

inline bool InputStringMultiline(
    const char *label,
    std::string &value,
    Vec2 size,
    uint32_t flags = UiInputText_None) {
    if (UiContext *ui = GetCurrentUiContext()) {
        ui->FlushPendingStateSync();
    }
    ScopedTextBuf buf(value);
    return wui_tk_imm_input_text_multiline(
        detail::imm_now(), wui_tk_cstr(label), size, flags | WUI_TK_INPUT_MULTILINE, buf.raw());
}

inline bool InputStringWithHint(
    const char *label,
    const char *hint,
    std::string &value,
    uint32_t flags = UiInputText_None) {
    if (UiContext *ui = GetCurrentUiContext()) {
        ui->FlushPendingStateSync();
    }
    wui_tk_imm_input_desc desc{};
    desc.hint = wui_tk_cstr(hint);
    desc.flags = flags;
    ScopedTextBuf buf(value);
    return wui_tk_imm_input_text(detail::imm_now(), wui_tk_cstr(label), &desc, buf.raw());
}

inline bool InputPath(const char *label, std::filesystem::path &value) {
    std::string utf8 = value.string();
    const bool changed = InputString(label, utf8, UiInputText_None);
    if (changed) {
        value = std::filesystem::path(utf8);
    }
    return changed;
}

[[nodiscard]] inline ColorRgba8 GetSeverityColorU32(Severity level) noexcept {
    const ThemePalette &p = Theme::Get();
    switch (level) {
        case Severity::Info: return p.Accent;
        case Severity::Warning: return p.Warning;
        case Severity::Error: return p.Danger;
    }
    return p.Accent;
}

[[nodiscard]] inline Vec4 GetSeverityColor(Severity level) noexcept {
    return Theme::ToVec4(GetSeverityColorU32(level));
}

inline void ItemTooltip(const char *text) noexcept {
    wui_tk_imm_item_tooltip(detail::imm_now(), wui_tk_cstr(text));
}

inline void DrawScrimLabel(
    UiSliceBuilder &builder,
    Vec2 position,
    ColorRgba8 color,
    std::string_view text) noexcept {
    (void)builder;
    wui_tk_imm_draw_scrim_label(detail::imm_now(), position, ToWuiColor(color), to_str(text));
}

inline bool Button(const char *label, Vec2 size = { 0.0f, 0.0f }) noexcept {
    return wui_tk_imm_button(detail::imm_now(), wui_tk_cstr(label), size);
}

inline bool PrimaryButton(const char *label, Vec2 size = { 0.0f, 0.0f }) noexcept {
    return wui_tk_imm_primary_button(detail::imm_now(), wui_tk_cstr(label), size);
}

[[nodiscard]] inline float MeasureButtonWidth(const char *label, bool primary = false) noexcept {
    return wui_tk_imm_measure_button_width(detail::imm_now(), wui_tk_cstr(label), primary);
}

inline bool IconButton(
    const char *id,
    const char *icon,
    const char *tooltip = nullptr,
    float size = 0.0f,
    bool selected = false,
    bool solidSelected = false) noexcept {
    return wui_tk_imm_icon_button(
        detail::imm_now(), wui_tk_cstr(id), wui_tk_cstr(icon),
        wui_tk_cstr(tooltip), size, selected, solidSelected);
}

inline bool Checkbox(const char *label, bool &checked) noexcept {
    return wui_tk_imm_checkbox(detail::imm_now(), wui_tk_cstr(label), &checked);
}

inline bool Selectable(
    const char *label,
    bool selected = false,
    Vec2 size = { 0.0f, 0.0f }) noexcept {
    return wui_tk_imm_selectable(detail::imm_now(), wui_tk_cstr(label), selected, size);
}

inline bool MenuItemWidget(
    const char *label,
    const char *shortcut = nullptr,
    bool checked = false,
    bool enabled = true) noexcept {
    return wui_tk_imm_menu_item(
        detail::imm_now(), wui_tk_cstr(label), wui_tk_cstr(shortcut), checked, enabled);
}

inline bool BeginCombo(const char *id, const char *preview) noexcept {
    return wui_tk_imm_begin_combo(detail::imm_now(), wui_tk_cstr(id), wui_tk_cstr(preview));
}
inline void EndCombo() noexcept { wui_tk_imm_end_combo(detail::imm_now()); }
inline bool BeginLabeledCombo(const char *id, const char *label, const char *preview) noexcept {
    return wui_tk_imm_begin_labeled_combo(
        detail::imm_now(), wui_tk_cstr(id), wui_tk_cstr(label), wui_tk_cstr(preview));
}

inline bool BeginTabBar(const char *id) noexcept {
    return wui_tk_imm_begin_tab_bar(detail::imm_now(), wui_tk_cstr(id));
}
inline bool BeginTabItem(const char *label) noexcept {
    return wui_tk_imm_begin_tab_item(detail::imm_now(), wui_tk_cstr(label));
}
inline void EndTabItem() noexcept { wui_tk_imm_end_tab_item(detail::imm_now()); }
inline void EndTabBar() noexcept { wui_tk_imm_end_tab_bar(detail::imm_now()); }

struct ZoomScrollState {
    int DragPart = 0;
    float DragStartMouseX = 0.0f;
    double DragStart = 0.0;
    double DragEnd = 0.0;
    double DragRange = 1.0;
};

inline bool HorizontalZoomScrollbar(
    const char *id,
    UiSliceBuilder &builder,
    Vec2 min,
    Vec2 max,
    double totalRange,
    double minViewSpan,
    double &viewStart,
    double &viewEnd,
    ZoomScrollState &state,
    bool *fitRequested = nullptr) noexcept {
    (void)builder;
    wui_tk_zoom_scroll_state c_st{
        static_cast<int32_t>(state.DragPart),
        state.DragStartMouseX,
        state.DragStart,
        state.DragEnd,
        state.DragRange
    };
    const bool changed = wui_tk_imm_zoom_scrollbar(
        detail::imm_now(), wui_tk_cstr(id), RectF(min, max),
        totalRange, minViewSpan, &viewStart, &viewEnd, &c_st, fitRequested);
    state.DragPart = static_cast<int>(c_st.drag_part);
    state.DragStartMouseX = c_st.drag_start_mouse_x;
    state.DragStart = c_st.drag_start;
    state.DragEnd = c_st.drag_end;
    state.DragRange = c_st.drag_range;
    return changed;
}

inline void DrawPlayhead(
    UiSliceBuilder &builder,
    float x,
    float top,
    float bottom,
    ColorRgba8 color,
    bool showLine = true) noexcept {
    (void)builder;
    wui_tk_imm_draw_playhead(detail::imm_now(), x, top, bottom, ToWuiColor(color), showLine);
}

inline bool HeaderWithIconAction(
    const char *title,
    const char *buttonId,
    const char *icon,
    const char *tooltip) noexcept {
    return wui_tk_imm_header_with_icon_action(
        detail::imm_now(), wui_tk_cstr(title), wui_tk_cstr(buttonId),
        wui_tk_cstr(icon), wui_tk_cstr(tooltip));
}

inline bool LinkButton(const char *label) noexcept {
    return wui_tk_imm_link_button(detail::imm_now(), wui_tk_cstr(label));
}

inline bool ShowAdvancedToggle(
    const char *id,
    const char *showLabel,
    const char *hideLabel,
    bool &open) noexcept {
    return wui_tk_imm_show_advanced_toggle(
        detail::imm_now(), wui_tk_cstr(id), wui_tk_cstr(showLabel), wui_tk_cstr(hideLabel), &open);
}

[[nodiscard]] inline bool IsPrimaryModifierDown(const UiInputState &input) noexcept {
    return input.IsPrimaryModifierDown();
}

[[nodiscard]] inline std::string FormatPrimaryShortcut(std::string_view key) {
    Arena scratch;
    const wui_tk_str s = wui_tk_imm_format_primary_shortcut(to_str(key), scratch.raw());
    return std::string(to_sv(s));
}

inline bool ScrubFloat(
    const char *id,
    const char *label,
    float &value,
    float speed,
    float minValue,
    float maxValue,
    const char *format = "%.0f px",
    uint32_t flags = UiSlider_None) noexcept {
    wui_tk_imm_scrub_float_desc desc{ speed, minValue, maxValue, wui_tk_cstr(format), flags, 0u };
    return wui_tk_imm_scrub_float(
        detail::imm_now(), wui_tk_cstr(id), wui_tk_cstr(label), &value, &desc);
}

inline bool ScrubFloat2(
    const char *id,
    const char *label,
    float values[2],
    float speed,
    float minValue,
    float maxValue,
    const char *format = "%.0f px",
    uint32_t flags = UiSlider_None) noexcept {
    wui_tk_imm_scrub_float_desc desc{ speed, minValue, maxValue, wui_tk_cstr(format), flags, 0u };
    return wui_tk_imm_scrub_float2(
        detail::imm_now(), wui_tk_cstr(id), wui_tk_cstr(label), values, &desc);
}

inline bool ScrubInt(
    const char *id,
    const char *label,
    int &value,
    float speed,
    int minValue,
    int maxValue,
    const char *format = "%d",
    uint32_t flags = UiSlider_None) noexcept {
    int32_t v = static_cast<int32_t>(value);
    wui_tk_imm_scrub_int_desc desc{
        speed, static_cast<int32_t>(minValue), static_cast<int32_t>(maxValue),
        wui_tk_cstr(format), flags, 0u
    };
    const bool changed = wui_tk_imm_scrub_int(
        detail::imm_now(), wui_tk_cstr(id), wui_tk_cstr(label), &v, &desc);
    value = static_cast<int>(v);
    return changed;
}

inline bool ScrubFloatBox(
    const char *id,
    float &value,
    float speed,
    float minValue,
    float maxValue,
    const char *format = "%.0f px",
    uint32_t flags = UiSlider_None) noexcept {
    wui_tk_imm_scrub_float_desc desc{ speed, minValue, maxValue, wui_tk_cstr(format), flags, 0u };
    return wui_tk_imm_scrub_float_box(detail::imm_now(), wui_tk_cstr(id), &value, &desc);
}

inline bool ScrubFloat2Box(
    const char *id,
    float values[2],
    float speed,
    float minValue,
    float maxValue,
    const char *format = "%.0f",
    uint32_t flags = UiSlider_None) noexcept {
    wui_tk_imm_scrub_float_desc desc{ speed, minValue, maxValue, wui_tk_cstr(format), flags, 0u };
    return wui_tk_imm_scrub_float2_box(detail::imm_now(), wui_tk_cstr(id), values, &desc);
}

inline bool GetLastTwoValueRect(Vec2 &min, Vec2 &max) noexcept {
    wui_tk_rect2f r{};
    if (!wui_tk_imm_last_two_value_rect(detail::imm_now(), &r)) {
        return false;
    }
    min = { r.x, r.y };
    max = { r.x + r.width, r.y + r.height };
    return true;
}

inline void AlignTextToFrame(float frameHeight) noexcept {
    wui_tk_imm_align_text_to_frame(detail::imm_now(), frameHeight);
}
inline void TextUnformatted(std::string_view text) noexcept {
    wui_tk_imm_text_unformatted(detail::imm_now(), to_str(text));
}
inline void TextColored(ColorRgba8 color, std::string_view text) noexcept {
    wui_tk_imm_text_colored(detail::imm_now(), ToWuiColor(color), to_str(text));
}
inline void BoldText(const char *text, float size = 0.0f) noexcept {
    wui_tk_imm_bold_text(detail::imm_now(), wui_tk_cstr(text), size);
}
inline void ToolHeader(const char *title, const char *description = nullptr) noexcept {
    wui_tk_imm_tool_header(detail::imm_now(), wui_tk_cstr(title), wui_tk_cstr(description));
}
inline void GroupLabel(const char *text) noexcept {
    wui_tk_imm_group_label(detail::imm_now(), wui_tk_cstr(text));
}
inline void Hint(const char *text) noexcept { wui_tk_imm_hint(detail::imm_now(), wui_tk_cstr(text)); }

inline bool BeginMenuPopup(const char *id) noexcept {
    return wui_tk_imm_begin_menu_popup(detail::imm_now(), wui_tk_cstr(id));
}
inline bool BeginMenuPopupContextItem(const char *id) noexcept {
    return wui_tk_imm_begin_menu_popup_context_item(detail::imm_now(), wui_tk_cstr(id));
}
inline void EndMenuPopup() noexcept { wui_tk_imm_end_menu_popup(detail::imm_now()); }

inline bool TreeFolderRow(
    const char *id,
    const char *label,
    bool defaultOpen,
    bool forceOpen = false) noexcept {
    return wui_tk_imm_tree_folder_row(
        detail::imm_now(), wui_tk_cstr(id), wui_tk_cstr(label),
        WUI_TK_LIT(WUI_TK_ICON_FOLDER), defaultOpen, forceOpen);
}

[[nodiscard]] inline float GetTreeItemIndent() noexcept {
    return wui_tk_imm_tree_item_indent(detail::imm_now());
}

inline bool CollapsibleSection(
    const char *id,
    const char *title,
    bool &open,
    bool *outResetClicked = nullptr,
    const char *resetTooltip = nullptr) noexcept {
    return wui_tk_imm_collapsible_section(
        detail::imm_now(), wui_tk_cstr(id), wui_tk_cstr(title),
        &open, outResetClicked, wui_tk_cstr(resetTooltip));
}

inline bool Callout(
    Severity level,
    std::string_view text,
    const char *actionLabel = nullptr) noexcept {
    return wui_tk_imm_callout(
        detail::imm_now(), static_cast<wui_tk_severity>(level), to_str(text), wui_tk_cstr(actionLabel));
}

inline void Chip(const char *text, ColorRgba8 color) noexcept {
    wui_tk_imm_chip(detail::imm_now(), wui_tk_cstr(text), ToWuiColor(color));
}

[[nodiscard]] inline float MeasureChipWidth(const char *text) noexcept {
    return wui_tk_imm_measure_chip_width(detail::imm_now(), wui_tk_cstr(text));
}

inline bool SegmentedControl(
    const char *id,
    std::span<const char *const> labels,
    int &index,
    float width = 0.0f,
    std::span<const char *const> tooltips = {}) {
    std::vector<wui_tk_str> c_labels;
    c_labels.reserve(labels.size());
    for (const char *s : labels) {
        c_labels.push_back(wui_tk_cstr(s));
    }
    std::vector<wui_tk_str> c_tips;
    if (!tooltips.empty()) {
        c_tips.reserve(tooltips.size());
        for (const char *s : tooltips) {
            c_tips.push_back(wui_tk_cstr(s));
        }
    }
    int32_t idx32 = static_cast<int32_t>(index);
    const bool changed = wui_tk_imm_segmented_control(
        detail::imm_now(), wui_tk_cstr(id), c_labels.data(), c_labels.size(),
        &idx32, width, c_tips.empty() ? nullptr : c_tips.data());
    index = static_cast<int>(idx32);
    return changed;
}

inline bool Pill(
    const char *id,
    const char *label,
    bool selected,
    float rowRight,
    bool first) noexcept {
    return wui_tk_imm_pill(detail::imm_now(), wui_tk_cstr(id), wui_tk_cstr(label), selected, rowRight, first);
}

enum class SplitterAxis {
    X = WUI_TK_SPLITTER_X,
    Y = WUI_TK_SPLITTER_Y
};

enum class SplitterAction {
    None = WUI_TK_SPLITTER_NONE,
    Move = WUI_TK_SPLITTER_MOVE,
    DoubleClick = WUI_TK_SPLITTER_DOUBLE_CLICK
};

struct SplitterEdge {
    SplitterAxis Axis = SplitterAxis::X;
    float Position = 0.0f;
    float Start = 0.0f;
    float End = 0.0f;
    float Gap = 0.0f;
};

inline SplitterAction Splitter(
    const char *id,
    SplitterEdge edge,
    bool areaBefore,
    float &size,
    float minSize,
    float maxSize) noexcept {
    const wui_tk_splitter_edge c_edge{
        static_cast<uint32_t>(edge.Axis), edge.Position, edge.Start, edge.End, edge.Gap
    };
    return static_cast<SplitterAction>(wui_tk_imm_splitter(
        detail::imm_now(), wui_tk_cstr(id), c_edge, areaBefore, &size, minSize, maxSize));
}

inline bool BeginCard(const char *id, ColorRgba8 background = 0, float padding = 14.0f) noexcept {
    return wui_tk_imm_begin_card(detail::imm_now(), wui_tk_cstr(id), ToWuiColor(background), padding);
}
inline void EndCard() noexcept { wui_tk_imm_end_card(detail::imm_now()); }

inline void RequestRedraw() noexcept { wui_tk_imm_request_redraw(); }
[[nodiscard]] inline bool TakeRedrawRequest() noexcept { return wui_tk_imm_take_redraw_request(); }
inline void RequestRedrawIn(int milliseconds) noexcept {
    wui_tk_imm_request_redraw_in(static_cast<int32_t>(milliseconds));
}
[[nodiscard]] inline std::optional<int> TakeRedrawWaitMilliseconds() noexcept {
    int32_t ms = 0;
    if (!wui_tk_imm_take_redraw_wait_ms(&ms)) {
        return std::nullopt;
    }
    return static_cast<int>(ms);
}

inline void Spinner(float radius, ColorRgba8 color) noexcept {
    wui_tk_imm_spinner(detail::imm_now(), radius, ToWuiColor(color));
}
inline void ProgressBar(float fraction, Vec2 size) noexcept {
    wui_tk_imm_progress_bar(detail::imm_now(), fraction, size);
}
inline void DrawIconAt(
    UiSliceBuilder &builder,
    const char *icon,
    Vec2 center,
    float size,
    ColorRgba8 color) noexcept {
    (void)builder;
    wui_tk_imm_draw_icon_at(detail::imm_now(), wui_tk_cstr(icon), center, size, ToWuiColor(color));
}
inline void DashedRect(
    UiSliceBuilder &builder,
    Vec2 min,
    Vec2 max,
    ColorRgba8 color,
    float thickness,
    float rounding = 0.0f,
    float dash = 6.0f,
    float gap = 4.0f) noexcept {
    (void)builder;
    wui_tk_imm_dashed_rect(
        detail::imm_now(), RectF(min, max), ToWuiColor(color), thickness, rounding, dash, gap);
}

struct DialogButton {
    const char *Label = "";
    bool Primary = false;
    bool Enabled = true;
};

inline int DialogButtons(
    std::span<const DialogButton> buttons,
    float minWidth = 110.0f,
    const char *note = nullptr,
    std::span<const char *const> scriptTargets = {}) {
    std::vector<wui_tk_dialog_button_desc> c_btns;
    c_btns.reserve(buttons.size());
    for (size_t i = 0; i < buttons.size(); i++) {
        wui_tk_dialog_button_desc d{};
        d.label = wui_tk_cstr(buttons[i].Label);
        d.primary = buttons[i].Primary ? 1u : 0u;
        d.enabled = buttons[i].Enabled ? 1u : 0u;
        if (i < scriptTargets.size() && scriptTargets[i]) {
            d.script_target = wui_tk_cstr(scriptTargets[i]);
        }
        c_btns.push_back(d);
    }
    return static_cast<int>(wui_tk_imm_dialog_buttons(
        detail::imm_now(), c_btns.data(), c_btns.size(), minWidth, wui_tk_cstr(note)));
}

inline bool CenteredButton(const char *label, bool primary = true, float minWidth = 0.0f) noexcept {
    return wui_tk_imm_centered_button(detail::imm_now(), wui_tk_cstr(label), primary, minWidth);
}

inline void CenteredStatus(
    const char *icon,
    ColorRgba8 color,
    const char *title,
    const char *subtitle = nullptr) noexcept {
    wui_tk_imm_centered_status(
        detail::imm_now(), wui_tk_cstr(icon), ToWuiColor(color),
        wui_tk_cstr(title), wui_tk_cstr(subtitle));
}

enum class LayoutPictogram {
    Full = WUI_TK_PICTOGRAM_FULL,
    SplitTop = WUI_TK_PICTOGRAM_SPLIT_TOP,
    SplitBottom = WUI_TK_PICTOGRAM_SPLIT_BOTTOM,
    Material = WUI_TK_PICTOGRAM_MATERIAL
};

inline void DrawLayoutPictogram(
    UiSliceBuilder &builder,
    LayoutPictogram pictogram,
    Vec2 min,
    Vec2 max,
    ColorRgba8 footageColor,
    ColorRgba8 materialColor) noexcept {
    (void)builder;
    wui_tk_imm_draw_layout_pictogram(
        detail::imm_now(), static_cast<wui_tk_layout_pictogram>(pictogram),
        RectF(min, max), ToWuiColor(footageColor), ToWuiColor(materialColor));
}

[[nodiscard]] inline std::string EllipsizeMiddle(std::string_view text, float maxWidth) {
    Arena scratch;
    return std::string(to_sv(wui_tk_imm_ellipsize_middle(
        detail::imm_now(), to_str(text), maxWidth, scratch.raw())));
}

[[nodiscard]] inline std::string FormatClock(double seconds) {
    Arena scratch;
    return std::string(to_sv(wui_tk_imm_format_clock(seconds, scratch.raw())));
}

/* ============================================================================
 * 7. Script Targets, WindowChrome Layout, and Modal Dialog Free Helpers
 * ============================================================================ */

struct ScriptTarget {
    Vec2 Min{};
    Vec2 Max{};
    uint32_t Viewport = 0u;
    bool Enabled = true;
    UiId Id = 0u;
};

inline void EnableScriptTargets(bool enabled = true) noexcept {
    wui_tk_script_targets_enable(enabled);
}
[[nodiscard]] inline bool AreScriptTargetsEnabled() noexcept {
    return wui_tk_script_targets_is_enabled();
}
inline void MarkScriptTarget(std::string_view name) noexcept {
    wui_tk_script_targets_mark(detail::imm_now(), to_str(name));
}
inline void MarkScriptTarget(std::string_view name, size_t index) noexcept {
    wui_tk_script_targets_mark_index(detail::imm_now(), to_str(name), index);
}
inline void MarkScriptTarget(std::string_view name, std::string_view suffix) noexcept {
    wui_tk_script_targets_mark_suffix(detail::imm_now(), to_str(name), to_str(suffix));
}
inline void MarkScriptTargetRect(
    std::string_view name,
    Vec2 min,
    Vec2 max,
    bool enabled = true) noexcept {
    wui_tk_script_targets_mark_rect(detail::imm_now(), to_str(name), RectF(min, max), enabled, 0u);
}
inline void RequestScriptTarget(std::string_view name) noexcept {
    wui_tk_script_targets_request(to_str(name));
}
inline void BeginScriptTargetsFrame() noexcept { wui_tk_script_targets_begin_frame(); }
inline void EndScriptTargetsFrame() noexcept { wui_tk_script_targets_end_frame(); }

[[nodiscard]] inline std::optional<ScriptTarget> FindScriptTarget(std::string_view name) noexcept {
    wui_tk_script_target t{};
    if (!wui_tk_script_targets_find(detail::imm_now(), to_str(name), &t)) {
        return std::nullopt;
    }
    return ScriptTarget{
        Vec2{ t.rect.x, t.rect.y },
        Vec2{ t.rect.x + t.rect.width, t.rect.y + t.rect.height },
        t.viewport,
        t.enabled != 0u,
        t.id
    };
}

[[nodiscard]] inline std::vector<std::string> ListScriptTargets() {
    Arena scratch;
    wui_tk_str *names = nullptr;
    size_t count = 0u;
    std::vector<std::string> out;
    if (wui_tk_script_targets_list(detail::imm_now(), scratch.raw(), &names, &count) == WUI_TK_OK &&
        names) {
        out.reserve(count);
        for (size_t i = 0; i < count; i++) {
            out.emplace_back(to_sv(names[i]));
        }
    }
    return out;
}

inline void StartButtonSizeAudit() noexcept { wui_tk_button_audit_start(); }

[[nodiscard]] inline ButtonSizeAudit FinishButtonSizeAudit(float scale = Theme::GetScale()) {
    Arena scratch;
    wui_tk_button_size_item *items = nullptr;
    size_t count = 0u;
    ButtonSizeAudit out;
    if (wui_tk_button_audit_finish(scratch.raw(), &items, &count) == WUI_TK_OK) {
        const float eff_scale = scale > 0.0f ? scale : 1.0f;
        (void)wui_tk_audit_button_items(items, count, eff_scale, 1.0f, nullptr, out.raw());
    }
    return out;
}

inline void PrepareCenteringAudit(float scale = Theme::GetScale()) noexcept {
    wui_tk_audit_prepare(Theme::GetSharedFonts(), scale);
}

[[nodiscard]] inline CenteringAudit AuditUiScene(
    const UiContext &context,
    float scale = Theme::GetScale()) {
    CenteringAudit out;
    const size_t n = 0u;
    size_t slice_n = n;
    const wui_tk_slice *const *ordered = wui_tk_imm_ordered_slices(context.GetRawContext(), &slice_n);
    if (ordered && slice_n > 0u) {
        (void)wui_tk_audit_centering_slices(
            ordered, slice_n, wui_tk_imm_fonts(context.GetRawContext()), scale, nullptr, out.raw());
    } else {
        (void)wui_tk_audit_centering(
            &context.GetFrameScene(), wui_tk_imm_fonts(context.GetRawContext()), scale, nullptr, out.raw());
    }
    return out;
}

[[nodiscard]] inline bool WriteCenteringReport(
    const std::filesystem::path &path,
    const CenteringAudit &audit,
    float scale) {
    const std::string p = path.string();
    const wui_tk_centering_tolerance tol = wui_tk_centering_tolerance_for_scale(scale);
    return wui_tk_audit_write_centering_report(to_str(p), audit.raw(), tol, scale) == WUI_TK_OK;
}

[[nodiscard]] inline bool WriteButtonSizeReport(
    const std::filesystem::path &path,
    const ButtonSizeAudit &audit,
    float scale) {
    const std::string p = path.string();
    return wui_tk_audit_write_button_report(to_str(p), audit.raw(), scale) == WUI_TK_OK;
}

enum class WindowDecorationStyle {
    Windows = WUI_TK_DECOR_WINDOWS,
    MacOS = WUI_TK_DECOR_MACOS,
    Gtk = WUI_TK_DECOR_GTK,
    Qt = WUI_TK_DECOR_QT
};

enum class WindowControl {
    Minimize = WUI_TK_WIN_CTRL_MINIMIZE,
    Maximize = WUI_TK_WIN_CTRL_MAXIMIZE,
    Close = WUI_TK_WIN_CTRL_CLOSE
};

enum class HostPlatform {
    Windows = WUI_TK_PLATFORM_WINDOWS,
    MacOS = WUI_TK_PLATFORM_MACOS,
    Linux = WUI_TK_PLATFORM_LINUX
};

enum class WindowHitArea {
    Normal = WUI_TK_HIT_NORMAL,
    Draggable = WUI_TK_HIT_DRAGGABLE,
    ResizeTopLeft = WUI_TK_HIT_RESIZE_TOP_LEFT,
    ResizeTop = WUI_TK_HIT_RESIZE_TOP,
    ResizeTopRight = WUI_TK_HIT_RESIZE_TOP_RIGHT,
    ResizeRight = WUI_TK_HIT_RESIZE_RIGHT,
    ResizeBottomRight = WUI_TK_HIT_RESIZE_BOTTOM_RIGHT,
    ResizeBottom = WUI_TK_HIT_RESIZE_BOTTOM,
    ResizeBottomLeft = WUI_TK_HIT_RESIZE_BOTTOM_LEFT,
    ResizeLeft = WUI_TK_HIT_RESIZE_LEFT
};

struct WindowDecorationLayout {
    WindowDecorationStyle Style = WindowDecorationStyle::Windows;
    bool OnLeft = false;
    std::array<WindowControl, 3> Order = {
        WindowControl::Minimize, WindowControl::Maximize, WindowControl::Close
    };
    float Width = 138.0f;

    [[nodiscard]] operator wui_tk_window_decoration_layout() const noexcept {
        return wui_tk_window_decoration_layout{
            static_cast<uint32_t>(Style),
            static_cast<uint8_t>(OnLeft ? 1u : 0u),
            {
                static_cast<uint8_t>(Order[0]),
                static_cast<uint8_t>(Order[1]),
                static_cast<uint8_t>(Order[2])
            },
            Width
        };
    }
};

[[nodiscard]] inline WindowDecorationLayout FromWuiLayout(wui_tk_window_decoration_layout l) noexcept {
    return WindowDecorationLayout{
        static_cast<WindowDecorationStyle>(l.style),
        l.on_left != 0u,
        {
            static_cast<WindowControl>(l.order[0]),
            static_cast<WindowControl>(l.order[1]),
            static_cast<WindowControl>(l.order[2])
        },
        l.width
    };
}

struct PlatformDecorationEnv {
    std::string_view XdgCurrentDesktop;
    std::string_view XdgSessionDesktop;
    std::string_view DesktopSession;
    std::string_view KdeFullSession;
    std::string_view QtPlatformTheme;
    std::string_view QtStyleOverride;
    std::string_view GtkTheme;
    std::string_view GtkDecorationLayout;
    std::string_view KWinButtonsOnLeft;
    std::string_view KWinButtonsOnRight;
};

struct WindowRect {
    float MinX = 0.0f;
    float MinY = 0.0f;
    float MaxX = 0.0f;
    float MaxY = 0.0f;
};

struct WindowHitTestInput {
    float Width = 0.0f;
    float Height = 0.0f;
    float TitleBarHeight = 0.0f;
    float ResizeBorder = 0.0f;
    bool TitleBarDraggable = true;
    std::span<const WindowRect> Interactive;
};

[[nodiscard]] inline HostPlatform GetCurrentHostPlatform() noexcept {
    return static_cast<HostPlatform>(wui_tk_chrome_current_platform());
}

[[nodiscard]] inline WindowDecorationLayout ResolveWindowDecorationLayout(
    HostPlatform platform,
    const PlatformDecorationEnv &env) noexcept {
    const wui_tk_platform_decoration_env c_env{
        to_str(env.XdgCurrentDesktop),
        to_str(env.XdgSessionDesktop),
        to_str(env.DesktopSession),
        to_str(env.KdeFullSession),
        to_str(env.QtPlatformTheme),
        to_str(env.QtStyleOverride),
        to_str(env.GtkTheme),
        to_str(env.GtkDecorationLayout),
        to_str(env.KWinButtonsOnLeft),
        to_str(env.KWinButtonsOnRight)
    };
    return FromWuiLayout(wui_tk_chrome_resolve_layout(
        static_cast<wui_tk_host_platform>(platform), &c_env));
}

[[nodiscard]] inline WindowDecorationLayout DetectWindowDecorationLayout() noexcept {
    return FromWuiLayout(wui_tk_chrome_detect_layout());
}

[[nodiscard]] inline WindowHitArea ComputeWindowHitArea(
    const WindowHitTestInput &input,
    float x,
    float y) noexcept {
    std::vector<wui_tk_chrome_rect> rects;
    rects.reserve(input.Interactive.size());
    for (const WindowRect &r : input.Interactive) {
        rects.push_back(wui_tk_chrome_rect{ r.MinX, r.MinY, r.MaxX, r.MaxY });
    }
    const wui_tk_window_hit_test_input c_in{
        input.Width,
        input.Height,
        input.TitleBarHeight,
        input.ResizeBorder,
        static_cast<uint8_t>(input.TitleBarDraggable ? 1u : 0u),
        { 0, 0, 0 },
        rects.empty() ? nullptr : rects.data(),
        rects.size()
    };
    return static_cast<WindowHitArea>(wui_tk_chrome_compute_hit_area(&c_in, x, y));
}

#if WUI_TK_DSL_HAS_SDL3

inline void SetNativeMenuReplay(bool replay) noexcept { wui_tk_menu_set_native_replay(replay); }
[[nodiscard]] inline bool UsesNativeMenus() noexcept { return wui_tk_menu_uses_native(); }

enum class MenuStyle {
    System = WUI_TK_MENU_STYLE_SYSTEM,
    Custom = WUI_TK_MENU_STYLE_CUSTOM
};

inline void SetMenuStyle(MenuStyle style) noexcept {
    wui_tk_menu_set_style(static_cast<wui_tk_menu_style>(style));
}

struct DialogOptions {
    float Width = 520.0f;
    float Height = 0.0f;
    float MinWidth = 240.0f;
    float MinHeight = 180.0f;
    bool Resizable = false;
    float PaddingX = 24.0f;
    float PaddingY = 22.0f;
    bool CompactSpacing = true;
    bool PopupTitleBar = false;
    std::function<bool()> EscapeHandled;
};

struct UiViewportInfo {
    uint32_t Id = 1;
    struct SDL_Window *Window = nullptr;
    Vec2 Pos{ 0.0f, 0.0f };
    Vec2 Size{ 0.0f, 0.0f };
};

namespace detail {

using DialogEscapeMap = std::unordered_map<std::string, std::unique_ptr<std::function<bool()>>>;

inline DialogEscapeMap &dialog_escape_gates() noexcept {
    static DialogEscapeMap gates;
    return gates;
}

inline bool dialog_escape_cb(void *userdata) {
    const auto *fn = static_cast<const std::function<bool()> *>(userdata);
    return fn && *fn && (*fn)();
}

} /* namespace detail */

inline void OpenDialog(std::string_view id) noexcept { wui_tk_dialog_open(to_str(id)); }

inline bool BeginDialog(
    std::string_view id,
    std::string_view title,
    const DialogOptions &options = {},
    bool *open = nullptr) {
    wui_tk_dialog_options c_opt = wui_tk_dialog_options_default();
    c_opt.width = options.Width;
    c_opt.height = options.Height;
    c_opt.min_width = options.MinWidth;
    c_opt.min_height = options.MinHeight;
    c_opt.padding_x = options.PaddingX;
    c_opt.padding_y = options.PaddingY;
    c_opt.resizable = options.Resizable ? 1u : 0u;
    c_opt.disable_compact_spacing = options.CompactSpacing ? 0u : 1u;
    c_opt.popup_title_bar = options.PopupTitleBar ? 1u : 0u;

    auto &gates = detail::dialog_escape_gates();
    const std::string key(id);
    if (options.EscapeHandled) {
        auto &slot = gates[key];
        if (!slot) {
            slot = std::make_unique<std::function<bool()>>();
        }
        *slot = options.EscapeHandled;
        c_opt.escape_handled = &detail::dialog_escape_cb;
        c_opt.escape_userdata = slot.get();
    } else {
        gates.erase(key);
    }

    const bool active = wui_tk_dialog_begin(
        wui_tk_imm_current(), to_str(id), to_str(title), &c_opt, open);
    if (!active) {
        gates.erase(key);
        if (!wui_tk_dialog_is_any_open()) {
            gates.clear();
        }
    }
    return active;
}

inline void EndDialog() noexcept { wui_tk_dialog_end(wui_tk_imm_current()); }
inline void CloseDialog() noexcept { wui_tk_dialog_close(); }
[[nodiscard]] inline bool IsDialogOpen(std::string_view id) noexcept {
    return wui_tk_dialog_is_open(to_str(id));
}
[[nodiscard]] inline bool IsAnyDialogOpen() noexcept { return wui_tk_dialog_is_any_open(); }

inline bool EnableDialogWindows(
    struct SDL_Window *mainWindow,
    uint64_t rendererWindowFlags,
    const wui_tk_dialog_window_hooks *hooks = nullptr) noexcept {
    return wui_tk_dialog_enable_windows(mainWindow, rendererWindowFlags, hooks);
}

inline void DisableDialogWindows() noexcept {
    detail::dialog_escape_gates().clear();
    wui_tk_dialog_disable_windows();
}

inline void ShutdownDialogs() noexcept {
    detail::dialog_escape_gates().clear();
    wui_tk_dialog_shutdown();
}

[[nodiscard]] inline bool AreDialogWindowsEnabled() noexcept {
    return wui_tk_dialog_windows_enabled();
}
[[nodiscard]] inline bool HasDialogWindowFailed() noexcept {
    return wui_tk_dialog_window_failed();
}

inline void BeginDialogWindowsFrame(
    float dtSeconds,
    uint32_t nowMs,
    UiMotionPreset motionPreset) noexcept {
    const wui_tk_palette pal = ToWuiPalette(Theme::Get());
    const wui_tk_metrics met = wui_tk_theme_metrics();
    wui_tk_dialog_begin_windows_frame(
        dtSeconds, nowMs, static_cast<wui_tk_motion_preset>(motionPreset),
        &pal, &met, Theme::GetSharedFonts());
}

inline void EndDialogWindowsFrame(
    std::vector<UiWindowSceneView> &outScenes,
    ColorRgba8 clearOverride = 0,
    bool overrideClear = false) {
    const wui_tk_dialog_scene_view *views = nullptr;
    size_t count = 0u;
    wui_tk_dialog_end_windows_frame(&views, &count);
    for (size_t i = 0u; i < count; i++) {
        const wui_tk_dialog_scene_view &dv = views[i];
        UiWindowSceneView sv{};
        sv.Window = dv.window;
        if (dv.scene) {
            sv.LogicalWidth = dv.scene->viewport.width;
            sv.LogicalHeight = dv.scene->viewport.height;
        }
        sv.DevicePixelRatio = dv.dpr;
        sv.ClearColor = overrideClear ? clearOverride : FromWuiColor(dv.clear_color);
        sv.RawScene = dv.scene;
        outScenes.push_back(sv);
    }
}

inline bool FilterDialogEvent(const union SDL_Event &event) noexcept {
    return wui_tk_dialog_filter_event(&event);
}

[[nodiscard]] inline UiViewportInfo GetInputViewport(struct SDL_Window *mainWindow = nullptr) noexcept {
    const wui_tk_imm_ctx *fallback = wui_tk_imm_current();
    const wui_tk_ui_viewport_info vi = wui_tk_dialog_input_viewport(mainWindow, fallback);
    return UiViewportInfo{ vi.viewport_id, vi.window, Vec2(vi.pos), Vec2(vi.size) };
}

[[nodiscard]] inline UiContext *GetActiveDialogContext() noexcept {
    wui_tk_imm_ctx *active = wui_tk_dialog_active_context();
    if (!active) {
        return nullptr;
    }
    if (UiContext *cur = GetCurrentUiContext()) {
        if (cur->GetRawContext() == active) {
            return cur;
        }
    }
    thread_local UiContext dlg_facade(UiContext::BorrowTag{}, nullptr);
    if (dlg_facade.GetRawContext() != active) {
        dlg_facade.rebind_borrowed(active);
    }
    return &dlg_facade;
}

[[nodiscard]] inline struct SDL_Window *GetDialogParentWindow(struct SDL_Window *window) noexcept {
    return wui_tk_dialog_parent_window(window);
}

#endif /* WUI_TK_DSL_HAS_SDL3 */

} /* namespace wui_tk */

#endif /* WUI_TK_CXX_IMM_DSL_HPP */
