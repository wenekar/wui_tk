/* Vulkan VK_EXT_present_timing collector, per-target waiter thread, and clock calibration. */

#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_GNU_SOURCE)
#  define _GNU_SOURCE
#endif
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "render/gpu/vulkan/internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#  include <sched.h>
#  include <signal.h>
#  include <time.h>
#endif

#define VK_TIMING_SLICE_MIN_NS     UINT64_C(4000000)
#define VK_TIMING_SLICE_MAX_NS     UINT64_C(33000000)
#define VK_TIMING_HUNG_MIN_NS      UINT64_C(250000000)
#define VK_TIMING_HUNG_MAX_NS      UINT64_C(1000000000)
#define VK_TIMING_FOLLOWUP_NS      UINT64_C(1000000)
#define VK_TIMING_MAX_FOLLOWUPS    2u
#define VK_TIMING_CAL_RETRY_NS     UINT64_C(50000)
#define VK_TIMING_CAL_ESTIMATED_NS UINT64_C(1000000)
#define VK_TIMING_CAL_TTL_NS       UINT64_C(500000000)
#define VK_TIMING_CAL_MAX_SAMPLES  3u
#define VK_TIMING_BATCH_CAL_MAX    8u
#define VK_TIMING_COLLECT_PASS_MAX 16u

/* ---- Platform synchronization helpers ---- */

static bool vk_mutex_init(wui_tk_vk_mutex *m) {
#ifdef _WIN32
    InitializeSRWLock(m);
    return true;
#else
    return pthread_mutex_init(m, NULL) == 0;
#endif
}

static void vk_mutex_destroy(wui_tk_vk_mutex *m) {
#ifdef _WIN32
    (void)m;
#else
    (void)pthread_mutex_destroy(m);
#endif
}

static void vk_mutex_lock(wui_tk_vk_mutex *m) {
#ifdef _WIN32
    AcquireSRWLockExclusive(m);
#else
    (void)pthread_mutex_lock(m);
#endif
}

static bool vk_mutex_trylock(wui_tk_vk_mutex *m) {
#ifdef _WIN32
    return TryAcquireSRWLockExclusive(m) != 0;
#else
    return pthread_mutex_trylock(m) == 0;
#endif
}

static void vk_mutex_unlock(wui_tk_vk_mutex *m) {
#ifdef _WIN32
    ReleaseSRWLockExclusive(m);
#else
    (void)pthread_mutex_unlock(m);
#endif
}

static bool vk_cond_init(wui_tk_vk_cond *c) {
#ifdef _WIN32
    InitializeConditionVariable(c);
    return true;
#else
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) != 0) {
        return false;
    }
#  if defined(__linux__) || (defined(_POSIX_CLOCK_SELECTION) && !defined(__APPLE__))
    (void)pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
#  endif
    int rc = pthread_cond_init(c, &attr);
    (void)pthread_condattr_destroy(&attr);
    return rc == 0;
#endif
}

static void vk_cond_destroy(wui_tk_vk_cond *c) {
#ifdef _WIN32
    (void)c;
#else
    (void)pthread_cond_destroy(c);
#endif
}

static void vk_cond_wait(wui_tk_vk_cond *c, wui_tk_vk_mutex *m) {
#ifdef _WIN32
    (void)SleepConditionVariableSRW(c, m, INFINITE, 0);
#else
    (void)pthread_cond_wait(c, m);
#endif
}

static bool vk_cond_timedwait_until(wui_tk_vk_cond *c, wui_tk_vk_mutex *m, uint64_t deadline_ns) {
    uint64_t now = wui_tk_time_now_ns();
    if (deadline_ns <= now) {
        return true;
    }
#ifdef _WIN32
    uint64_t rem_ns = deadline_ns - now;
    uint64_t max_ms_ns = UINT64_C(0x7FFFFFFF) * UINT64_C(1000000);
    DWORD ms;
    if (rem_ns >= max_ms_ns) {
        ms = (DWORD)0x7FFFFFFFu;
    } else {
        uint64_t rem_ms = (rem_ns + UINT64_C(999999)) / UINT64_C(1000000);
        ms = rem_ms == 0u ? 1u : (DWORD)rem_ms;
    }
    BOOL ok = SleepConditionVariableSRW(c, m, ms, 0);
    return !ok && GetLastError() == ERROR_TIMEOUT;
#elif defined(__linux__) || (defined(_POSIX_CLOCK_SELECTION) && !defined(__APPLE__))
    struct timespec ts = {
        .tv_sec = (time_t)(deadline_ns / UINT64_C(1000000000)),
        .tv_nsec = (long)(deadline_ns % UINT64_C(1000000000)),
    };
    return pthread_cond_timedwait(c, m, &ts) == ETIMEDOUT;
#else
    struct timespec rt;
    if (clock_gettime(CLOCK_REALTIME, &rt) != 0) {
        return true;
    }
    uint64_t rem_ns = deadline_ns - now;
    uint64_t add_sec = rem_ns / UINT64_C(1000000000);
    uint64_t add_nsec = rem_ns % UINT64_C(1000000000);
    rt.tv_sec += (time_t)add_sec;
    rt.tv_nsec += (long)add_nsec;
    if (rt.tv_nsec >= 1000000000L) {
        rt.tv_sec += 1;
        rt.tv_nsec -= 1000000000L;
    }
    return pthread_cond_timedwait(c, m, &rt) == ETIMEDOUT;
#endif
}

static void vk_cond_broadcast(wui_tk_vk_cond *c) {
#ifdef _WIN32
    WakeAllConditionVariable(c);
#else
    (void)pthread_cond_broadcast(c);
#endif
}

static void vk_thread_yield(void) {
#ifdef _WIN32
    SwitchToThread();
#else
    (void)sched_yield();
#endif
}

/* ---- Time conversion, bounds, and calibration seqlock ---- */

uint64_t wui_tk_vk_qpc_to_ns(uint64_t ticks, uint64_t freq) {
    if (freq == 0u) {
        return 0u;
    }
    uint64_t sec = ticks / freq;
    uint64_t rem = ticks % freq;
    uint64_t sec_ns = (sec > UINT64_MAX / UINT64_C(1000000000))
        ? UINT64_MAX
        : sec * UINT64_C(1000000000);
    uint64_t rem_ns;
    if (rem <= UINT64_MAX / UINT64_C(1000000000)) {
        rem_ns = (rem * UINT64_C(1000000000)) / freq;
    } else {
        rem_ns = (uint64_t)(((double)rem * 1e9) / (double)freq);
    }
    return (sec_ns > UINT64_MAX - rem_ns) ? UINT64_MAX : sec_ns + rem_ns;
}

uint64_t wui_tk_vk_ns_to_qpc(uint64_t ns, uint64_t freq) {
    if (freq == 0u || ns == 0u) {
        return 0u;
    }
    uint64_t sec = ns / UINT64_C(1000000000);
    uint64_t rem = ns % UINT64_C(1000000000);
    if (sec > UINT64_MAX / freq) {
        return 0u;
    }
    uint64_t sec_ticks = sec * freq;
    uint64_t rem_ticks;
    if (freq <= UINT64_MAX / UINT64_C(1000000000)) {
        rem_ticks = (rem * freq) / UINT64_C(1000000000);
    } else {
        rem_ticks = (uint64_t)(((double)rem * (double)freq) / 1e9);
    }
    if (sec_ticks > UINT64_MAX - rem_ticks) {
        return 0u;
    }
    return sec_ticks + rem_ticks;
}

static uint64_t host_qpc_freq(const wui_tk_gpu_target *target) {
    if (target && target->timing.test_qpc_freq > 0u) {
        return target->timing.test_qpc_freq;
    }
#ifdef _WIN32
    static _Atomic uint64_t cached_freq = 0u;
    uint64_t f = atomic_load_explicit(&cached_freq, memory_order_relaxed);
    if (f == 0u) {
        LARGE_INTEGER li = {0};
        if (QueryPerformanceFrequency(&li) && li.QuadPart > 0) {
            f = (uint64_t)li.QuadPart;
            atomic_store_explicit(&cached_freq, f, memory_order_relaxed);
        }
    }
    return f;
#else
    return 0u;
#endif
}

static uint64_t clamp_u64(uint64_t v, uint64_t lo, uint64_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static uint64_t sat_add_u64(uint64_t a, uint64_t b) {
    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

uint64_t wui_tk_vk_timing_slice_ns(uint64_t refresh_ns) {
    uint64_t r = refresh_ns ? refresh_ns : WUI_TK_VK_TIMING_DEFAULT_REFRESH_NS;
    uint64_t twice = (r > UINT64_MAX / 2u) ? UINT64_MAX : r * 2u;
    return clamp_u64(twice, VK_TIMING_SLICE_MIN_NS, VK_TIMING_SLICE_MAX_NS);
}

uint64_t wui_tk_vk_timing_hung_bound_ns(uint64_t refresh_ns) {
    uint64_t r = refresh_ns ? refresh_ns : WUI_TK_VK_TIMING_DEFAULT_REFRESH_NS;
    uint64_t bound = (r > UINT64_MAX / 64u) ? UINT64_MAX : r * 64u;
    return clamp_u64(bound, VK_TIMING_HUNG_MIN_NS, VK_TIMING_HUNG_MAX_NS);
}

static uint64_t effective_slice_ns(const wui_tk_gpu_target *target, uint64_t refresh_ns) {
    if (target->timing.test_slice_ns > 0u) {
        return target->timing.test_slice_ns;
    }
    return wui_tk_vk_timing_slice_ns(refresh_ns);
}

static uint64_t effective_hung_bound_ns(const wui_tk_gpu_target *target, uint64_t refresh_ns) {
    if (target->timing.test_hung_bound_ns > 0u) {
        return target->timing.test_hung_bound_ns;
    }
    return wui_tk_vk_timing_hung_bound_ns(refresh_ns);
}

static uint64_t effective_followup_ns(const wui_tk_gpu_target *target) {
    if (target->timing.test_followup_ns > 0u) {
        return target->timing.test_followup_ns;
    }
    return VK_TIMING_FOLLOWUP_NS;
}

static uint64_t effective_cal_ttl_ns(const wui_tk_gpu_target *target) {
    if (target && target->timing.test_cal_ttl_ns > 0u) {
        return target->timing.test_cal_ttl_ns;
    }
    return VK_TIMING_CAL_TTL_NS;
}

static void sync_active_outstanding_locked(wui_tk_gpu_target *target) {
    atomic_store_explicit(&target->timing.active_outstanding_timed,
                          target->sc.outstanding_timed, memory_order_release);
}

static void cal_cache_invalidate(wui_tk_vk_swapchain *sc) {
    if (!sc) {
        return;
    }
    for (uint32_t i = 0u; i < WUI_TK_VK_CAL_CACHE_MAX; i++) {
        sc->cal_cache[i].valid = false;
    }
}

static wui_tk_vk_cal_cache_entry *cal_cache_find(
    wui_tk_vk_swapchain *sc, VkTimeDomainKHR domain, uint64_t domain_id, uint32_t stage) {
    for (uint32_t i = 0u; i < WUI_TK_VK_CAL_CACHE_MAX; i++) {
        wui_tk_vk_cal_cache_entry *e = &sc->cal_cache[i];
        if (e->valid && e->domain == domain && e->domain_id == domain_id && e->stage == stage) {
            return e;
        }
    }
    return NULL;
}

static void cal_cache_store(
    wui_tk_vk_swapchain *sc, VkTimeDomainKHR domain, uint64_t domain_id, uint32_t stage,
    int64_t offset_ns, uint64_t deviation_ns, uint64_t now_ns) {
    wui_tk_vk_cal_cache_entry *slot = cal_cache_find(sc, domain, domain_id, stage);
    if (!slot) {
        for (uint32_t i = 0u; i < WUI_TK_VK_CAL_CACHE_MAX; i++) {
            if (!sc->cal_cache[i].valid) {
                slot = &sc->cal_cache[i];
                break;
            }
        }
    }
    if (!slot) {
        slot = &sc->cal_cache[0];
        for (uint32_t i = 1u; i < WUI_TK_VK_CAL_CACHE_MAX; i++) {
            if (sc->cal_cache[i].timestamp_ns < slot->timestamp_ns) {
                slot = &sc->cal_cache[i];
            }
        }
    }
    *slot = (wui_tk_vk_cal_cache_entry){
        .offset_ns = offset_ns,
        .deviation_ns = deviation_ns,
        .domain_id = domain_id,
        .timestamp_ns = now_ns,
        .domain = domain,
        .stage = stage,
        .valid = true,
    };
}

static uint64_t effective_fallback_refresh_ns(const wui_tk_gpu_target *target, uint64_t refresh_ns) {
    if (target->timing.test_slice_ns > 0u) {
        uint64_t half = target->timing.test_slice_ns / 2u;
        return clamp_u64(half > 0u ? half : 1u, 1u, VK_TIMING_HUNG_MAX_NS);
    }
    uint64_t r = refresh_ns ? refresh_ns : WUI_TK_VK_TIMING_DEFAULT_REFRESH_NS;
    return clamp_u64(r, UINT64_C(1000000), VK_TIMING_HUNG_MAX_NS);
}

static int64_t diff_u64_to_i64(uint64_t a, uint64_t b) {
    if (a >= b) {
        uint64_t d = a - b;
        return d > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)d;
    }
    uint64_t d = b - a;
    if (d > (uint64_t)INT64_MAX) {
        return INT64_MIN;
    }
    return -(int64_t)d;
}

static uint64_t apply_offset_ns(uint64_t t, int64_t offset) {
    if (offset >= 0) {
        uint64_t add = (uint64_t)offset;
        return (t > UINT64_MAX - add) ? UINT64_MAX : t + add;
    }
    uint64_t sub = (uint64_t)(-(offset + 1)) + 1u;
    return t > sub ? t - sub : 0u;
}

static bool unapply_offset_ns(uint64_t host_ns, int64_t offset, uint64_t *out_domain_ns) {
    if (offset >= 0) {
        uint64_t sub = (uint64_t)offset;
        if (host_ns <= sub) {
            return false;
        }
        *out_domain_ns = host_ns - sub;
        return true;
    }
    uint64_t add = (uint64_t)(-(offset + 1)) + 1u;
    if (host_ns > UINT64_MAX - add) {
        return false;
    }
    *out_domain_ns = host_ns + add;
    return true;
}

static bool domain_is_nanoseconds(VkTimeDomainKHR domain) {
    return domain == VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR ||
           domain == VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_KHR ||
           domain == VK_TIME_DOMAIN_SWAPCHAIN_LOCAL_EXT ||
           domain == VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT;
}

bool wui_tk_vk_timing_encode_target(const wui_tk_gpu_target *target,
                                    const wui_tk_gpu_present_request *req,
                                    uint64_t *out_target_time,
                                    VkPresentTimingInfoFlagsEXT *out_flags) {
    *out_target_time = 0u;
    *out_flags = 0u;
    if (!target || !req || req->target_ns == 0u) {
        return false;
    }
    const wui_tk_vk_swapchain *sc = &target->sc;
    if (!sc->uses_timing || !sc->has_target_domain) {
        return false;
    }
    if (atomic_load_explicit(&target->timing.time_domains_dirty, memory_order_acquire)) {
        return false;
    }

    VkPresentTimingInfoFlagsEXT flags = 0u;
    if ((req->flags & WUI_TK_GPU_PRESENT_NEAREST) != 0u) {
        flags |= VK_PRESENT_TIMING_INFO_PRESENT_AT_NEAREST_REFRESH_CYCLE_BIT_EXT;
    }

    if (sc->timing_abs) {
        uint64_t domain_time = 0u;
        if (sc->target_domain == WUI_TK_VK_HOST_TIME_DOMAIN) {
            if (WUI_TK_VK_HOST_TIME_DOMAIN == VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR) {
                domain_time = wui_tk_vk_ns_to_qpc(req->target_ns, host_qpc_freq(target));
            } else {
                domain_time = req->target_ns;
            }
        } else {
            if (!domain_is_nanoseconds(sc->target_domain)) {
                return false;
            }
            wui_tk_vk_cal_snapshot cal;
            if (!wui_tk_vk_cal_read(&target->timing.cal_seqlock, &cal) ||
                cal.time_domains_counter != sc->time_domains_counter ||
                cal.domain != sc->target_domain ||
                cal.domain_id != sc->target_domain_id ||
                cal.stage != sc->target_domain_stage) {
                return false;
            }
            if (!unapply_offset_ns(req->target_ns, cal.offset_ns, &domain_time)) {
                return false;
            }
        }
        if (domain_time == 0u) {
            return false;
        }
        *out_target_time = domain_time;
        *out_flags = flags;
        return true;
    }

    if (sc->timing_rel) {
        if (sc->prev_target_ns == 0u || req->target_ns <= sc->prev_target_ns) {
            return false;
        }
        uint64_t delta_ns = req->target_ns - sc->prev_target_ns;
        uint64_t rel_time = 0u;
        if (sc->target_domain == VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR) {
            rel_time = wui_tk_vk_ns_to_qpc(delta_ns, host_qpc_freq(target));
        } else if (domain_is_nanoseconds(sc->target_domain)) {
            rel_time = delta_ns;
        }
        if (rel_time == 0u) {
            return false;
        }
        *out_target_time = rel_time;
        *out_flags = flags | VK_PRESENT_TIMING_INFO_PRESENT_AT_RELATIVE_TIME_BIT_EXT;
        return true;
    }

    return false;
}

#if defined(__SANITIZE_THREAD__)
#define WUI_TK_CAL_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define WUI_TK_CAL_TSAN 1
#endif
#endif

void wui_tk_vk_cal_publish(wui_tk_vk_cal_seqlock *sl, const wui_tk_vk_cal_snapshot *snap) {
    uint64_t s = atomic_load_explicit(&sl->seq, memory_order_relaxed);
#ifdef WUI_TK_CAL_TSAN
    /* ThreadSanitizer rejects standalone atomic_thread_fence(); use per-field ordering instead. */
    atomic_store_explicit(&sl->seq, s + 1u, memory_order_release);
    const memory_order payload_order = memory_order_release;
#else
    atomic_store_explicit(&sl->seq, s + 1u, memory_order_relaxed);
    /* Release fence orders the odd sequence counter before payload updates. */
    atomic_thread_fence(memory_order_release);
    const memory_order payload_order = memory_order_relaxed;
#endif
    atomic_store_explicit(&sl->offset_ns, snap->offset_ns, payload_order);
    atomic_store_explicit(&sl->max_deviation_ns, snap->max_deviation_ns, payload_order);
    atomic_store_explicit(&sl->domain, (uint32_t)snap->domain, payload_order);
    atomic_store_explicit(&sl->domain_id, snap->domain_id, payload_order);
    atomic_store_explicit(&sl->stage, snap->stage, payload_order);
    atomic_store_explicit(&sl->time_domains_counter, snap->time_domains_counter, payload_order);
    atomic_store_explicit(&sl->valid, snap->valid, payload_order);
    atomic_store_explicit(&sl->seq, s + 2u, memory_order_release);
}

bool wui_tk_vk_cal_read(const wui_tk_vk_cal_seqlock *sl, wui_tk_vk_cal_snapshot *out) {
    if (!sl || !out) {
        return false;
    }
#ifdef WUI_TK_CAL_TSAN
    const memory_order payload_order = memory_order_acquire;
#else
    const memory_order payload_order = memory_order_relaxed;
#endif
    for (unsigned attempt = 0u; attempt < 4096u; attempt++) {
        uint64_t s1 = atomic_load_explicit(&sl->seq, memory_order_acquire);
        if ((s1 & 1u) != 0u) {
            if (attempt >= 16u) {
                vk_thread_yield();
            }
            continue;
        }
        wui_tk_vk_cal_snapshot snap = {
            .offset_ns = atomic_load_explicit(&sl->offset_ns, payload_order),
            .max_deviation_ns = atomic_load_explicit(&sl->max_deviation_ns, payload_order),
            .domain = (VkTimeDomainKHR)atomic_load_explicit(&sl->domain, payload_order),
            .domain_id = atomic_load_explicit(&sl->domain_id, payload_order),
            .stage = atomic_load_explicit(&sl->stage, payload_order),
            .time_domains_counter = atomic_load_explicit(&sl->time_domains_counter, payload_order),
            .valid = atomic_load_explicit(&sl->valid, payload_order),
        };
#ifdef WUI_TK_CAL_TSAN
        uint64_t s2 = atomic_load_explicit(&sl->seq, memory_order_acquire);
#else
        /* Acquire fence orders payload reads before the closing sequence check. */
        atomic_thread_fence(memory_order_acquire);
        uint64_t s2 = atomic_load_explicit(&sl->seq, memory_order_relaxed);
#endif
        if (s1 == s2) {
            *out = snap;
            return snap.valid;
        }
        if (attempt >= 16u) {
            vk_thread_yield();
        }
    }
    memset(out, 0, sizeof(*out));
    return false;
}

/* ---- Calibration per result batch ---- */

typedef struct vk_batch_cal_entry {
    VkSwapchainKHR swapchain;
    VkTimeDomainKHR domain;
    uint64_t domain_id;
    uint32_t stage;
    int64_t offset_ns;
    uint64_t max_deviation_ns;
    bool ok;
} vk_batch_cal_entry;

static bool calibrate_swapchain_domain(
    wui_tk_gpu_target *target, wui_tk_vk_swapchain *sc,
    VkTimeDomainKHR domain, uint64_t domain_id, uint32_t effective_stage, uint64_t now_ns,
    int64_t *out_offset_ns, uint64_t *out_max_dev_ns) {
    wui_tk_gpu_context *ctx = target->ctx;
    if (!ctx || !ctx->vk.GetCalibratedTimestampsKHR) {
        return false;
    }

    bool domains_dirty = (sc == &target->sc) &&
                         atomic_load_explicit(&target->timing.time_domains_dirty,
                                              memory_order_acquire);
    /* Reuse a cached offset within its TTL to avoid per-frame DRM calibration ioctls; domain
     * changes invalidate the cache before this check. */
    if (!domains_dirty) {
        wui_tk_vk_cal_cache_entry *hit = cal_cache_find(sc, domain, domain_id, effective_stage);
        if (hit && hit->timestamp_ns != 0u && now_ns >= hit->timestamp_ns &&
            (now_ns - hit->timestamp_ns) < effective_cal_ttl_ns(target)) {
            *out_offset_ns = hit->offset_ns;
            *out_max_dev_ns = hit->deviation_ns;
            return true;
        }
    }

    VkSwapchainCalibratedTimestampInfoEXT sc_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CALIBRATED_TIMESTAMP_INFO_EXT,
        .pNext = NULL,
        .swapchain = sc->swapchain,
        .presentStage = effective_stage,
        .timeDomainId = domain_id,
    };
    bool chain_swapchain = (domain == VK_TIME_DOMAIN_SWAPCHAIN_LOCAL_EXT ||
                            domain == VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT);
    VkCalibratedTimestampInfoKHR infos[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR,
            .pNext = chain_swapchain ? &sc_info : NULL,
            .timeDomain = domain,
        },
        {
            .sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR,
            .pNext = NULL,
            .timeDomain = WUI_TK_VK_HOST_TIME_DOMAIN,
        },
    };

    bool have_best = false;
    int64_t best_offset = 0;
    uint64_t best_dev = UINT64_MAX;
    uint64_t qpc_freq = (WUI_TK_VK_HOST_TIME_DOMAIN == VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR)
        ? host_qpc_freq(target) : 0u;

    for (unsigned sample = 0u; sample < VK_TIMING_CAL_MAX_SAMPLES; sample++) {
        uint64_t ts[2] = { 0u, 0u };
        uint64_t dev = 0u;
        VkResult vr = ctx->vk.GetCalibratedTimestampsKHR(ctx->device, 2u, infos, ts, &dev);
        if (vr != VK_SUCCESS) {
            if (vr == VK_ERROR_DEVICE_LOST) {
                atomic_store_explicit(&ctx->device_lost, true, memory_order_release);
            }
            break;
        }
        uint64_t host_ns = ts[1];
        if (WUI_TK_VK_HOST_TIME_DOMAIN == VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR) {
            host_ns = wui_tk_vk_qpc_to_ns(ts[1], qpc_freq);
            if (host_ns == 0u && ts[1] != 0u) {
                break;
            }
        }
        int64_t offset = diff_u64_to_i64(host_ns, ts[0]);
        if (!have_best || dev < best_dev) {
            have_best = true;
            best_offset = offset;
            best_dev = dev;
        }
        if (best_dev <= VK_TIMING_CAL_RETRY_NS) {
            break;
        }
    }

    if (!have_best) {
        if (!domains_dirty) {
            wui_tk_vk_cal_cache_entry *prev =
                cal_cache_find(sc, domain, domain_id, effective_stage);
            if (prev) {
                *out_offset_ns = prev->offset_ns;
                *out_max_dev_ns = prev->deviation_ns;
                return true;
            }
        }
        return false;
    }

    if (!domains_dirty) {
        cal_cache_store(sc, domain, domain_id, effective_stage, best_offset, best_dev, now_ns);
        if (sc == &target->sc &&
            (effective_stage == sc->display_stage ||
             domain != VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT)) {
            wui_tk_vk_cal_snapshot snap = {
                .offset_ns = best_offset,
                .max_deviation_ns = best_dev,
                .domain = domain,
                .domain_id = domain_id,
                .stage = effective_stage,
                .time_domains_counter = sc->time_domains_counter,
                .valid = true,
            };
            wui_tk_vk_cal_publish(&target->timing.cal_seqlock, &snap);
        }
    }

    *out_offset_ns = best_offset;
    *out_max_dev_ns = best_dev;
    return true;
}

static bool convert_stage_time(
    wui_tk_gpu_target *target, wui_tk_vk_swapchain *sc,
    vk_batch_cal_entry *batch_cal, uint32_t *batch_cal_count,
    uint64_t raw_time, VkTimeDomainKHR domain, uint64_t domain_id, uint32_t stage,
    uint64_t now_ns, uint64_t *out_ns, bool *out_estimated) {
    *out_ns = 0u;
    *out_estimated = false;
    if (raw_time == 0u) {
        return false;
    }
    if (domain == VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR &&
        WUI_TK_VK_HOST_TIME_DOMAIN == VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR) {
        *out_ns = raw_time;
        return true;
    }
    if (domain == VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR) {
        uint64_t freq = host_qpc_freq(target);
        if (freq == 0u) {
            return false;
        }
        *out_ns = wui_tk_vk_qpc_to_ns(raw_time, freq);
        return *out_ns != 0u;
    }
    if (domain != VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_KHR &&
        domain != VK_TIME_DOMAIN_SWAPCHAIN_LOCAL_EXT &&
        domain != VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT) {
        return false;
    }

    uint32_t effective_stage = (domain == VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT) ? stage : 0u;
    for (uint32_t i = 0u; i < *batch_cal_count; i++) {
        if (batch_cal[i].swapchain == sc->swapchain &&
            batch_cal[i].domain == domain &&
            batch_cal[i].domain_id == domain_id &&
            batch_cal[i].stage == effective_stage) {
            if (!batch_cal[i].ok) {
                return false;
            }
            *out_ns = apply_offset_ns(raw_time, batch_cal[i].offset_ns);
            *out_estimated = batch_cal[i].max_deviation_ns > VK_TIMING_CAL_ESTIMATED_NS;
            return *out_ns != 0u;
        }
    }

    int64_t offset = 0;
    uint64_t max_dev = 0u;
    bool ok = calibrate_swapchain_domain(
        target, sc, domain, domain_id, effective_stage, now_ns, &offset, &max_dev);
    if (*batch_cal_count < VK_TIMING_BATCH_CAL_MAX) {
        batch_cal[(*batch_cal_count)++] = (vk_batch_cal_entry){
            .swapchain = sc->swapchain,
            .domain = domain,
            .domain_id = domain_id,
            .stage = effective_stage,
            .offset_ns = offset,
            .max_deviation_ns = max_dev,
            .ok = ok,
        };
    }
    if (!ok) {
        return false;
    }
    *out_ns = apply_offset_ns(raw_time, offset);
    *out_estimated = max_dev > VK_TIMING_CAL_ESTIMATED_NS;
    return *out_ns != 0u;
}

/* ---- Ring and report helpers (called under collect_lock) ---- */

static uint32_t clamp_refresh_u32(uint64_t ns) {
    return ns > UINT32_MAX ? UINT32_MAX : (uint32_t)ns;
}

static uint32_t swapchain_refresh_for_entry(const wui_tk_vk_swapchain *sc,
                                            const wui_tk_vk_tracked_present *e,
                                            uint32_t *out_rate_flags) {
    if (out_rate_flags) {
        *out_rate_flags = 0u;
    }
    if (sc && sc->has_timing_props) {
        if (out_rate_flags) {
            if (sc->refresh_interval_ns == UINT64_MAX) {
                *out_rate_flags = WUI_TK_HOST_PRESENT_VARIABLE_RATE;
            } else if (sc->refresh_duration_ns > 0u &&
                       sc->refresh_interval_ns == sc->refresh_duration_ns) {
                *out_rate_flags = WUI_TK_HOST_PRESENT_FIXED_RATE;
            }
        }
        if (sc->refresh_duration_ns > 0u) {
            return clamp_refresh_u32(sc->refresh_duration_ns);
        }
    }
    return clamp_refresh_u32(e ? e->refresh_hint_ns : 0u);
}

static wui_tk_vk_swapchain *find_swapchain_for_chain_locked(wui_tk_gpu_target *target,
                                                            uint64_t chain_gen) {
    if (target->sc.swapchain && target->sc.generation == chain_gen) {
        return &target->sc;
    }
    for (uint32_t i = 0u; i < target->retire_count && i < WUI_TK_VK_RETIRE_MAX; i++) {
        if (target->retired[i].swapchain && target->retired[i].generation == chain_gen) {
            return &target->retired[i];
        }
    }
    return NULL;
}

static void release_ring_slot_locked(wui_tk_vk_tracked_present *e) {
    e->present_id = 0u;
    e->chain = 0u;
    e->timed = false;
    e->report_complete = false;
    e->early_resolved = false;
    e->hook = (wui_tk_gpu_present_hook){0};
    atomic_store_explicit(&e->state, WUI_TK_VK_TRACK_FREE, memory_order_release);
}

static void deliver_report_locked(const wui_tk_vk_tracked_present *e,
                                  const wui_tk_host_presentation *info) {
    if (!e->hook.report) {
        return;
    }
    wui_tk_gpu_present_report r = {
        .info = *info,
        .cookie = e->cookie,
        .frame_start_ns = e->frame_start_ns,
        .target_ns = e->target_ns,
        .acquire_wait_ns = e->acquire_wait_ns,
        .submit_ns = e->submit_ns,
        .queue_done_ns = e->queue_done_ns,
    };
    e->hook.report(e->hook.userdata, &r);
}

static void resolve_entry_discarded_locked(wui_tk_gpu_target *target,
                                           wui_tk_vk_tracked_present *e,
                                           uint64_t now_ns, bool untracked) {
    uint32_t expected = WUI_TK_VK_TRACK_PENDING;
    if (!atomic_compare_exchange_strong_explicit(
            &e->state, &expected, WUI_TK_VK_TRACK_DONE,
            memory_order_acq_rel, memory_order_acquire)) {
        return;
    }
    const wui_tk_vk_swapchain *sc = find_swapchain_for_chain_locked(target, e->chain);
    wui_tk_host_presentation info = {
        .token = e->token,
        .presented_ns = 0u,
        .received_ns = now_ns,
        .refresh_ns = swapchain_refresh_for_entry(sc, e, NULL),
        .flags = untracked ? WUI_TK_HOST_PRESENT_UNTRACKED : 0u,
        .discarded = true,
    };
    deliver_report_locked(e, &info);
    if (!e->timed || e->report_complete) {
        release_ring_slot_locked(e);
    }
}

static uint64_t earliest_hung_deadline_locked(const wui_tk_gpu_target *target);

static void sync_waiter_pending_locked(wui_tk_gpu_target *target, bool broadcast,
                                       bool broadcast_on_retired_edge) {
    wui_tk_vk_timing_state *ts = &target->timing;
    uint64_t active_gen = target->sc.swapchain ? target->sc.generation : 0u;
    bool active_has_pending = false;
    uint64_t active_tail_id = 0u;
    uint64_t active_tail_submit_ns = 0u;
    bool retired_has_pending = false;
    bool dev_lost = target->ctx &&
                    atomic_load_explicit(&target->ctx->device_lost, memory_order_acquire);

    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        wui_tk_vk_tracked_present *e = &ts->ring[i];
        if (atomic_load_explicit(&e->state, memory_order_acquire) != WUI_TK_VK_TRACK_PENDING) {
            continue;
        }
        if (active_gen != 0u && e->chain == active_gen) {
            active_has_pending = true;
            if (e->present_id >= active_tail_id) {
                active_tail_id = e->present_id;
                active_tail_submit_ns = e->submit_ns;
            }
        } else {
            for (uint32_t r = 0u; r < target->retire_count && r < WUI_TK_VK_RETIRE_MAX; r++) {
                if (target->retired[r].swapchain && target->retired[r].generation == e->chain) {
                    retired_has_pending = true;
                    break;
                }
            }
        }
    }

    uint64_t earliest_hung = (active_has_pending || retired_has_pending)
        ? earliest_hung_deadline_locked(target) : UINT64_MAX;
    uint64_t refresh_ns = target->sc.has_timing_props && target->sc.refresh_duration_ns > 0u
        ? target->sc.refresh_duration_ns : 0u;
    if (refresh_ns == 0u && active_has_pending) {
        for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
            wui_tk_vk_tracked_present *e = &ts->ring[i];
            if (atomic_load_explicit(&e->state, memory_order_acquire) == WUI_TK_VK_TRACK_PENDING &&
                e->present_id == active_tail_id && e->chain == active_gen) {
                refresh_ns = e->refresh_hint_ns;
                break;
            }
        }
    }

    vk_mutex_lock(&ts->waiter_mutex);
    bool prev_retired = ts->retired_has_pending;
    if (dev_lost) {
        ts->waiter_device_lost = true;
    }
    if (active_gen != 0u && ts->active_chain == active_gen) {
        ts->active_has_pending = active_has_pending;
        if (active_has_pending) {
            ts->active_tail_id = active_tail_id;
            ts->active_tail_submit_ns = active_tail_submit_ns;
        }
        if (refresh_ns > 0u) {
            ts->active_refresh_ns = refresh_ns;
        }
    } else if (active_gen == 0u) {
        ts->active_has_pending = false;
    }
    ts->retired_has_pending = retired_has_pending;
    ts->earliest_hung_ns = earliest_hung;
    if (broadcast || (broadcast_on_retired_edge && !prev_retired && retired_has_pending)) {
        vk_cond_broadcast(&ts->waiter_cond);
    }
    vk_mutex_unlock(&ts->waiter_mutex);
}

static void expire_hung_locked(wui_tk_gpu_target *target, uint64_t now_ns) {
    wui_tk_vk_timing_state *ts = &target->timing;
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        wui_tk_vk_tracked_present *e = &ts->ring[i];
        if (atomic_load_explicit(&e->state, memory_order_acquire) != WUI_TK_VK_TRACK_PENDING) {
            continue;
        }
        const wui_tk_vk_swapchain *sc = find_swapchain_for_chain_locked(target, e->chain);
        uint64_t ref = (sc && sc->has_timing_props && sc->refresh_duration_ns > 0u)
            ? sc->refresh_duration_ns : e->refresh_hint_ns;
        uint64_t bound = effective_hung_bound_ns(target, ref);
        if (now_ns >= e->submit_ns && (now_ns - e->submit_ns) >= bound) {
            /* Hung presents keep their timing slot until reportComplete or swapchain retirement. */
            resolve_entry_discarded_locked(target, e, now_ns, true);
        }
    }
}

void wui_tk_vk_timing_collect_chain_locked(wui_tk_gpu_target *target, wui_tk_vk_swapchain *sc,
                                           bool is_retired, uint64_t now_ns) {
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_timing_state *ts = &target->timing;
    if (!ctx || !sc || !sc->swapchain || !sc->uses_timing || sc->timing_retired_failed ||
        !ctx->vk.GetPastPresentationTimingEXT) {
        return;
    }

    bool need_query = false;
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        wui_tk_vk_tracked_present *e = &ts->ring[i];
        uint32_t st = atomic_load_explicit(&e->state, memory_order_acquire);
        if (st == WUI_TK_VK_TRACK_FREE || e->chain != sc->generation) {
            continue;
        }
        if (st == WUI_TK_VK_TRACK_PENDING || st == WUI_TK_VK_TRACK_SUBMITTING) {
            need_query = true;
            break;
        }
        if (!is_retired && st == WUI_TK_VK_TRACK_DONE && e->timed && !e->report_complete) {
            need_query = true;
            break;
        }
    }
    if (!need_query) {
        return;
    }

    vk_batch_cal_entry batch_cal[VK_TIMING_BATCH_CAL_MAX];
    uint32_t batch_cal_count = 0u;

    for (unsigned pass = 0u; pass < VK_TIMING_COLLECT_PASS_MAX; pass++) {
        for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
            ts->past_timings[i] = (VkPastPresentationTimingEXT){
                .sType = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_EXT,
                .pNext = NULL,
                .presentStageCount = WUI_TK_VK_TIMING_STAGES_MAX,
                .pPresentStages = &ts->past_stages[i * WUI_TK_VK_TIMING_STAGES_MAX],
            };
        }
        VkPastPresentationTimingInfoEXT info = {
            .sType = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_INFO_EXT,
            .pNext = NULL,
            .flags = VK_PAST_PRESENTATION_TIMING_ALLOW_PARTIAL_RESULTS_BIT_EXT |
                     VK_PAST_PRESENTATION_TIMING_ALLOW_OUT_OF_ORDER_RESULTS_BIT_EXT,
            .swapchain = sc->swapchain,
        };
        VkPastPresentationTimingPropertiesEXT props = {
            .sType = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_PROPERTIES_EXT,
            .pNext = NULL,
            .presentationTimingCount = WUI_TK_VK_TIMING_RING_CAP,
            .pPresentationTimings = ts->past_timings,
        };

        VkResult vr = ctx->vk.GetPastPresentationTimingEXT(ctx->device, &info, &props);
        if (vr == VK_ERROR_DEVICE_LOST) {
            atomic_store_explicit(&ctx->device_lost, true, memory_order_release);
            sc->timing_retired_failed = true;
            for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
                resolve_entry_discarded_locked(target, &ts->ring[i], now_ns, true);
            }
            return;
        }
        if (vr == VK_ERROR_OUT_OF_DATE_KHR || vr == VK_ERROR_SURFACE_LOST_KHR) {
            sc->timing_retired_failed = true;
            wui_tk_vk_timing_flush_chain_locked(target, sc->generation, true);
            return;
        }
        if (vr != VK_SUCCESS && vr != VK_INCOMPLETE) {
            return;
        }

        if (!is_retired && props.timingPropertiesCounter != sc->timing_props_counter) {
            atomic_store_explicit(&ts->timing_props_dirty, true, memory_order_release);
        }
        if (props.timeDomainsCounter != sc->time_domains_counter) {
            cal_cache_invalidate(sc);
            batch_cal_count = 0u;
            if (is_retired) {
                sc->time_domains_counter = props.timeDomainsCounter;
            } else {
                atomic_store_explicit(&ts->time_domains_dirty, true, memory_order_release);
                wui_tk_vk_cal_snapshot inv = {
                    .time_domains_counter = props.timeDomainsCounter,
                    .valid = false,
                };
                wui_tk_vk_cal_publish(&ts->cal_seqlock, &inv);
            }
        }

        uint32_t count = props.presentationTimingCount;
        if (count > WUI_TK_VK_TIMING_RING_CAP) {
            count = WUI_TK_VK_TIMING_RING_CAP;
        }
        for (uint32_t i = 0u; i < count; i++) {
            const VkPastPresentationTimingEXT *res = &ts->past_timings[i];
            wui_tk_vk_tracked_present *e = NULL;
            for (uint32_t k = 0u; k < WUI_TK_VK_TIMING_RING_CAP; k++) {
                uint32_t st = atomic_load_explicit(&ts->ring[k].state, memory_order_acquire);
                if (st != WUI_TK_VK_TRACK_FREE && ts->ring[k].present_id == res->presentId &&
                    ts->ring[k].chain == sc->generation) {
                    e = &ts->ring[k];
                    break;
                }
            }
            if (!e) {
                continue;
            }

            uint64_t display_raw = 0u;
            uint64_t queue_raw = 0u;
            uint32_t st_count = res->presentStageCount;
            if (st_count > WUI_TK_VK_TIMING_STAGES_MAX) {
                st_count = WUI_TK_VK_TIMING_STAGES_MAX;
            }
            for (uint32_t s = 0u; s < st_count; s++) {
                const VkPresentStageTimeEXT *ps = &res->pPresentStages[s];
                if ((ps->stage & sc->display_stage) != 0u) {
                    display_raw = ps->time;
                }
                if ((ps->stage & VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT) != 0u) {
                    queue_raw = ps->time;
                }
            }

            if (queue_raw != 0u && e->queue_done_ns == 0u) {
                uint64_t q_ns = 0u;
                bool q_est = false;
                if (convert_stage_time(target, sc, batch_cal, &batch_cal_count,
                                       queue_raw, res->timeDomain, res->timeDomainId,
                                       VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT,
                                       now_ns, &q_ns, &q_est)) {
                    e->queue_done_ns = q_ns;
                }
            }

            bool complete = (res->reportComplete == VK_TRUE);
            if (complete && e->timed && !e->report_complete) {
                e->report_complete = true;
                if (sc->outstanding_timed > 0u) {
                    sc->outstanding_timed--;
                    if (sc == &target->sc) {
                        sync_active_outstanding_locked(target);
                    }
                }
            }

            uint32_t cur_state = atomic_load_explicit(&e->state, memory_order_acquire);
            if (cur_state == WUI_TK_VK_TRACK_DONE) {
                if (!e->timed || e->report_complete) {
                    release_ring_slot_locked(e);
                }
                continue;
            }

            if (display_raw == 0u && !complete) {
                continue;
            }

            uint32_t rate_flags = 0u;
            uint32_t refresh_ns = swapchain_refresh_for_entry(sc, e, &rate_flags);
            wui_tk_host_presentation out_info = {
                .token = e->token,
                .presented_ns = 0u,
                .received_ns = now_ns,
                .refresh_ns = refresh_ns,
                .flags = 0u,
                .discarded = true,
            };

            if (display_raw != 0u) {
                uint64_t conv_ns = 0u;
                bool cal_est = false;
                if (convert_stage_time(target, sc, batch_cal, &batch_cal_count,
                                       display_raw, res->timeDomain, res->timeDomainId,
                                       sc->display_stage, now_ns, &conv_ns, &cal_est) &&
                    conv_ns != 0u) {
                    bool estimated = sc->timing_estimated || cal_est;
                    uint32_t flags = rate_flags;
                    if (estimated) {
                        flags |= WUI_TK_HOST_PRESENT_ESTIMATED;
                    } else if (wui_tk_vk_mode_is_vsync(e->mode)) {
                        flags |= WUI_TK_HOST_PRESENT_VSYNC;
                    }
                    out_info.presented_ns = conv_ns;
                    out_info.flags = flags;
                    out_info.discarded = false;
                } else {
                    out_info.flags = WUI_TK_HOST_PRESENT_UNTRACKED;
                }
            }

            if (cur_state == WUI_TK_VK_TRACK_SUBMITTING) {
                if (!e->early_resolved) {
                    e->early_info = out_info;
                    e->early_resolved = true;
                }
                continue;
            }

            uint32_t expected = WUI_TK_VK_TRACK_PENDING;
            if (atomic_compare_exchange_strong_explicit(
                    &e->state, &expected, WUI_TK_VK_TRACK_DONE,
                    memory_order_acq_rel, memory_order_acquire)) {
                deliver_report_locked(e, &out_info);
            }
            if (!e->timed || e->report_complete) {
                release_ring_slot_locked(e);
            }
        }

        if (vr != VK_INCOMPLETE) {
            break;
        }
    }
}

void wui_tk_vk_timing_collect_locked(wui_tk_gpu_target *target, uint64_t now_ns) {
    if (!target || !target->ctx) {
        return;
    }
    if (target->sc.swapchain) {
        wui_tk_vk_timing_collect_chain_locked(target, &target->sc, false, now_ns);
    }
    for (uint32_t i = 0u; i < target->retire_count && i < WUI_TK_VK_RETIRE_MAX; i++) {
        if (target->retired[i].swapchain) {
            wui_tk_vk_timing_collect_chain_locked(target, &target->retired[i], true, now_ns);
        }
    }
    expire_hung_locked(target, now_ns);
}

/* ---- UI-thread swapchain timing queries ---- */

static bool query_time_domains_ui(wui_tk_gpu_target *target, wui_tk_vk_swapchain *sc) {
    wui_tk_gpu_context *ctx = target->ctx;
    if (!ctx->vk.GetSwapchainTimeDomainPropertiesEXT || !sc->swapchain) {
        return false;
    }
    VkSwapchainTimeDomainPropertiesEXT td = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_TIME_DOMAIN_PROPERTIES_EXT,
        .pNext = NULL,
    };
    uint64_t counter = 0u;
    VkResult vr = ctx->vk.GetSwapchainTimeDomainPropertiesEXT(
        ctx->device, sc->swapchain, &td, &counter);
    if ((vr != VK_SUCCESS && vr != VK_INCOMPLETE) || td.timeDomainCount == 0u) {
        sc->has_target_domain = false;
        return false;
    }

    VkTimeDomainKHR stack_domains[16];
    uint64_t stack_ids[16];
    VkTimeDomainKHR *domains = stack_domains;
    uint64_t *ids = stack_ids;
    uint32_t cap = td.timeDomainCount;
    if (cap > 16u) {
        domains = (VkTimeDomainKHR *)calloc(cap, sizeof(*domains));
        ids = (uint64_t *)calloc(cap, sizeof(*ids));
        if (!domains || !ids) {
            free(domains);
            free(ids);
            sc->has_target_domain = false;
            return false;
        }
    }

    td.timeDomainCount = cap;
    td.pTimeDomains = domains;
    td.pTimeDomainIds = ids;
    vr = ctx->vk.GetSwapchainTimeDomainPropertiesEXT(ctx->device, sc->swapchain, &td, &counter);
    bool found = false;
    if ((vr == VK_SUCCESS || vr == VK_INCOMPLETE) && td.timeDomainCount > 0u) {
        uint32_t count = td.timeDomainCount < cap ? td.timeDomainCount : cap;
        int best_rank = -1;
        uint32_t best_idx = 0u;
        for (uint32_t i = 0u; i < count; i++) {
            int rank = 0;
            if (domains[i] == WUI_TK_VK_HOST_TIME_DOMAIN) {
                rank = 5;
            } else if (domains[i] == VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT) {
                rank = 4;
            } else if (domains[i] == VK_TIME_DOMAIN_SWAPCHAIN_LOCAL_EXT) {
                rank = 3;
            } else if (domains[i] == VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_KHR) {
                rank = 2;
            } else {
                rank = 1;
            }
            if (rank > best_rank) {
                best_rank = rank;
                best_idx = i;
            }
        }
        sc->has_target_domain = true;
        sc->target_domain = domains[best_idx];
        sc->target_domain_id = ids[best_idx];
        sc->target_domain_stage = (domains[best_idx] == VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT)
            ? sc->display_stage : 0u;
        sc->time_domains_counter = counter;
        found = true;
    } else {
        sc->has_target_domain = false;
    }

    if (domains != stack_domains) {
        free(domains);
        free(ids);
    }
    return found;
}

static void query_timing_props_ui(wui_tk_gpu_target *target, wui_tk_vk_swapchain *sc) {
    wui_tk_gpu_context *ctx = target->ctx;
    if (!ctx->vk.GetSwapchainTimingPropertiesEXT || !sc->swapchain) {
        return;
    }
    VkSwapchainTimingPropertiesEXT tp = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_TIMING_PROPERTIES_EXT,
        .pNext = NULL,
    };
    uint64_t counter = 0u;
    VkResult vr = ctx->vk.GetSwapchainTimingPropertiesEXT(
        ctx->device, sc->swapchain, &tp, &counter);
    if (vr == VK_SUCCESS) {
        sc->refresh_duration_ns = tp.refreshDuration;
        sc->refresh_interval_ns = tp.refreshInterval;
        sc->timing_props_counter = counter;
        sc->has_timing_props = true;
    } else if (vr == VK_NOT_READY) {
        sc->refresh_duration_ns = 0u;
        sc->refresh_interval_ns = 0u;
        sc->has_timing_props = false;
    } else if (vr == VK_ERROR_DEVICE_LOST) {
        atomic_store_explicit(&ctx->device_lost, true, memory_order_release);
    }
}

void wui_tk_vk_timing_setup_swapchain(wui_tk_gpu_target *target, wui_tk_vk_swapchain *sc) {
    if (!target || !target->ctx || !sc || !sc->swapchain || !sc->uses_timing) {
        return;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    uint32_t qsize = sc->image_count * 2u;
    if (qsize > WUI_TK_VK_TIMING_QUEUE_MAX) {
        qsize = WUI_TK_VK_TIMING_QUEUE_MAX;
    }
    if (qsize == 0u || !ctx->vk.SetSwapchainPresentTimingQueueSizeEXT ||
        ctx->vk.SetSwapchainPresentTimingQueueSizeEXT(ctx->device, sc->swapchain, qsize) !=
            VK_SUCCESS) {
        sc->uses_timing = false;
        sc->timing_queue_size = 0u;
        return;
    }
    sc->timing_queue_size = qsize;
    if (!query_time_domains_ui(target, sc)) {
        /* VUID-VkPresentTimingInfoEXT-timeDomainId-12400 requires a valid domain ID. */
        sc->uses_timing = false;
        sc->timing_queue_size = 0u;
        return;
    }
    query_timing_props_ui(target, sc);
}

void wui_tk_vk_timing_refresh_ui_props(wui_tk_gpu_target *target) {
    if (!target || !target->ctx || !target->sc.swapchain || !target->sc.uses_timing) {
        return;
    }
    wui_tk_vk_timing_state *ts = &target->timing;
    bool need_props = atomic_load_explicit(&ts->timing_props_dirty, memory_order_acquire);
    bool need_domains = atomic_load_explicit(&ts->time_domains_dirty, memory_order_acquire);
    if (!need_props && !need_domains) {
        return;
    }
    /* Re-query on the UI thread under collect_lock so the collector reads consistent values. */
    vk_mutex_lock(&ts->collect_lock);
    if (target->sc.swapchain && target->sc.uses_timing) {
        if (need_props) {
            atomic_store_explicit(&ts->timing_props_dirty, false, memory_order_relaxed);
            query_timing_props_ui(target, &target->sc);
        }
        if (need_domains) {
            atomic_store_explicit(&ts->time_domains_dirty, false, memory_order_relaxed);
            (void)query_time_domains_ui(target, &target->sc);
            cal_cache_invalidate(&target->sc);
            wui_tk_vk_cal_snapshot inv = {
                .time_domains_counter = target->sc.time_domains_counter,
                .valid = false,
            };
            wui_tk_vk_cal_publish(&ts->cal_seqlock, &inv);
        }
    }
    vk_mutex_unlock(&ts->collect_lock);
}

void wui_tk_vk_timing_collect_inline(wui_tk_gpu_target *target) {
    if (!target || !target->timing.locks_initialized) {
        return;
    }
    if (atomic_load_explicit(&target->timing.active_outstanding_timed, memory_order_acquire) == 0u &&
        target->retire_count == 0u) {
        return;
    }
    if (!vk_mutex_trylock(&target->timing.collect_lock)) {
        return;
    }
    wui_tk_vk_timing_collect_locked(target, wui_tk_time_now_ns());
    sync_waiter_pending_locked(target, false, false);
    vk_mutex_unlock(&target->timing.collect_lock);
}

void wui_tk_vk_timing_frame_start(wui_tk_gpu_target *target) {
    if (!target || !target->timing.locks_initialized) {
        return;
    }
    wui_tk_vk_timing_refresh_ui_props(target);
    const wui_tk_vk_timing_state *ts = &target->timing;
    /* Skip synchronous inline collection on the UI thread while the dedicated wait2 waiter is
     * actively draining the swapchain, except when the timing queue is full or retired
     * swapchains still require grace collection. */
    bool waiter_active =
        ts->waiter_started &&
        ts->waiter_mode == WUI_TK_VK_WAITER_AUTO &&
        target->sc.swapchain != VK_NULL_HANDLE &&
        target->sc.uses_timing &&
        target->sc.uses_present_wait2 &&
        target->ctx != NULL &&
        target->ctx->vk.WaitForPresent2KHR != NULL &&
        !atomic_load_explicit(&target->ctx->device_lost, memory_order_acquire) &&
        !atomic_load_explicit(&ts->active_chain_aborted_atomic, memory_order_acquire);
    uint32_t outstanding =
        atomic_load_explicit(&ts->active_outstanding_timed, memory_order_acquire);
    if (waiter_active &&
        target->sc.timing_queue_size > 0u &&
        outstanding < target->sc.timing_queue_size &&
        target->retire_count == 0u) {
        return;
    }
    wui_tk_vk_timing_collect_inline(target);
}

/* ---- Waiter thread ---- */

static bool chain_has_pending_up_to_locked(const wui_tk_gpu_target *target, uint64_t chain_gen,
                                           uint64_t max_id) {
    const wui_tk_vk_timing_state *ts = &target->timing;
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        const wui_tk_vk_tracked_present *e = &ts->ring[i];
        if (atomic_load_explicit(&e->state, memory_order_acquire) == WUI_TK_VK_TRACK_PENDING &&
            e->chain == chain_gen && e->present_id <= max_id) {
            return true;
        }
    }
    return false;
}

static uint64_t earliest_hung_deadline_locked(const wui_tk_gpu_target *target) {
    const wui_tk_vk_timing_state *ts = &target->timing;
    uint64_t earliest = UINT64_MAX;
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        const wui_tk_vk_tracked_present *e = &ts->ring[i];
        if (atomic_load_explicit(&e->state, memory_order_acquire) != WUI_TK_VK_TRACK_PENDING) {
            continue;
        }
        const wui_tk_vk_swapchain *sc =
            (target->sc.swapchain && target->sc.generation == e->chain) ? &target->sc : NULL;
        if (!sc) {
            for (uint32_t r = 0u; r < target->retire_count && r < WUI_TK_VK_RETIRE_MAX; r++) {
                if (target->retired[r].swapchain && target->retired[r].generation == e->chain) {
                    sc = &target->retired[r];
                    break;
                }
            }
        }
        uint64_t ref = (sc && sc->has_timing_props && sc->refresh_duration_ns > 0u)
            ? sc->refresh_duration_ns : e->refresh_hint_ns;
        uint64_t bound = effective_hung_bound_ns(target, ref);
        uint64_t dl = (e->submit_ns > UINT64_MAX - bound) ? UINT64_MAX : e->submit_ns + bound;
        if (dl < earliest) {
            earliest = dl;
        }
    }
    return earliest;
}

static void resolve_chain_up_to_locked(wui_tk_gpu_target *target, uint64_t chain_gen,
                                       uint64_t max_id, uint64_t now_ns, bool untracked) {
    wui_tk_vk_timing_state *ts = &target->timing;
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        wui_tk_vk_tracked_present *e = &ts->ring[i];
        if (atomic_load_explicit(&e->state, memory_order_acquire) == WUI_TK_VK_TRACK_PENDING &&
            e->chain == chain_gen && e->present_id <= max_id) {
            resolve_entry_discarded_locked(target, e, now_ns, untracked);
        }
    }
}

static void waiter_body(wui_tk_gpu_target *target) {
#if defined(__linux__)
    (void)pthread_setname_np(pthread_self(), "wui_tk-present");
#endif
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_timing_state *ts = &target->timing;

    uint64_t waited_ok_chain = 0u;
    uint64_t waited_ok_id = 0u;
    uint64_t fb_chain = 0u;
    uint64_t fb_tail_id = 0u;
    uint32_t fb_step = 0u;

    for (;;) {
        vk_mutex_lock(&ts->waiter_mutex);
        for (;;) {
            if (ts->waiter_stop) {
                atomic_store_explicit(&ts->waiter_busy_chain, 0u, memory_order_release);
                vk_cond_broadcast(&ts->waiter_cond);
                vk_mutex_unlock(&ts->waiter_mutex);
                return;
            }
            bool have_active = !ts->waiter_device_lost && !ts->active_chain_aborted &&
                               ts->active_swapchain != VK_NULL_HANDLE &&
                               ts->active_chain != 0u && ts->active_has_pending;
            bool have_retired = !ts->waiter_device_lost && ts->retired_has_pending;
            if (have_active || have_retired) {
                break;
            }
            vk_cond_wait(&ts->waiter_cond, &ts->waiter_mutex);
        }

        bool have_active = !ts->waiter_device_lost && !ts->active_chain_aborted &&
                           ts->active_swapchain != VK_NULL_HANDLE &&
                           ts->active_chain != 0u && ts->active_has_pending;
        VkSwapchainKHR sc = ts->active_swapchain;
        uint64_t chain = ts->active_chain;
        uint64_t wait_id = ts->active_tail_id;
        uint64_t tail_submit_ns = ts->active_tail_submit_ns;
        uint64_t refresh_ns = ts->active_refresh_ns;
        bool use_wait2 = have_active && ts->active_use_wait2 &&
                         ctx->vk.WaitForPresent2KHR != NULL &&
                         !(waited_ok_chain == chain && waited_ok_id >= wait_id);

        if (use_wait2) {
            /* Publish busy_chain before releasing waiter_mutex so a concurrent detach cannot
             * observe busy_chain == 0 and destroy sc before vkWaitForPresent2KHR begins. */
            atomic_store_explicit(&ts->waiter_busy_chain, chain, memory_order_release);
            vk_mutex_unlock(&ts->waiter_mutex);

            uint64_t slice = effective_slice_ns(target, refresh_ns);
            VkPresentWait2InfoKHR winfo = {
                .sType = VK_STRUCTURE_TYPE_PRESENT_WAIT_2_INFO_KHR,
                .pNext = NULL,
                .presentId = wait_id,
                .timeout = slice,
            };
            VkResult vr = ctx->vk.WaitForPresent2KHR(ctx->device, sc, &winfo);
            uint64_t wake_ns = wui_tk_time_now_ns();

            if (vr == VK_SUCCESS || vr == VK_SUBOPTIMAL_KHR) {
                /* Pass wake_ns as now_ns so entries resolved immediately carry the exact
                 * vkWaitForPresent2KHR return time; entries whose timing arrives later (for
                 * example when Wayland wait2 wakes at repaint start before wp_presentation)
                 * receive the timestamp of the collection that actually obtains their result. */
                vk_mutex_lock(&ts->collect_lock);
                wui_tk_vk_timing_collect_locked(target, wake_ns);
                bool still_pending = chain_has_pending_up_to_locked(target, chain, wait_id);
                sync_waiter_pending_locked(target, false, false);
                vk_mutex_unlock(&ts->collect_lock);

                uint64_t followup_ns = effective_followup_ns(target);
                for (unsigned f = 0u; still_pending && f < VK_TIMING_MAX_FOLLOWUPS; f++) {
                    uint64_t dl = sat_add_u64(wui_tk_time_now_ns(), followup_ns);
                    vk_mutex_lock(&ts->waiter_mutex);
                    bool stop_now = ts->waiter_stop || ts->active_chain != chain;
                    if (!stop_now) {
                        (void)vk_cond_timedwait_until(&ts->waiter_cond, &ts->waiter_mutex, dl);
                        stop_now = ts->waiter_stop || ts->active_chain != chain;
                    }
                    vk_mutex_unlock(&ts->waiter_mutex);
                    if (stop_now) {
                        break;
                    }
                    vk_mutex_lock(&ts->collect_lock);
                    wui_tk_vk_timing_collect_locked(target, wui_tk_time_now_ns());
                    still_pending = chain_has_pending_up_to_locked(target, chain, wait_id);
                    sync_waiter_pending_locked(target, false, false);
                    vk_mutex_unlock(&ts->collect_lock);
                }
                if (still_pending) {
                    waited_ok_chain = chain;
                    waited_ok_id = wait_id;
                }
            } else if (vr == VK_TIMEOUT) {
                vk_mutex_lock(&ts->collect_lock);
                wui_tk_vk_timing_collect_locked(target, wake_ns);
                uint64_t bound = effective_hung_bound_ns(target, refresh_ns);
                if (wake_ns >= tail_submit_ns && (wake_ns - tail_submit_ns) >= bound) {
                    resolve_chain_up_to_locked(target, chain, wait_id, wake_ns, true);
                }
                sync_waiter_pending_locked(target, false, false);
                vk_mutex_unlock(&ts->collect_lock);
            } else if (vr == VK_ERROR_DEVICE_LOST) {
                atomic_store_explicit(&ctx->device_lost, true, memory_order_release);
                vk_mutex_lock(&ts->collect_lock);
                for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
                    resolve_entry_discarded_locked(target, &ts->ring[i], wake_ns, true);
                }
                vk_mutex_lock(&ts->waiter_mutex);
                ts->waiter_device_lost = true;
                ts->active_has_pending = false;
                ts->retired_has_pending = false;
                vk_mutex_unlock(&ts->waiter_mutex);
                vk_mutex_unlock(&ts->collect_lock);
            } else {
                vk_mutex_lock(&ts->collect_lock);
                wui_tk_vk_timing_collect_locked(target, wake_ns);
                bool is_active = target->sc.swapchain && target->sc.generation == chain;
                /* Under U5=b, an OUT_OF_DATE wait2 return on a chain that was already detached
                 * and retired leaves its pending entries to grace collection and hung bound B. */
                if (is_active || vr == VK_ERROR_SURFACE_LOST_KHR) {
                    wui_tk_vk_swapchain *sc_cur = find_swapchain_for_chain_locked(target, chain);
                    if (sc_cur) {
                        sc_cur->timing_retired_failed = true;
                    }
                    wui_tk_vk_timing_flush_chain_locked(target, chain, true);
                }
                vk_mutex_lock(&ts->waiter_mutex);
                if (ts->active_chain == chain) {
                    ts->active_chain_aborted = true;
                    atomic_store_explicit(&ts->active_chain_aborted_atomic, true,
                                          memory_order_release);
                    ts->active_has_pending = false;
                }
                vk_mutex_unlock(&ts->waiter_mutex);
                sync_waiter_pending_locked(target, false, false);
                vk_mutex_unlock(&ts->collect_lock);
            }

            vk_mutex_lock(&ts->waiter_mutex);
            atomic_store_explicit(&ts->waiter_busy_chain, 0u, memory_order_release);
            vk_cond_broadcast(&ts->waiter_cond);
            vk_mutex_unlock(&ts->waiter_mutex);
            continue;
        }

        /* Timed-sleep collector: handles swapchains without PRESENT_WAIT_2_BIT (§4.12.4),
         * post-follow-up waits when wait2 succeeded before results arrived, and U5=b retired
         * swapchain grace collection while the active chain is idle. */
        uint64_t now = wui_tk_time_now_ns();
        uint64_t r = effective_fallback_refresh_ns(target, refresh_ns);
        uint64_t earliest_hung = ts->earliest_hung_ns;
        uint64_t active_deadline_ns = UINT64_MAX;
        uint64_t deadline_ns;
        if (have_active) {
            if (fb_chain != chain || fb_tail_id != wait_id) {
                fb_chain = chain;
                fb_tail_id = wait_id;
                fb_step = 0u;
            }
            bool after_wait2 = (waited_ok_chain == chain && waited_ok_id >= wait_id);
            if (after_wait2) {
                uint64_t half_r = r > 1u ? r / 2u : 1u;
                if (fb_step == 0u) {
                    active_deadline_ns = sat_add_u64(now, half_r);
                } else if (fb_step == 1u) {
                    active_deadline_ns = sat_add_u64(now, r);
                } else if (fb_step == 2u) {
                    active_deadline_ns = sat_add_u64(now, 2u * r);
                } else {
                    active_deadline_ns = earliest_hung;
                }
            } else if (fb_step == 0u) {
                active_deadline_ns = sat_add_u64(tail_submit_ns, 2u * r);
            } else if (fb_step == 1u) {
                active_deadline_ns = sat_add_u64(tail_submit_ns, 3u * r);
            } else if (fb_step == 2u) {
                active_deadline_ns = sat_add_u64(tail_submit_ns, 5u * r);
            } else {
                active_deadline_ns = earliest_hung;
            }
            if (active_deadline_ns > earliest_hung) {
                active_deadline_ns = earliest_hung;
            }
            deadline_ns = active_deadline_ns;
            uint64_t retired_dl = sat_add_u64(now, r);
            if (ts->retired_has_pending && deadline_ns > retired_dl) {
                deadline_ns = retired_dl;
            }
        } else {
            deadline_ns = sat_add_u64(now, r);
            if (deadline_ns > earliest_hung) {
                deadline_ns = earliest_hung;
            }
        }

        bool timed_out = true;
        if (deadline_ns > now) {
            timed_out = vk_cond_timedwait_until(&ts->waiter_cond, &ts->waiter_mutex, deadline_ns);
        }
        bool stopped = ts->waiter_stop;
        bool active_changed = (ts->active_chain != chain || ts->active_tail_id != wait_id);
        vk_mutex_unlock(&ts->waiter_mutex);

        if (stopped) {
            return;
        }
        if (!timed_out && active_changed) {
            continue;
        }

        uint64_t wake_ns = wui_tk_time_now_ns();
        vk_mutex_lock(&ts->collect_lock);
        wui_tk_vk_timing_collect_locked(target, wake_ns);
        sync_waiter_pending_locked(target, false, false);
        vk_mutex_unlock(&ts->collect_lock);

        if (have_active && wake_ns >= active_deadline_ns && fb_step < 3u) {
            fb_step++;
        }
    }
}

#ifdef _WIN32
static DWORD WINAPI vk_present_waiter_main(LPVOID arg) {
    waiter_body((wui_tk_gpu_target *)arg);
    return 0;
}
#else
static void *vk_present_waiter_main(void *arg) {
    waiter_body((wui_tk_gpu_target *)arg);
    return NULL;
}
#endif

static void ensure_waiter_started(wui_tk_gpu_target *target) {
    wui_tk_vk_timing_state *ts = &target->timing;
    if (ts->waiter_started || ts->waiter_mode == WUI_TK_VK_WAITER_INLINE_ONLY ||
        !ts->locks_initialized) {
        return;
    }
#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, vk_present_waiter_main, target, 0, NULL);
    if (th != NULL) {
        ts->waiter_thread = th;
        ts->waiter_started = true;
    }
#else
    /* Block all signals in the waiter thread because YASL installs process signal handlers and
     * the waiter executes driver and application report callbacks. */
    sigset_t all;
    sigset_t saved;
    sigfillset(&all);
    bool masked = (pthread_sigmask(SIG_SETMASK, &all, &saved) == 0);
    int rc = pthread_create(&ts->waiter_thread, NULL, vk_present_waiter_main, target);
    if (masked) {
        (void)pthread_sigmask(SIG_SETMASK, &saved, NULL);
    }
    if (rc == 0) {
        ts->waiter_started = true;
    }
#endif
}

/* ---- Public internal lifecycle and present hooks ---- */

bool wui_tk_vk_timing_init(wui_tk_gpu_target *target) {
    if (!target) {
        return false;
    }
    wui_tk_vk_timing_state *ts = &target->timing;
    memset(ts, 0, sizeof(*ts));
    ts->earliest_hung_ns = UINT64_MAX;
    if (target->ctx) {
        ts->waiter_mode = target->ctx->test_waiter_mode;
    }
    atomic_init(&ts->waiter_busy_chain, 0u);
    atomic_init(&ts->active_outstanding_timed, 0u);
    atomic_init(&ts->active_chain_aborted_atomic, false);
    atomic_init(&ts->timing_props_dirty, false);
    atomic_init(&ts->time_domains_dirty, false);
    atomic_init(&ts->cal_seqlock.seq, 0u);
    atomic_init(&ts->cal_seqlock.offset_ns, 0);
    atomic_init(&ts->cal_seqlock.max_deviation_ns, 0u);
    atomic_init(&ts->cal_seqlock.domain, 0u);
    atomic_init(&ts->cal_seqlock.domain_id, 0u);
    atomic_init(&ts->cal_seqlock.stage, 0u);
    atomic_init(&ts->cal_seqlock.time_domains_counter, 0u);
    atomic_init(&ts->cal_seqlock.valid, false);
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        atomic_init(&ts->ring[i].state, WUI_TK_VK_TRACK_FREE);
    }
    if (!vk_mutex_init(&ts->collect_lock)) {
        return false;
    }
    if (!vk_mutex_init(&ts->waiter_mutex)) {
        vk_mutex_destroy(&ts->collect_lock);
        return false;
    }
    if (!vk_cond_init(&ts->waiter_cond)) {
        vk_mutex_destroy(&ts->waiter_mutex);
        vk_mutex_destroy(&ts->collect_lock);
        return false;
    }
    ts->locks_initialized = true;
    return true;
}

void wui_tk_vk_timing_destroy(wui_tk_gpu_target *target) {
    if (!target || !target->timing.locks_initialized) {
        return;
    }
    wui_tk_vk_timing_stop_and_flush(target);
    vk_cond_destroy(&target->timing.waiter_cond);
    vk_mutex_destroy(&target->timing.waiter_mutex);
    vk_mutex_destroy(&target->timing.collect_lock);
    target->timing.locks_initialized = false;
}

void wui_tk_vk_timing_lock_collect(wui_tk_gpu_target *target) {
    if (target && target->timing.locks_initialized) {
        vk_mutex_lock(&target->timing.collect_lock);
    }
}

void wui_tk_vk_timing_unlock_collect(wui_tk_gpu_target *target) {
    if (target && target->timing.locks_initialized) {
        vk_mutex_unlock(&target->timing.collect_lock);
    }
}

bool wui_tk_vk_timing_trylock_collect(wui_tk_gpu_target *target) {
    if (!target || !target->timing.locks_initialized) {
        return false;
    }
    return vk_mutex_trylock(&target->timing.collect_lock);
}

void wui_tk_vk_timing_detach_chain_locked(wui_tk_gpu_target *target, uint64_t chain_gen) {
    if (!target || !target->timing.locks_initialized) {
        return;
    }
    wui_tk_vk_timing_state *ts = &target->timing;
    vk_mutex_lock(&ts->waiter_mutex);
    if (ts->active_chain == chain_gen) {
        ts->active_swapchain = VK_NULL_HANDLE;
        ts->active_chain = 0u;
        ts->active_tail_id = 0u;
        ts->active_tail_submit_ns = 0u;
        ts->active_refresh_ns = 0u;
        ts->active_has_pending = false;
        ts->active_chain_aborted = false;
        atomic_store_explicit(&ts->active_chain_aborted_atomic, false, memory_order_release);
        vk_cond_broadcast(&ts->waiter_cond);
    }
    vk_mutex_unlock(&ts->waiter_mutex);
}

bool wui_tk_vk_timing_chain_is_busy(const wui_tk_gpu_target *target, uint64_t chain_gen) {
    if (!target || chain_gen == 0u) {
        return false;
    }
    return atomic_load_explicit(&target->timing.waiter_busy_chain, memory_order_acquire) ==
           chain_gen;
}

void wui_tk_vk_timing_wait_busy_chain_clear(wui_tk_gpu_target *target, uint64_t chain_gen) {
    if (!target || !target->timing.locks_initialized || chain_gen == 0u) {
        return;
    }
    wui_tk_vk_timing_state *ts = &target->timing;
    vk_mutex_lock(&ts->waiter_mutex);
    while (atomic_load_explicit(&ts->waiter_busy_chain, memory_order_acquire) == chain_gen) {
        vk_cond_wait(&ts->waiter_cond, &ts->waiter_mutex);
    }
    vk_mutex_unlock(&ts->waiter_mutex);
}

bool wui_tk_vk_timing_chain_has_pending_locked(const wui_tk_gpu_target *target,
                                               uint64_t chain_gen) {
    if (!target || chain_gen == 0u) {
        return false;
    }
    const wui_tk_vk_timing_state *ts = &target->timing;
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        uint32_t st = atomic_load_explicit(&ts->ring[i].state, memory_order_acquire);
        if ((st == WUI_TK_VK_TRACK_PENDING || st == WUI_TK_VK_TRACK_SUBMITTING) &&
            ts->ring[i].chain == chain_gen) {
            return true;
        }
    }
    return false;
}

void wui_tk_vk_timing_flush_chain_locked(wui_tk_gpu_target *target, uint64_t chain_gen,
                                         bool untracked) {
    if (!target || chain_gen == 0u) {
        return;
    }
    wui_tk_vk_timing_state *ts = &target->timing;
    uint64_t now_ns = wui_tk_time_now_ns();
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        if (ts->ring[i].chain == chain_gen) {
            resolve_entry_discarded_locked(target, &ts->ring[i], now_ns, untracked);
        }
    }
}

void wui_tk_vk_timing_free_chain_entries_locked(wui_tk_gpu_target *target, uint64_t chain_gen) {
    if (!target || chain_gen == 0u) {
        return;
    }
    wui_tk_vk_timing_state *ts = &target->timing;
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        uint32_t st = atomic_load_explicit(&ts->ring[i].state, memory_order_acquire);
        if (st != WUI_TK_VK_TRACK_FREE && ts->ring[i].chain == chain_gen) {
            release_ring_slot_locked(&ts->ring[i]);
        }
    }
}

void wui_tk_vk_timing_notify_retired_pending(wui_tk_gpu_target *target) {
    if (!target || !target->timing.locks_initialized) {
        return;
    }
    sync_waiter_pending_locked(target, false, true);
}

int32_t wui_tk_vk_timing_begin_present(wui_tk_gpu_target *target, uint64_t present_id,
                                       uint32_t mode, const wui_tk_gpu_present_hook *hook,
                                       const wui_tk_gpu_present_request *req,
                                       uint64_t acquire_wait_ns, bool *out_attach_timing) {
    *out_attach_timing = false;
    if (!target || !target->timing.locks_initialized || !hook || !hook->report || !req ||
        (req->flags & WUI_TK_GPU_PRESENT_TRACK) == 0u) {
        return -1;
    }
    wui_tk_vk_timing_state *ts = &target->timing;
    wui_tk_vk_swapchain *sc = &target->sc;

    vk_mutex_lock(&ts->collect_lock);
    if (!sc->uses_timing || !sc->has_target_domain || sc->timing_queue_size == 0u ||
        sc->outstanding_timed >= sc->timing_queue_size) {
        vk_mutex_unlock(&ts->collect_lock);
        return -1;
    }

    int32_t slot_idx = -1;
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        if (atomic_load_explicit(&ts->ring[i].state, memory_order_acquire) ==
            WUI_TK_VK_TRACK_FREE) {
            slot_idx = (int32_t)i;
            break;
        }
    }
    if (slot_idx < 0) {
        vk_mutex_unlock(&ts->collect_lock);
        return -1;
    }

    wui_tk_vk_tracked_present *e = &ts->ring[slot_idx];
    e->present_id = present_id;
    e->chain = sc->generation;
    e->submit_ns = 0u;
    e->target_ns = req->target_ns;
    e->frame_start_ns = req->frame_start_ns;
    e->queue_done_ns = 0u;
    e->acquire_wait_ns = acquire_wait_ns;
    e->refresh_hint_ns = req->refresh_hint_ns;
    e->token = req->token;
    e->cookie = req->cookie;
    e->hook = *hook;
    e->mode = mode;
    e->timed = true;
    e->report_complete = false;
    e->early_resolved = false;
    e->early_info = (wui_tk_host_presentation){0};
    atomic_store_explicit(&e->state, WUI_TK_VK_TRACK_SUBMITTING, memory_order_release);
    sc->outstanding_timed++;
    sync_active_outstanding_locked(target);
    *out_attach_timing = true;
    vk_mutex_unlock(&ts->collect_lock);
    return slot_idx;
}

static void deliver_immediate_discarded_locked(wui_tk_gpu_target *target,
                                               const wui_tk_gpu_present_hook *hook,
                                               const wui_tk_gpu_present_request *req,
                                               uint64_t acquire_wait_ns, uint64_t submit_ns,
                                               bool untracked) {
    if (!hook || !hook->report || !req || (req->flags & WUI_TK_GPU_PRESENT_TRACK) == 0u) {
        return;
    }
    const wui_tk_vk_swapchain *sc = target->sc.swapchain ? &target->sc : NULL;
    uint32_t refresh_ns = (sc && sc->has_timing_props && sc->refresh_duration_ns > 0u)
        ? clamp_refresh_u32(sc->refresh_duration_ns)
        : clamp_refresh_u32(req->refresh_hint_ns);
    wui_tk_gpu_present_report r = {
        .info = {
            .token = req->token,
            .presented_ns = 0u,
            .received_ns = submit_ns,
            .refresh_ns = refresh_ns,
            .flags = untracked ? WUI_TK_HOST_PRESENT_UNTRACKED : 0u,
            .discarded = true,
        },
        .cookie = req->cookie,
        .frame_start_ns = req->frame_start_ns,
        .target_ns = req->target_ns,
        .acquire_wait_ns = acquire_wait_ns,
        .submit_ns = submit_ns,
        .queue_done_ns = 0u,
    };
    hook->report(hook->userdata, &r);
}

void wui_tk_vk_timing_finish_present(wui_tk_gpu_target *target, int32_t ring_idx,
                                     uint64_t present_id, VkResult pres, uint64_t submit_ns,
                                     const wui_tk_gpu_present_hook *hook,
                                     const wui_tk_gpu_present_request *req,
                                     uint64_t acquire_wait_ns) {
    if (!target || !target->timing.locks_initialized) {
        return;
    }
    wui_tk_vk_timing_state *ts = &target->timing;
    wui_tk_vk_swapchain *sc = &target->sc;
    bool tracked = (hook != NULL && hook->report != NULL && req != NULL &&
                    (req->flags & WUI_TK_GPU_PRESENT_TRACK) != 0u);

    if (pres == VK_SUCCESS || pres == VK_SUBOPTIMAL_KHR) {
        if (ring_idx < 0) {
            if (tracked) {
                vk_mutex_lock(&ts->collect_lock);
                deliver_immediate_discarded_locked(
                    target, hook, req, acquire_wait_ns, submit_ns, true);
                vk_mutex_unlock(&ts->collect_lock);
            }
            return;
        }

        uint64_t chain_gen = sc->generation;
        VkSwapchainKHR swapchain = sc->swapchain;
        bool use_wait2 = sc->uses_present_wait2 &&
                         ts->waiter_mode == WUI_TK_VK_WAITER_AUTO;

        /* Spawn waiter outside collect_lock at the first timed present. */
        ensure_waiter_started(target);

        vk_mutex_lock(&ts->collect_lock);
        wui_tk_vk_tracked_present *e = &ts->ring[ring_idx];
        e->submit_ns = submit_ns;
        bool dev_lost = target->ctx &&
                        atomic_load_explicit(&target->ctx->device_lost, memory_order_acquire);
        if (e->early_resolved) {
            uint32_t expected = WUI_TK_VK_TRACK_SUBMITTING;
            if (atomic_compare_exchange_strong_explicit(
                    &e->state, &expected, WUI_TK_VK_TRACK_DONE,
                    memory_order_acq_rel, memory_order_acquire)) {
                deliver_report_locked(e, &e->early_info);
            }
            if (!e->timed || e->report_complete) {
                release_ring_slot_locked(e);
            }
        } else if (sc->timing_retired_failed || dev_lost) {
            /* A concurrent collector or waiter error lost the device or chain while this present
             * was in SUBMITTING; resolve immediately so it cannot strand unreported. */
            uint32_t expected = WUI_TK_VK_TRACK_SUBMITTING;
            if (atomic_compare_exchange_strong_explicit(
                    &e->state, &expected, WUI_TK_VK_TRACK_DONE,
                    memory_order_acq_rel, memory_order_acquire)) {
                wui_tk_host_presentation info = {
                    .token = e->token,
                    .presented_ns = 0u,
                    .received_ns = submit_ns,
                    .refresh_ns = swapchain_refresh_for_entry(sc, e, NULL),
                    .flags = WUI_TK_HOST_PRESENT_UNTRACKED,
                    .discarded = true,
                };
                deliver_report_locked(e, &info);
            }
            if (!e->timed || e->report_complete) {
                release_ring_slot_locked(e);
            }
        } else {
            atomic_store_explicit(&e->state, WUI_TK_VK_TRACK_PENDING, memory_order_release);
            vk_mutex_lock(&ts->waiter_mutex);
            ts->active_swapchain = swapchain;
            ts->active_chain = chain_gen;
            ts->active_use_wait2 = use_wait2;
            ts->active_chain_aborted = false;
            atomic_store_explicit(&ts->active_chain_aborted_atomic, false, memory_order_release);
            vk_mutex_unlock(&ts->waiter_mutex);
            sync_waiter_pending_locked(target, true, false);
        }
        vk_mutex_unlock(&ts->collect_lock);
        (void)present_id;
        return;
    }

    /* Non-presented error rows (§4.11). */
    bool untracked = (pres != VK_ERROR_OUT_OF_DATE_KHR);
    bool release_timing_slot = (pres == VK_ERROR_PRESENT_TIMING_QUEUE_FULL_EXT ||
                                pres == VK_ERROR_OUT_OF_HOST_MEMORY ||
                                pres == VK_ERROR_OUT_OF_DEVICE_MEMORY);

    vk_mutex_lock(&ts->collect_lock);
    if (ring_idx >= 0) {
        wui_tk_vk_tracked_present *e = &ts->ring[ring_idx];
        e->submit_ns = submit_ns;
        if (release_timing_slot && e->timed && !e->report_complete) {
            e->report_complete = true;
            if (sc->outstanding_timed > 0u) {
                sc->outstanding_timed--;
                sync_active_outstanding_locked(target);
            }
        }
        uint32_t expected = WUI_TK_VK_TRACK_SUBMITTING;
        if (atomic_compare_exchange_strong_explicit(
                &e->state, &expected, WUI_TK_VK_TRACK_DONE,
                memory_order_acq_rel, memory_order_acquire)) {
            wui_tk_host_presentation info = {
                .token = e->token,
                .presented_ns = 0u,
                .received_ns = submit_ns,
                .refresh_ns = swapchain_refresh_for_entry(sc, e, NULL),
                .flags = untracked ? WUI_TK_HOST_PRESENT_UNTRACKED : 0u,
                .discarded = true,
            };
            deliver_report_locked(e, &info);
        }
        if (!e->timed || e->report_complete) {
            release_ring_slot_locked(e);
        }
    } else if (tracked) {
        deliver_immediate_discarded_locked(target, hook, req, acquire_wait_ns, submit_ns, true);
    }

    if (pres == VK_ERROR_DEVICE_LOST) {
        for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
            resolve_entry_discarded_locked(target, &ts->ring[i], submit_ns, true);
        }
        vk_mutex_lock(&ts->waiter_mutex);
        ts->waiter_device_lost = true;
        ts->active_has_pending = false;
        ts->retired_has_pending = false;
        vk_cond_broadcast(&ts->waiter_cond);
        vk_mutex_unlock(&ts->waiter_mutex);
    }
    vk_mutex_unlock(&ts->collect_lock);
}

void wui_tk_vk_timing_stop_and_flush(wui_tk_gpu_target *target) {
    if (!target || !target->timing.locks_initialized) {
        return;
    }
    wui_tk_vk_timing_state *ts = &target->timing;

    vk_mutex_lock(&ts->waiter_mutex);
    ts->waiter_stop = true;
    ts->active_swapchain = VK_NULL_HANDLE;
    ts->active_chain = 0u;
    ts->active_has_pending = false;
    ts->retired_has_pending = false;
    vk_cond_broadcast(&ts->waiter_cond);
    vk_mutex_unlock(&ts->waiter_mutex);

    if (ts->waiter_started) {
#ifdef _WIN32
        (void)WaitForSingleObject(ts->waiter_thread, INFINITE);
        (void)CloseHandle(ts->waiter_thread);
        ts->waiter_thread = NULL;
#else
        (void)pthread_join(ts->waiter_thread, NULL);
#endif
        ts->waiter_started = false;
    }

    vk_mutex_lock(&ts->collect_lock);
    uint64_t now_ns = wui_tk_time_now_ns();
    wui_tk_vk_timing_collect_locked(target, now_ns);
    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        resolve_entry_discarded_locked(target, &ts->ring[i], now_ns, true);
        if (atomic_load_explicit(&ts->ring[i].state, memory_order_acquire) !=
            WUI_TK_VK_TRACK_FREE) {
            release_ring_slot_locked(&ts->ring[i]);
        }
    }
    target->sc.outstanding_timed = 0u;
    sync_active_outstanding_locked(target);
    for (uint32_t i = 0u; i < target->retire_count && i < WUI_TK_VK_RETIRE_MAX; i++) {
        target->retired[i].outstanding_timed = 0u;
    }
    vk_mutex_unlock(&ts->collect_lock);
}
