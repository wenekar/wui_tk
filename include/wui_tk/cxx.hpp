/* Optional header-only C++20 facade for wui_tk slices, spans, and owning RAII guards. */

#ifndef WUI_TK_CXX_HPP
#define WUI_TK_CXX_HPP

#include "wui_tk/anim.h"
#include "wui_tk/arena.h"
#include "wui_tk/color.h"
#include "wui_tk/damage.h"
#include "wui_tk/geom.h"
#include "wui_tk/handle.h"
#include "wui_tk/palette.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/version.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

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

/* Owning RAII wrapper around wui_tk_slice. */
class Slice {
public:
    Slice() noexcept = default;

    ~Slice() noexcept {
        wui_tk_slice_destroy(&m_slice);
    }

    Slice(const Slice&) = delete;
    Slice& operator=(const Slice&) = delete;

    Slice(Slice&& other) noexcept : m_slice(other.m_slice) {
        other.m_slice = wui_tk_slice{};
    }

    Slice& operator=(Slice&& other) noexcept {
        if (this != &other) {
            wui_tk_slice_destroy(&m_slice);
            m_slice = other.m_slice;
            other.m_slice = wui_tk_slice{};
        }
        return *this;
    }

    wui_tk_status reset(wui_tk_rect2f bounds) noexcept {
        return wui_tk_slice_reset(&m_slice, bounds);
    }

    bool is_valid() const noexcept { return wui_tk_slice_is_valid(&m_slice); }

    std::span<const wui_tk_scene_op> ops() const noexcept {
        return { m_slice.ops, m_slice.op_count };
    }

    std::span<const wui_tk_instance> instances() const noexcept {
        return { m_slice.instances, m_slice.instance_count };
    }

    wui_tk_slice *raw() noexcept { return &m_slice; }
    const wui_tk_slice *raw() const noexcept { return &m_slice; }

private:
    wui_tk_slice m_slice{};
};

/* Owning RAII wrapper around wui_tk_scene. */
class Scene {
public:
    Scene() noexcept = default;

    ~Scene() noexcept {
        wui_tk_scene_destroy(&m_scene);
    }

    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    Scene(Scene&& other) noexcept : m_scene(other.m_scene) {
        other.m_scene = wui_tk_scene{};
    }

    Scene& operator=(Scene&& other) noexcept {
        if (this != &other) {
            wui_tk_scene_destroy(&m_scene);
            m_scene = other.m_scene;
            other.m_scene = wui_tk_scene{};
        }
        return *this;
    }

    wui_tk_status reset(wui_tk_rect2f viewport) noexcept {
        return wui_tk_scene_reset(&m_scene, viewport);
    }

    wui_tk_status commit(const Slice& slice) noexcept {
        return wui_tk_slice_commit(&m_scene, slice.raw());
    }

    wui_tk_status commit_translated(const Slice& slice, wui_tk_vec2f offset, wui_tk_rect2f clip_bounds = {}) noexcept {
        return wui_tk_slice_commit_translated(&m_scene, slice.raw(), offset, clip_bounds);
    }

    bool is_valid() const noexcept { return wui_tk_scene_is_valid(&m_scene); }

    std::span<const wui_tk_scene_op> ops() const noexcept {
        return { m_scene.ops, m_scene.op_count };
    }

    std::span<const wui_tk_instance> instances() const noexcept {
        return { m_scene.instances, m_scene.instance_count };
    }

    wui_tk_scene *raw() noexcept { return &m_scene; }
    const wui_tk_scene *raw() const noexcept { return &m_scene; }

private:
    wui_tk_scene m_scene{};
};

} // namespace wui_tk

#endif /* WUI_TK_CXX_HPP */
