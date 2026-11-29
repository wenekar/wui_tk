/* Header-only C++20 bindings for wui_tk base types, arenas, pools, PNG, and UTF-8/UAX#29. */

#ifndef WUI_TK_CXX_BASE_HPP
#define WUI_TK_CXX_BASE_HPP

#include "wui_tk/arena.h"
#include "wui_tk/color.h"
#include "wui_tk/damage.h"
#include "wui_tk/geom.h"
#include "wui_tk/handle.h"
#include "wui_tk/png.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/unicode.h"
#include "wui_tk/version.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace wui_tk {

/* Converts a std::string_view to a borrowed wui_tk_str without reading empty data. */
constexpr wui_tk_str to_str(std::string_view sv) noexcept {
    return wui_tk_str{ sv.empty() ? nullptr : sv.data(), sv.size() };
}

/* Converts a wui_tk_str to a std::string_view; returns empty view when len == 0 or data is null. */
constexpr std::string_view to_sv(wui_tk_str s) noexcept {
    return (s.len == 0 || s.data == nullptr)
        ? std::string_view{}
        : std::string_view{ s.data, s.len };
}

/* Converts a std::span<const uint8_t> to a borrowed wui_tk_bytes slice. */
constexpr wui_tk_bytes to_bytes(std::span<const uint8_t> bytes) noexcept {
    return wui_tk_bytes{ bytes.empty() ? nullptr : bytes.data(), bytes.size() };
}

/* Converts a std::span<const std::byte> to a borrowed wui_tk_bytes slice. */
inline wui_tk_bytes to_bytes(std::span<const std::byte> bytes) noexcept {
    return wui_tk_bytes{
        bytes.empty() ? nullptr : reinterpret_cast<const uint8_t *>(bytes.data()),
        bytes.size()
    };
}

/* Converts a wui_tk_bytes slice to a std::span<const uint8_t>. */
constexpr std::span<const uint8_t> to_span(wui_tk_bytes b) noexcept {
    return (b.len == 0 || b.data == nullptr)
        ? std::span<const uint8_t>{}
        : std::span<const uint8_t>{ b.data, b.len };
}

/* Owning RAII wrapper around wui_tk_arena. */
class Arena {
public:
    Arena() noexcept = default;

    explicit Arena(size_t block_size) noexcept {
        (void)wui_tk_arena_init(&m_arena, block_size);
    }

    ~Arena() noexcept {
        wui_tk_arena_destroy(&m_arena);
    }

    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;

    Arena(Arena&& other) noexcept : m_arena(other.m_arena) {
        other.m_arena = wui_tk_arena{};
    }

    Arena& operator=(Arena&& other) noexcept {
        if (this != &other) {
            wui_tk_arena_destroy(&m_arena);
            m_arena = other.m_arena;
            other.m_arena = wui_tk_arena{};
        }
        return *this;
    }

    wui_tk_status init(size_t block_size = 0) noexcept {
        wui_tk_arena_destroy(&m_arena);
        return wui_tk_arena_init(&m_arena, block_size);
    }

    void reset() noexcept { wui_tk_arena_reset(&m_arena); }
    wui_tk_arena_mark save() const noexcept { return wui_tk_arena_save(&m_arena); }
    void rewind(wui_tk_arena_mark mark) noexcept { wui_tk_arena_rewind(&m_arena, mark); }

    void *alloc(size_t size, size_t align = alignof(std::max_align_t)) noexcept {
        return wui_tk_arena_alloc(&m_arena, size, align);
    }

    void *alloc_zero(size_t size, size_t align = alignof(std::max_align_t)) noexcept {
        return wui_tk_arena_alloc_zero(&m_arena, size, align);
    }

    template <typename T>
    T *alloc_array(size_t count) noexcept {
        static_assert(std::is_trivially_destructible_v<T>, "Arena elements must be trivially destructible");
        if (count > (static_cast<size_t>(-1) / sizeof(T))) {
            return nullptr;
        }
        return static_cast<T *>(wui_tk_arena_alloc_zero(&m_arena, count * sizeof(T), alignof(T)));
    }

    wui_tk_str dup_str(std::string_view sv) noexcept {
        return wui_tk_arena_dup_str(&m_arena, to_str(sv));
    }

    wui_tk_bytes dup_bytes(std::span<const uint8_t> bytes) noexcept {
        return wui_tk_arena_dup_bytes(&m_arena, to_bytes(bytes));
    }

    wui_tk_arena *raw() noexcept { return &m_arena; }
    const wui_tk_arena *raw() const noexcept { return &m_arena; }

private:
    wui_tk_arena m_arena{};
};

/* Owning RAII wrapper around wui_tk_frame_arenas. */
class FrameArenas {
public:
    FrameArenas() noexcept = default;

    explicit FrameArenas(size_t block_size) noexcept {
        (void)wui_tk_frame_arenas_init(&m_arenas, block_size);
    }

    ~FrameArenas() noexcept {
        wui_tk_frame_arenas_destroy(&m_arenas);
    }

    FrameArenas(const FrameArenas&) = delete;
    FrameArenas& operator=(const FrameArenas&) = delete;

    FrameArenas(FrameArenas&& other) noexcept : m_arenas(other.m_arenas) {
        other.m_arenas = wui_tk_frame_arenas{};
    }

    FrameArenas& operator=(FrameArenas&& other) noexcept {
        if (this != &other) {
            wui_tk_frame_arenas_destroy(&m_arenas);
            m_arenas = other.m_arenas;
            other.m_arenas = wui_tk_frame_arenas{};
        }
        return *this;
    }

    wui_tk_arena *begin(uint64_t frame_index) noexcept {
        return wui_tk_frame_arenas_begin(&m_arenas, frame_index);
    }

    wui_tk_arena *current() noexcept {
        return wui_tk_frame_arenas_current(&m_arenas);
    }

    wui_tk_frame_arenas *raw() noexcept { return &m_arenas; }
    const wui_tk_frame_arenas *raw() const noexcept { return &m_arenas; }

private:
    wui_tk_frame_arenas m_arenas{};
};

/* Owning RAII wrapper around wui_tk_slot_pool. */
class SlotPool {
public:
    SlotPool() noexcept = default;

    explicit SlotPool(uint32_t initial_capacity) noexcept {
        (void)wui_tk_slot_pool_init(&m_pool, initial_capacity);
    }

    ~SlotPool() noexcept {
        wui_tk_slot_pool_destroy(&m_pool);
    }

    SlotPool(const SlotPool&) = delete;
    SlotPool& operator=(const SlotPool&) = delete;

    SlotPool(SlotPool&& other) noexcept : m_pool(other.m_pool) {
        other.m_pool = wui_tk_slot_pool{};
    }

    SlotPool& operator=(SlotPool&& other) noexcept {
        if (this != &other) {
            wui_tk_slot_pool_destroy(&m_pool);
            m_pool = other.m_pool;
            other.m_pool = wui_tk_slot_pool{};
        }
        return *this;
    }

    void clear() noexcept { wui_tk_slot_pool_clear(&m_pool); }
    wui_tk_slot_handle alloc() noexcept { return wui_tk_slot_pool_alloc(&m_pool); }
    bool free(wui_tk_slot_handle handle) noexcept { return wui_tk_slot_pool_free(&m_pool, handle); }
    bool is_valid(wui_tk_slot_handle handle) const noexcept { return wui_tk_slot_pool_is_valid(&m_pool, handle); }
    uint32_t lookup(wui_tk_slot_handle handle) const noexcept { return wui_tk_slot_pool_lookup(&m_pool, handle); }
    uint32_t count() const noexcept { return wui_tk_slot_pool_count(&m_pool); }

    wui_tk_slot_pool *raw() noexcept { return &m_pool; }
    const wui_tk_slot_pool *raw() const noexcept { return &m_pool; }

private:
    wui_tk_slot_pool m_pool{};
};

/* Encodes RGBA8 pixel data into an in-memory PNG byte vector. */
inline std::vector<uint8_t> encode_png_rgba8(
    std::span<const uint8_t> rgba,
    int32_t width,
    int32_t height,
    int32_t stride_bytes = 0) {
    std::vector<uint8_t> out;
    if (width <= 0 || height <= 0 || rgba.empty()) {
        return out;
    }
    const int32_t stride = stride_bytes > 0 ? stride_bytes : width * 4;
    if (rgba.size() < static_cast<size_t>(stride) * static_cast<size_t>(height)) {
        return out;
    }
    const bool ok = wui_tk_png_encode_rgba8(
        rgba.data(),
        wui_tk_vec2i{ width, height },
        stride,
        +[](void *ud, const void *bytes, size_t sz) -> bool {
            auto *vec = static_cast<std::vector<uint8_t> *>(ud);
            const auto *p = static_cast<const uint8_t *>(bytes);
            vec->insert(vec->end(), p, p + sz);
            return true;
        },
        &out);
    if (!ok) {
        out.clear();
    }
    return out;
}

inline bool write_png_rgba8(
    const char *path,
    std::span<const uint8_t> rgba,
    int32_t width,
    int32_t height,
    int32_t stride_bytes = 0) noexcept {
    const int32_t stride = stride_bytes > 0 ? stride_bytes : width * 4;
    if (width <= 0 || height <= 0 || rgba.size() < static_cast<size_t>(stride) * static_cast<size_t>(height)) {
        return false;
    }
    return wui_tk_png_write_rgba8(path, rgba.data(), wui_tk_vec2i{ width, height }, stride);
}

inline bool write_png_xrgb(
    const char *path,
    std::span<const uint32_t> px,
    int32_t width,
    int32_t height,
    int32_t stride_pixels = 0) noexcept {
    const int32_t stride = stride_pixels > 0 ? stride_pixels : width;
    if (width <= 0 || height <= 0 || px.size() < static_cast<size_t>(stride) * static_cast<size_t>(height)) {
        return false;
    }
    return wui_tk_png_write_xrgb(path, px.data(), wui_tk_vec2i{ width, height }, stride);
}

/* Ergonomic UAX#29 & UTF-8 boundary wrappers. */
namespace unicode {

inline size_t clamp_boundary(std::string_view text, size_t offset) noexcept {
    return wui_tk_utf8_clamp_boundary(to_str(text), offset);
}
inline size_t next_grapheme(std::string_view text, size_t pos) noexcept {
    return wui_tk_utf8_next_grapheme(to_str(text), pos);
}
inline size_t prev_grapheme(std::string_view text, size_t pos) noexcept {
    return wui_tk_utf8_prev_grapheme(to_str(text), pos);
}
inline size_t next_word(std::string_view text, size_t pos) noexcept {
    return wui_tk_utf8_next_word(to_str(text), pos);
}
inline size_t next_word_end(std::string_view text, size_t pos) noexcept {
    return wui_tk_utf8_next_word_end(to_str(text), pos);
}
inline size_t prev_word(std::string_view text, size_t pos) noexcept {
    return wui_tk_utf8_prev_word(to_str(text), pos);
}
inline wui_tk_uax29_prop prop_for(char32_t cp) noexcept {
    return wui_tk_uax29_prop_for(static_cast<uint32_t>(cp));
}

} // namespace unicode

} // namespace wui_tk

#endif /* WUI_TK_CXX_BASE_HPP */
