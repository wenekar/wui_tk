/* White-box unit tests for Vulkan VK_EXT_present_timing collection, slot accounting, waiter
 * timeouts, U5=b grace collection on retired swapchains, clock calibration, and the seqlock. */

#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_GNU_SOURCE)
#  define _GNU_SOURCE
#endif
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif

#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "render/gpu/vulkan/internal.h"
#include "wui_tk/host_spi.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <pthread.h>
#  include <time.h>
#endif

static void sleep_ms(uint32_t ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts = {
        .tv_sec = (time_t)(ms / 1000u),
        .tv_nsec = (long)((ms % 1000u) * 1000000u),
    };
    (void)nanosleep(&ts, NULL);
#endif
}

/* ---- Recorded reports (synchronized because the waiter thread delivers reports) ---- */

#define REPORT_CAP 128u

typedef struct report_log {
#ifdef _WIN32
    SRWLOCK lock;
#else
    pthread_mutex_t lock;
#endif
    uint32_t count;
    wui_tk_gpu_present_report items[REPORT_CAP];
} report_log;

static void log_init(report_log *log) {
    memset(log, 0, sizeof(*log));
#ifdef _WIN32
    InitializeSRWLock(&log->lock);
#else
    assert(pthread_mutex_init(&log->lock, NULL) == 0);
#endif
}

static void log_destroy(report_log *log) {
#ifndef _WIN32
    (void)pthread_mutex_destroy(&log->lock);
#else
    (void)log;
#endif
}

static void log_lock(report_log *log) {
#ifdef _WIN32
    AcquireSRWLockExclusive(&log->lock);
#else
    (void)pthread_mutex_lock(&log->lock);
#endif
}

static void log_unlock(report_log *log) {
#ifdef _WIN32
    ReleaseSRWLockExclusive(&log->lock);
#else
    (void)pthread_mutex_unlock(&log->lock);
#endif
}

static uint32_t log_count(report_log *log) {
    log_lock(log);
    uint32_t n = log->count;
    log_unlock(log);
    return n;
}

static bool log_get(report_log *log, uint32_t idx, wui_tk_gpu_present_report *out) {
    log_lock(log);
    bool ok = idx < log->count;
    if (ok && out) {
        *out = log->items[idx];
    }
    log_unlock(log);
    return ok;
}

static bool log_wait_count(report_log *log, uint32_t want, uint32_t timeout_ms) {
    uint64_t deadline = wui_tk_time_now_ns() + (uint64_t)timeout_ms * UINT64_C(1000000);
    for (;;) {
        if (log_count(log) >= want) {
            return true;
        }
        if (wui_tk_time_now_ns() >= deadline) {
            return false;
        }
        sleep_ms(1u);
    }
}

/* ---- Stub Vulkan environment ---- */

typedef struct stub_past_item {
    VkSwapchainKHR swapchain;
    uint64_t present_id;
    VkTimeDomainKHR domain;
    uint64_t domain_id;
    uint32_t stage_count;
    VkPresentStageTimeEXT stages[4];
    VkBool32 complete;
} stub_past_item;

typedef struct stub_past_batch {
    VkResult result;
    uint64_t timing_props_counter;
    uint64_t time_domains_counter;
    uint32_t count;
    stub_past_item items[8];
} stub_past_batch;

typedef struct stub_cal_sample {
    uint64_t ts_other;
    uint64_t ts_host;
    uint64_t max_deviation;
    VkResult result;
} stub_cal_sample;

typedef struct stub_env {
#ifdef _WIN32
    SRWLOCK lock;
#else
    pthread_mutex_t lock;
#endif
    VkResult next_present_result;
    bool present_saw_id2;
    uint64_t present_last_id2;
    bool present_saw_timing;
    VkPresentTimingInfoEXT present_last_timing;
    bool present_saw_mode;
    VkPresentModeKHR present_last_mode;
    uint32_t present_calls;
    bool surf_has_mailbox;
    bool surf_has_immediate;
    bool surf_fifo_abs;
    bool surf_fifo_rel;
    uint32_t surf_fifo_max_images;
    uint32_t surf_mailbox_min_images;
    uint32_t surf_immediate_min_images;
    uint32_t create_swapchain_calls;
    VkPresentModeKHR last_create_mode;
    uint32_t last_create_min_images;

    VkResult wait2_result;
    uint32_t wait2_sleep_ms;
    bool wait2_sleep_uses_timeout;
    bool wait2_block_until_release;
    atomic_bool wait2_in_call;
    atomic_bool wait2_release;
    atomic_uint wait2_calls;
    _Atomic uint64_t wait2_last_id;
    _Atomic uint64_t wait2_last_return_ns;
    VkSwapchainKHR wait2_last_swapchain;

    stub_past_batch past_queue[16];
    uint32_t past_head;
    uint32_t past_tail;
    uint64_t past_timing_counter;
    uint64_t past_domains_counter;
    atomic_uint past_calls;
    atomic_bool in_create_swapchain;
    atomic_bool past_called_during_create;

    VkResult timing_props_result;
    uint64_t timing_refresh_duration;
    uint64_t timing_refresh_interval;
    uint64_t timing_props_counter;
    atomic_uint timing_props_calls;

    VkTimeDomainKHR domains[4];
    uint64_t domain_ids[4];
    uint32_t domain_count;
    uint64_t domains_counter;
    atomic_uint domain_calls;

    stub_cal_sample cal_samples[8];
    uint32_t cal_sample_count;
    uint32_t cal_sample_idx;
    uint32_t cal_calls;
    VkTimeDomainKHR cal_last_domain;
    bool cal_last_had_sc_info;
    VkSwapchainKHR cal_last_sc;
    uint32_t cal_last_stage;
    uint64_t cal_last_domain_id;

    uint64_t next_fake_sc_handle;
    VkSwapchainKHR destroyed_scs[16];
    uint32_t destroyed_sc_count;
    bool destroyed_while_wait2_busy;
    VkFence last_fence;
    uint64_t next_fake_handle;
    atomic_uint sem_counter_calls;
    uint64_t sem_counter_val;
} stub_env;

static stub_env *g_env = NULL;

static void env_lock(stub_env *env) {
#ifdef _WIN32
    AcquireSRWLockExclusive(&env->lock);
#else
    (void)pthread_mutex_lock(&env->lock);
#endif
}

static void env_unlock(stub_env *env) {
#ifdef _WIN32
    ReleaseSRWLockExclusive(&env->lock);
#else
    (void)pthread_mutex_unlock(&env->lock);
#endif
}

static void env_init(stub_env *env) {
    memset(env, 0, sizeof(*env));
#ifdef _WIN32
    InitializeSRWLock(&env->lock);
#else
    assert(pthread_mutex_init(&env->lock, NULL) == 0);
#endif
    env->next_present_result = VK_SUCCESS;
    env->wait2_result = VK_TIMEOUT;
    env->timing_props_result = VK_SUCCESS;
    env->timing_refresh_duration = UINT64_C(20000000);
    env->timing_refresh_interval = UINT64_C(20000000);
    env->domains[0] = WUI_TK_VK_HOST_TIME_DOMAIN;
    env->domain_ids[0] = 7u;
    env->domain_count = 1u;
    env->next_fake_sc_handle = 0x100u;
    env->next_fake_handle = 0x1000u;
    env->sem_counter_val = UINT64_MAX;
    atomic_init(&env->sem_counter_calls, 0u);
    atomic_init(&env->wait2_in_call, false);
    atomic_init(&env->wait2_release, false);
    atomic_init(&env->wait2_calls, 0u);
    atomic_init(&env->wait2_last_id, 0u);
    atomic_init(&env->wait2_last_return_ns, 0u);
    atomic_init(&env->past_calls, 0u);
    atomic_init(&env->in_create_swapchain, false);
    atomic_init(&env->past_called_during_create, false);
    atomic_init(&env->timing_props_calls, 0u);
    atomic_init(&env->domain_calls, 0u);
    g_env = env;
}

static void env_destroy(stub_env *env) {
    g_env = NULL;
#ifndef _WIN32
    (void)pthread_mutex_destroy(&env->lock);
#else
    (void)env;
#endif
}

static void env_push_past(stub_env *env, const stub_past_batch *batch) {
    env_lock(env);
    assert(env->past_tail - env->past_head < 16u);
    env->past_queue[env->past_tail % 16u] = *batch;
    env->past_tail++;
    env_unlock(env);
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_queue_present(
    VkQueue queue, const VkPresentInfoKHR *info) {
    (void)queue;
    stub_env *env = g_env;
    env_lock(env);
    env->present_calls++;
    env->present_saw_id2 = false;
    env->present_last_id2 = 0u;
    env->present_saw_timing = false;
    memset(&env->present_last_timing, 0, sizeof(env->present_last_timing));
    env->present_saw_mode = false;
    env->present_last_mode = VK_PRESENT_MODE_FIFO_KHR;
    for (const VkBaseInStructure *p = (const VkBaseInStructure *)info->pNext; p; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR) {
            const VkPresentId2KHR *id2 = (const VkPresentId2KHR *)p;
            env->present_saw_id2 = true;
            if (id2->swapchainCount > 0u && id2->pPresentIds) {
                env->present_last_id2 = id2->pPresentIds[0];
            }
        } else if (p->sType == VK_STRUCTURE_TYPE_PRESENT_TIMINGS_INFO_EXT) {
            const VkPresentTimingsInfoEXT *ti = (const VkPresentTimingsInfoEXT *)p;
            env->present_saw_timing = true;
            if (ti->swapchainCount > 0u && ti->pTimingInfos) {
                env->present_last_timing = ti->pTimingInfos[0];
            }
        } else if (p->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_KHR) {
            const VkSwapchainPresentModeInfoKHR *mi = (const VkSwapchainPresentModeInfoKHR *)p;
            env->present_saw_mode = true;
            if (mi->swapchainCount > 0u && mi->pPresentModes) {
                env->present_last_mode = mi->pPresentModes[0];
            }
        }
    }
    VkResult vr = env->next_present_result;
    env->next_present_result = VK_SUCCESS;
    env_unlock(env);
    return vr;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_wait_for_present2(
    VkDevice device, VkSwapchainKHR swapchain, const VkPresentWait2InfoKHR *info) {
    (void)device;
    stub_env *env = g_env;
    atomic_fetch_add_explicit(&env->wait2_calls, 1u, memory_order_acq_rel);
    atomic_store_explicit(&env->wait2_last_id, info->presentId, memory_order_release);

    env_lock(env);
    env->wait2_last_swapchain = swapchain;
    uint32_t sleep_dur = env->wait2_sleep_ms;
    bool use_timeout = env->wait2_sleep_uses_timeout;
    bool block_rel = env->wait2_block_until_release;
    VkResult vr = env->wait2_result;
    env_unlock(env);

    atomic_store_explicit(&env->wait2_in_call, true, memory_order_release);
    if (block_rel) {
        while (!atomic_load_explicit(&env->wait2_release, memory_order_acquire)) {
            sleep_ms(1u);
        }
        env_lock(env);
        vr = env->wait2_result;
        env_unlock(env);
    } else if (use_timeout) {
        uint32_t ms = (uint32_t)(info->timeout / UINT64_C(1000000));
        if (ms == 0u) {
            ms = 1u;
        }
        sleep_ms(ms);
    } else if (sleep_dur > 0u) {
        sleep_ms(sleep_dur);
    }
    atomic_store_explicit(&env->wait2_last_return_ns, wui_tk_time_now_ns(), memory_order_release);
    atomic_store_explicit(&env->wait2_in_call, false, memory_order_release);
    return vr;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_past_timing(
    VkDevice device, const VkPastPresentationTimingInfoEXT *info,
    VkPastPresentationTimingPropertiesEXT *props) {
    (void)device;
    stub_env *env = g_env;
    atomic_fetch_add_explicit(&env->past_calls, 1u, memory_order_acq_rel);
    if (atomic_load_explicit(&env->in_create_swapchain, memory_order_acquire)) {
        atomic_store_explicit(&env->past_called_during_create, true, memory_order_release);
    }
    env_lock(env);
    props->timingPropertiesCounter = env->past_timing_counter;
    props->timeDomainsCounter = env->past_domains_counter;
    /* Find the earliest queued batch matching this swapchain (or wildcard NULL). */
    uint32_t match = env->past_tail;
    for (uint32_t idx = env->past_head; idx < env->past_tail; idx++) {
        stub_past_batch *b = &env->past_queue[idx % 16u];
        if (b->count == 0u || b->items[0].swapchain == VK_NULL_HANDLE ||
            b->items[0].swapchain == info->swapchain) {
            match = idx;
            break;
        }
    }
    if (match == env->past_tail) {
        props->presentationTimingCount = 0u;
        env_unlock(env);
        return VK_SUCCESS;
    }

    stub_past_batch batch = env->past_queue[match % 16u];
    for (uint32_t idx = match; idx + 1u < env->past_tail; idx++) {
        env->past_queue[idx % 16u] = env->past_queue[(idx + 1u) % 16u];
    }
    env->past_tail--;
    env_unlock(env);

    props->timingPropertiesCounter = batch.timing_props_counter;
    props->timeDomainsCounter = batch.time_domains_counter;
    if (batch.result != VK_SUCCESS && batch.result != VK_INCOMPLETE) {
        props->presentationTimingCount = 0u;
        return batch.result;
    }
    uint32_t cap = props->presentationTimingCount;
    uint32_t n = batch.count < cap ? batch.count : cap;
    props->presentationTimingCount = n;
    for (uint32_t i = 0u; i < n; i++) {
        VkPastPresentationTimingEXT *dst = &props->pPresentationTimings[i];
        const stub_past_item *src = &batch.items[i];
        assert(dst->presentStageCount >= src->stage_count);
        dst->presentId = src->present_id;
        dst->timeDomain = src->domain;
        dst->timeDomainId = src->domain_id;
        dst->reportComplete = src->complete;
        dst->presentStageCount = src->stage_count;
        for (uint32_t s = 0u; s < src->stage_count; s++) {
            dst->pPresentStages[s] = src->stages[s];
        }
    }
    return batch.result;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_set_queue_size(
    VkDevice device, VkSwapchainKHR swapchain, uint32_t size) {
    (void)device;
    (void)swapchain;
    (void)size;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_timing_props(
    VkDevice device, VkSwapchainKHR swapchain, VkSwapchainTimingPropertiesEXT *props,
    uint64_t *counter) {
    (void)device;
    (void)swapchain;
    stub_env *env = g_env;
    atomic_fetch_add_explicit(&env->timing_props_calls, 1u, memory_order_acq_rel);
    env_lock(env);
    VkResult vr = env->timing_props_result;
    props->refreshDuration = env->timing_refresh_duration;
    props->refreshInterval = env->timing_refresh_interval;
    if (counter) {
        *counter = env->timing_props_counter;
    }
    env_unlock(env);
    return vr;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_time_domains(
    VkDevice device, VkSwapchainKHR swapchain, VkSwapchainTimeDomainPropertiesEXT *props,
    uint64_t *counter) {
    (void)device;
    (void)swapchain;
    stub_env *env = g_env;
    atomic_fetch_add_explicit(&env->domain_calls, 1u, memory_order_acq_rel);
    env_lock(env);
    if (counter) {
        *counter = env->domains_counter;
    }
    if (!props->pTimeDomains) {
        props->timeDomainCount = env->domain_count;
    } else {
        uint32_t n = env->domain_count < props->timeDomainCount
            ? env->domain_count : props->timeDomainCount;
        props->timeDomainCount = n;
        for (uint32_t i = 0u; i < n; i++) {
            props->pTimeDomains[i] = env->domains[i];
            if (props->pTimeDomainIds) {
                props->pTimeDomainIds[i] = env->domain_ids[i];
            }
        }
    }
    env_unlock(env);
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_calibrated_timestamps(
    VkDevice device, uint32_t count, const VkCalibratedTimestampInfoKHR *infos,
    uint64_t *timestamps, uint64_t *max_deviation) {
    (void)device;
    assert(count == 2u);
    assert(infos[1].timeDomain == WUI_TK_VK_HOST_TIME_DOMAIN);
    assert(infos[1].pNext == NULL);
    stub_env *env = g_env;
    env_lock(env);
    env->cal_calls++;
    env->cal_last_domain = infos[0].timeDomain;
    env->cal_last_had_sc_info = (infos[0].pNext != NULL);
    if (infos[0].pNext) {
        const VkSwapchainCalibratedTimestampInfoEXT *sc =
            (const VkSwapchainCalibratedTimestampInfoEXT *)infos[0].pNext;
        assert(sc->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_CALIBRATED_TIMESTAMP_INFO_EXT);
        env->cal_last_sc = sc->swapchain;
        env->cal_last_stage = (uint32_t)sc->presentStage;
        env->cal_last_domain_id = sc->timeDomainId;
    } else {
        env->cal_last_sc = VK_NULL_HANDLE;
        env->cal_last_stage = 0u;
        env->cal_last_domain_id = 0u;
    }
    uint32_t idx = env->cal_sample_idx < env->cal_sample_count
        ? env->cal_sample_idx++ : (env->cal_sample_count > 0u ? env->cal_sample_count - 1u : 0u);
    stub_cal_sample s = env->cal_sample_count > 0u
        ? env->cal_samples[idx]
        : (stub_cal_sample){ .result = VK_ERROR_UNKNOWN };
    env_unlock(env);
    if (s.result != VK_SUCCESS) {
        return s.result;
    }
    timestamps[0] = s.ts_other;
    timestamps[1] = s.ts_host;
    *max_deviation = s.max_deviation;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_reset_fences(
    VkDevice device, uint32_t count, const VkFence *fences) {
    (void)device;
    (void)count;
    (void)fences;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_fence_status(VkDevice device, VkFence fence) {
    (void)device;
    (void)fence;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_wait_fences(
    VkDevice device, uint32_t count, const VkFence *fences, VkBool32 wait_all, uint64_t timeout) {
    (void)device;
    (void)count;
    (void)fences;
    (void)wait_all;
    (void)timeout;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_sem_counter(
    VkDevice device, VkSemaphore sem, uint64_t *val) {
    (void)device;
    (void)sem;
    stub_env *env = g_env;
    atomic_fetch_add_explicit(&env->sem_counter_calls, 1u, memory_order_acq_rel);
    *val = env->sem_counter_val;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_acquire_next_image(
    VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
    VkSemaphore semaphore, VkFence fence, uint32_t *out_idx) {
    (void)device;
    (void)swapchain;
    (void)timeout;
    (void)semaphore;
    (void)fence;
    *out_idx = 0u;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_wait_sems(
    VkDevice device, const VkSemaphoreWaitInfo *info, uint64_t timeout) {
    (void)device;
    (void)info;
    (void)timeout;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_queue_submit2(
    VkQueue queue, uint32_t count, const VkSubmitInfo2 *submits, VkFence fence) {
    (void)queue;
    (void)count;
    (void)submits;
    (void)fence;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_release_images(
    VkDevice device, const VkReleaseSwapchainImagesInfoKHR *info) {
    (void)device;
    (void)info;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_surf_formats(
    VkPhysicalDevice pd, VkSurfaceKHR s, uint32_t *count, VkSurfaceFormatKHR *formats) {
    (void)pd;
    (void)s;
    if (!formats) {
        *count = 1u;
        return VK_SUCCESS;
    }
    *count = 1u;
    formats[0] = (VkSurfaceFormatKHR){
        .format = VK_FORMAT_B8G8R8A8_UNORM,
        .colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
    };
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_surf_modes(
    VkPhysicalDevice pd, VkSurfaceKHR s, uint32_t *count, VkPresentModeKHR *modes) {
    (void)pd;
    (void)s;
    stub_env *env = g_env;
    uint32_t want = 1u + (env->surf_has_mailbox ? 1u : 0u) + (env->surf_has_immediate ? 1u : 0u);
    if (!modes) {
        *count = want;
        return VK_SUCCESS;
    }
    uint32_t n = 0u;
    if (n < *count) {
        modes[n++] = VK_PRESENT_MODE_FIFO_KHR;
    }
    if (env->surf_has_mailbox && n < *count) {
        modes[n++] = VK_PRESENT_MODE_MAILBOX_KHR;
    }
    if (env->surf_has_immediate && n < *count) {
        modes[n++] = VK_PRESENT_MODE_IMMEDIATE_KHR;
    }
    *count = n;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_surf_caps(
    VkPhysicalDevice pd, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR *caps) {
    (void)pd;
    (void)s;
    *caps = (VkSurfaceCapabilitiesKHR){
        .minImageCount = 3u,
        .maxImageCount = 8u,
        .currentExtent = { 320u, 200u },
        .minImageExtent = { 1u, 1u },
        .maxImageExtent = { 4096u, 4096u },
        .maxImageArrayLayers = 1u,
        .supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
    };
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_surf_caps2(
    VkPhysicalDevice pd, const VkPhysicalDeviceSurfaceInfo2KHR *info,
    VkSurfaceCapabilities2KHR *caps2) {
    stub_env *env = g_env;
    VkPresentModeKHR qmode = VK_PRESENT_MODE_FIFO_KHR;
    for (const VkBaseInStructure *p = (const VkBaseInStructure *)info->pNext; p; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_KHR) {
            qmode = ((const VkSurfacePresentModeKHR *)p)->presentMode;
        }
    }
    (void)stub_get_surf_caps(pd, info->surface, &caps2->surfaceCapabilities);
    if (qmode == VK_PRESENT_MODE_FIFO_KHR && env->surf_fifo_max_images > 0u) {
        caps2->surfaceCapabilities.minImageCount = 2u;
        caps2->surfaceCapabilities.maxImageCount = env->surf_fifo_max_images;
    } else if (qmode == VK_PRESENT_MODE_MAILBOX_KHR && env->surf_mailbox_min_images > 0u) {
        caps2->surfaceCapabilities.minImageCount = env->surf_mailbox_min_images;
    } else if (qmode == VK_PRESENT_MODE_IMMEDIATE_KHR && env->surf_immediate_min_images > 0u) {
        caps2->surfaceCapabilities.minImageCount = env->surf_immediate_min_images;
    }
    for (VkBaseOutStructure *p = (VkBaseOutStructure *)caps2->pNext; p; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_ID_2_KHR) {
            ((VkSurfaceCapabilitiesPresentId2KHR *)p)->presentId2Supported = VK_TRUE;
        } else if (p->sType == VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_WAIT_2_KHR) {
            ((VkSurfaceCapabilitiesPresentWait2KHR *)p)->presentWait2Supported = VK_TRUE;
        } else if (p->sType == VK_STRUCTURE_TYPE_PRESENT_TIMING_SURFACE_CAPABILITIES_EXT) {
            VkPresentTimingSurfaceCapabilitiesEXT *pt = (VkPresentTimingSurfaceCapabilitiesEXT *)p;
            pt->presentTimingSupported = VK_TRUE;
            pt->presentStageQueries = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT |
                                      VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT;
            if (qmode == VK_PRESENT_MODE_FIFO_KHR) {
                pt->presentAtAbsoluteTimeSupported = env->surf_fifo_abs ? VK_TRUE : VK_FALSE;
                pt->presentAtRelativeTimeSupported = env->surf_fifo_rel ? VK_TRUE : VK_FALSE;
            } else {
                pt->presentAtAbsoluteTimeSupported = VK_FALSE;
                pt->presentAtRelativeTimeSupported = VK_FALSE;
            }
        } else if (p->sType == VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_COMPATIBILITY_KHR) {
            VkSurfacePresentModeCompatibilityKHR *c = (VkSurfacePresentModeCompatibilityKHR *)p;
            uint32_t want = 1u + (env->surf_has_mailbox ? 1u : 0u) +
                            (env->surf_has_immediate ? 1u : 0u);
            if (!c->pPresentModes) {
                c->presentModeCount = want;
            } else if (c->presentModeCount > 0u) {
                uint32_t n = 0u;
                c->pPresentModes[n++] = VK_PRESENT_MODE_FIFO_KHR;
                if (env->surf_has_mailbox && n < c->presentModeCount) {
                    c->pPresentModes[n++] = VK_PRESENT_MODE_MAILBOX_KHR;
                }
                if (env->surf_has_immediate && n < c->presentModeCount) {
                    c->pPresentModes[n++] = VK_PRESENT_MODE_IMMEDIATE_KHR;
                }
                c->presentModeCount = n;
            }
        }
    }
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_create_swapchain(
    VkDevice device, const VkSwapchainCreateInfoKHR *info,
    const VkAllocationCallbacks *alloc, VkSwapchainKHR *out) {
    (void)device;
    (void)info;
    (void)alloc;
    stub_env *env = g_env;
    atomic_store_explicit(&env->in_create_swapchain, true, memory_order_release);
    sleep_ms(2u);
    env_lock(env);
    uint64_t h = env->next_fake_sc_handle++;
    env->create_swapchain_calls++;
    env->last_create_mode = info ? info->presentMode : VK_PRESENT_MODE_FIFO_KHR;
    env->last_create_min_images = info ? info->minImageCount : 0u;
    env_unlock(env);
    atomic_store_explicit(&env->in_create_swapchain, false, memory_order_release);
    *out = (VkSwapchainKHR)(uintptr_t)h;
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL stub_destroy_swapchain(
    VkDevice device, VkSwapchainKHR sc, const VkAllocationCallbacks *alloc) {
    (void)device;
    (void)alloc;
    stub_env *env = g_env;
    env_lock(env);
    if (atomic_load_explicit(&env->wait2_in_call, memory_order_acquire) &&
        env->wait2_last_swapchain == sc) {
        env->destroyed_while_wait2_busy = true;
    }
    if (env->destroyed_sc_count < 16u) {
        env->destroyed_scs[env->destroyed_sc_count++] = sc;
    }
    env_unlock(env);
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_get_sc_images(
    VkDevice device, VkSwapchainKHR sc, uint32_t *count, VkImage *images) {
    (void)device;
    (void)sc;
    uint32_t n = *count < 3u ? *count : 3u;
    *count = n;
    for (uint32_t i = 0u; i < n; i++) {
        images[i] = (VkImage)(uintptr_t)(0x2000u + i);
    }
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_create_image_view(
    VkDevice d, const VkImageViewCreateInfo *ci, const VkAllocationCallbacks *a, VkImageView *out) {
    (void)d; (void)ci; (void)a;
    *out = (VkImageView)(uintptr_t)(g_env->next_fake_handle++);
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL stub_destroy_image_view(
    VkDevice d, VkImageView v, const VkAllocationCallbacks *a) {
    (void)d; (void)v; (void)a;
}
static VKAPI_ATTR VkResult VKAPI_CALL stub_create_sem(
    VkDevice d, const VkSemaphoreCreateInfo *ci, const VkAllocationCallbacks *a, VkSemaphore *out) {
    (void)d; (void)ci; (void)a;
    *out = (VkSemaphore)(uintptr_t)(g_env->next_fake_handle++);
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL stub_destroy_sem(
    VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a) {
    (void)d; (void)s; (void)a;
}
static VKAPI_ATTR VkResult VKAPI_CALL stub_create_fence(
    VkDevice d, const VkFenceCreateInfo *ci, const VkAllocationCallbacks *a, VkFence *out) {
    (void)d; (void)ci; (void)a;
    *out = (VkFence)(uintptr_t)(g_env->next_fake_handle++);
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL stub_destroy_fence(
    VkDevice d, VkFence f, const VkAllocationCallbacks *a) {
    (void)d; (void)f; (void)a;
}

/* ---- Fixture setup helpers ---- */

typedef struct hook_ctx {
    report_log *log;
    uint64_t next_token;
    uint64_t refresh_hint_ns;
    uint64_t req_target_ns;
    uint32_t req_extra_flags;
    uint32_t last_caps;
    uint32_t last_rate;
    uint32_t last_refresh_ns;
    uint32_t prepare_calls;
    wui_tk_gpu_target *dirty_target_once;
    bool track;
} hook_ctx;

static void test_prepare(void *ud, const wui_tk_gpu_present_info *info,
                         wui_tk_gpu_present_request *req) {
    hook_ctx *hc = (hook_ctx *)ud;
    hc->prepare_calls++;
    hc->last_caps = info->caps;
    hc->last_rate = info->rate;
    hc->last_refresh_ns = info->refresh_ns;
    if (hc->dirty_target_once) {
        atomic_store_explicit(&hc->dirty_target_once->timing.time_domains_dirty, true,
                              memory_order_release);
        hc->dirty_target_once = NULL;
    }
    if (hc->track) {
        req->flags = WUI_TK_GPU_PRESENT_TRACK | hc->req_extra_flags;
        req->token = ++hc->next_token;
        req->cookie = (void *)(uintptr_t)(0x5000u + req->token);
        req->frame_start_ns = wui_tk_time_now_ns();
        req->target_ns = hc->req_target_ns;
        req->refresh_hint_ns = hc->refresh_hint_ns;
    }
}

static void test_report(void *ud, const wui_tk_gpu_present_report *r) {
    hook_ctx *hc = (hook_ctx *)ud;
    log_lock(hc->log);
    assert(hc->log->count < REPORT_CAP);
    hc->log->items[hc->log->count++] = *r;
    log_unlock(hc->log);
}

static void setup_target(wui_tk_gpu_context *ctx, wui_tk_gpu_target *target,
                         bool use_wait2, uint32_t queue_size) {
    memset(ctx, 0, sizeof(*ctx));
    memset(target, 0, sizeof(*target));
    ctx->device = (VkDevice)(uintptr_t)0x1u;
    ctx->physical_device = (VkPhysicalDevice)(uintptr_t)0x2u;
    ctx->graphics_queue = (VkQueue)(uintptr_t)0x3u;
    ctx->has_swapchain_ext = true;
    ctx->caps2 = true;
    ctx->surface_maint1 = true;
    ctx->surface_maint1_khr = true;
    ctx->maint1 = true;
    ctx->present_id2 = true;
    ctx->present_wait2 = use_wait2;
    ctx->timing = true;
    ctx->calibrated = true;
    ctx->next_serial = 2u;
    atomic_init(&ctx->device_lost, false);

    ctx->vk.QueuePresentKHR = stub_queue_present;
    ctx->vk.WaitForPresent2KHR = stub_wait_for_present2;
    ctx->vk.GetPastPresentationTimingEXT = stub_get_past_timing;
    ctx->vk.SetSwapchainPresentTimingQueueSizeEXT = stub_set_queue_size;
    ctx->vk.GetSwapchainTimingPropertiesEXT = stub_get_timing_props;
    ctx->vk.GetSwapchainTimeDomainPropertiesEXT = stub_get_time_domains;
    ctx->vk.GetCalibratedTimestampsKHR = stub_get_calibrated_timestamps;
    ctx->vk.ResetFences = stub_reset_fences;
    ctx->vk.GetFenceStatus = stub_get_fence_status;
    ctx->vk.WaitForFences = stub_wait_fences;
    ctx->vk.GetSemaphoreCounterValue = stub_get_sem_counter;
    ctx->vk.WaitSemaphores = stub_wait_sems;
    ctx->vk.QueueSubmit2 = stub_queue_submit2;
    ctx->vk.ReleaseSwapchainImagesKHR = stub_release_images;
    ctx->vk.GetPhysicalDeviceSurfaceFormatsKHR = stub_get_surf_formats;
    ctx->vk.GetPhysicalDeviceSurfacePresentModesKHR = stub_get_surf_modes;
    ctx->vk.GetPhysicalDeviceSurfaceCapabilitiesKHR = stub_get_surf_caps;
    ctx->vk.GetPhysicalDeviceSurfaceCapabilities2KHR = stub_get_surf_caps2;
    ctx->vk.CreateSwapchainKHR = stub_create_swapchain;
    ctx->vk.DestroySwapchainKHR = stub_destroy_swapchain;
    ctx->vk.GetSwapchainImagesKHR = stub_get_sc_images;
    ctx->vk.CreateImageView = stub_create_image_view;
    ctx->vk.DestroyImageView = stub_destroy_image_view;
    ctx->vk.CreateSemaphore = stub_create_sem;
    ctx->vk.DestroySemaphore = stub_destroy_sem;
    ctx->vk.CreateFence = stub_create_fence;
    ctx->vk.DestroyFence = stub_destroy_fence;

    target->ctx = ctx;
    target->surface = (VkSurfaceKHR)(uintptr_t)0x4u;
    target->next_chain_gen = 1u;
    assert(wui_tk_vk_timing_init(target));

    wui_tk_vk_swapchain *sc = &target->sc;
    sc->swapchain = (VkSwapchainKHR)(uintptr_t)0x10u;
    sc->generation = 1u;
    sc->extent = (VkExtent2D){ 320u, 200u };
    sc->image_count = 3u;
    sc->present_count = 3u;
    sc->current_mode = WUI_TK_VK_MODE_FIFO;
    sc->mode_plan = (wui_tk_vk_mode_plan){
        .create_mode = WUI_TK_VK_MODE_FIFO,
        .switchable = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO),
        .untargeted = WUI_TK_VK_MODE_FIFO,
        .targeted = WUI_TK_VK_MODE_FIFO,
        .unpaced = WUI_TK_VK_MODE_FIFO,
    };
    sc->uses_maint1 = true;
    sc->uses_present_id2 = true;
    sc->uses_present_wait2 = use_wait2;
    sc->uses_timing = true;
    sc->display_stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT;
    sc->query_stages = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT |
                       VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT;
    for (uint32_t i = 0u; i < sc->present_count; i++) {
        sc->present_slots[i].render_done = (VkSemaphore)(uintptr_t)(0x20u + i);
        sc->present_slots[i].fence = (VkFence)(uintptr_t)(0x30u + i);
        sc->present_slots[i].state = WUI_TK_VK_PSLOT_FREE;
    }
    wui_tk_vk_timing_setup_swapchain(target, sc);
    if (queue_size > 0u) {
        sc->timing_queue_size = queue_size;
    }
}

/* ---- Test cases ---- */

static void test_formulas_and_qpc(void) {
    assert(wui_tk_vk_timing_slice_ns(0u) == UINT64_C(33000000));
    assert(wui_tk_vk_timing_slice_ns(UINT64_C(1000000)) == UINT64_C(4000000));
    assert(wui_tk_vk_timing_slice_ns(UINT64_C(10000000)) == UINT64_C(20000000));
    assert(wui_tk_vk_timing_slice_ns(UINT64_C(16666667)) == UINT64_C(33000000));
    assert(wui_tk_vk_timing_slice_ns(UINT64_C(50000000)) == UINT64_C(33000000));
    assert(wui_tk_vk_timing_slice_ns(UINT64_MAX) == UINT64_C(33000000));

    assert(wui_tk_vk_timing_hung_bound_ns(0u) == UINT64_C(1000000000));
    assert(wui_tk_vk_timing_hung_bound_ns(UINT64_C(1000000)) == UINT64_C(250000000));
    assert(wui_tk_vk_timing_hung_bound_ns(UINT64_C(10000000)) == UINT64_C(640000000));
    assert(wui_tk_vk_timing_hung_bound_ns(UINT64_C(20000000)) == UINT64_C(1000000000));
    assert(wui_tk_vk_timing_hung_bound_ns(UINT64_MAX) == UINT64_C(1000000000));

    assert(wui_tk_vk_qpc_to_ns(12345u, 0u) == 0u);
    assert(wui_tk_vk_qpc_to_ns(0u, UINT64_C(10000000)) == 0u);
    assert(wui_tk_vk_qpc_to_ns(UINT64_C(10000000), UINT64_C(10000000)) == UINT64_C(1000000000));
    assert(wui_tk_vk_qpc_to_ns(UINT64_C(123456789), UINT64_C(10000000)) == UINT64_C(12345678900));
    /* High tick count (years of uptime at 10 MHz) without 64-bit multiplication overflow. */
    uint64_t ten_years_ticks = UINT64_C(315360000) * UINT64_C(10000000);
    assert(wui_tk_vk_qpc_to_ns(ten_years_ticks, UINT64_C(10000000)) ==
           UINT64_C(315360000000000000));
    /* Remainder that would overflow rem * 1e9 if computed naively. */
    uint64_t big_freq = UINT64_C(40000000000);
    uint64_t half_sec = wui_tk_vk_qpc_to_ns(big_freq / 2u, big_freq);
    assert(half_sec >= UINT64_C(499999990) && half_sec <= UINT64_C(500000010));

    /* Collector converts QUERY_PERFORMANCE_COUNTER timestamps using host QPC frequency. */
    stub_env env;
    env_init(&env);
    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 6u);
    target.timing.waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;
    target.timing.test_qpc_freq = UINT64_C(10000000);

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 1u,
            .domain = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR,
            .domain_id = 1u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = UINT64_C(25000000), /* 2.5 s at 10 MHz */
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b);
    wui_tk_vk_timing_collect_inline(&target);

    wui_tk_gpu_present_report r = {0};
    assert(log_count(&log) == 1u);
    assert(log_get(&log, 0u, &r));
    assert(!r.info.discarded);
    assert(r.info.presented_ns == UINT64_C(2500000000));

    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_partial_out_of_order_and_duplicate(void) {
    stub_env env;
    env_init(&env);
    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 6u);
    target.timing.waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    for (uint32_t i = 0u; i < 3u; i++) {
        assert(wui_tk_vk_present(&target, i, i, 2u + i, false, false, &hook) ==
               WUI_TK_VK_PRESENT_SHOWN);
    }
    assert(target.sc.outstanding_timed == 3u);

    uint64_t base = wui_tk_time_now_ns();
    /* Pass 1: queue-done only for ID 2 and display-only (incomplete) for ID 3. */
    stub_past_batch b1 = {
        .result = VK_SUCCESS,
        .count = 2u,
        .items = {
            {
                .swapchain = target.sc.swapchain,
                .present_id = 2u,
                .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
                .domain_id = 7u,
                .stage_count = 1u,
                .stages = {{
                    .stage = VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT,
                    .time = base + UINT64_C(500000),
                }},
                .complete = VK_FALSE,
            },
            {
                .swapchain = target.sc.swapchain,
                .present_id = 3u,
                .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
                .domain_id = 7u,
                .stage_count = 1u,
                .stages = {{
                    .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                    .time = base + UINT64_C(3000000),
                }},
                .complete = VK_FALSE,
            },
        },
    };
    /* Pass 2: duplicate ID 3 with complete, display+complete for ID 2, dropped ID 1. */
    stub_past_batch b2 = {
        .result = VK_SUCCESS,
        .count = 3u,
        .items = {
            {
                .swapchain = target.sc.swapchain,
                .present_id = 3u,
                .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
                .domain_id = 7u,
                .stage_count = 1u,
                .stages = {{
                    .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                    .time = base + UINT64_C(9999999),
                }},
                .complete = VK_TRUE,
            },
            {
                .swapchain = target.sc.swapchain,
                .present_id = 2u,
                .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
                .domain_id = 7u,
                .stage_count = 1u,
                .stages = {{
                    .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                    .time = base + UINT64_C(2000000),
                }},
                .complete = VK_TRUE,
            },
            {
                .swapchain = target.sc.swapchain,
                .present_id = 1u,
                .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
                .domain_id = 7u,
                .stage_count = 0u,
                .complete = VK_TRUE,
            },
        },
    };
    /* Push b1 first to verify outstanding_timed stays 3 before reportComplete. */
    env_push_past(&env, &b1);
    wui_tk_vk_timing_collect_inline(&target);
    assert(log_count(&log) == 1u);
    assert(target.sc.outstanding_timed == 3u);

    /* Now push b2 and verify duplicate ID 3 is ignored, ID 2 preserves queue_done_ns, ID 1 discards. */
    env_push_past(&env, &b2);
    wui_tk_vk_timing_collect_inline(&target);
    assert(log_count(&log) == 3u);
    assert(target.sc.outstanding_timed == 0u);

    /* Multi-pass VK_INCOMPLETE drain: a single collect call must loop until VK_SUCCESS. */
    assert(wui_tk_vk_present(&target, 0u, 0u, 5u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(wui_tk_vk_present(&target, 1u, 1u, 6u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch inc1 = {
        .result = VK_INCOMPLETE,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 4u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = base + UINT64_C(4000000),
            }},
            .complete = VK_TRUE,
        }},
    };
    stub_past_batch inc2 = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 5u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = base + UINT64_C(5000000),
            }},
            .complete = VK_TRUE,
        }},
    };
    uint32_t past_before = atomic_load_explicit(&env.past_calls, memory_order_acquire);
    env_push_past(&env, &inc1);
    env_push_past(&env, &inc2);
    wui_tk_vk_timing_collect_inline(&target);
    assert(atomic_load_explicit(&env.past_calls, memory_order_acquire) == past_before + 2u);
    assert(log_count(&log) == 5u);
    assert(target.sc.outstanding_timed == 0u);
    wui_tk_gpu_present_report r3, r4;
    assert(log_get(&log, 3u, &r3) && log_get(&log, 4u, &r4));
    assert(r3.info.token == 4u && r3.info.presented_ns == base + UINT64_C(4000000));
    assert(r4.info.token == 5u && r4.info.presented_ns == base + UINT64_C(5000000));

    wui_tk_gpu_present_report r0, r1, r2;
    assert(log_get(&log, 0u, &r0) && log_get(&log, 1u, &r1) && log_get(&log, 2u, &r2));
    assert(r0.info.token == 3u && !r0.info.discarded);
    assert(r0.info.presented_ns == base + UINT64_C(3000000));
    assert((r0.info.flags & (WUI_TK_HOST_PRESENT_VSYNC | WUI_TK_HOST_PRESENT_FIXED_RATE)) ==
           (WUI_TK_HOST_PRESENT_VSYNC | WUI_TK_HOST_PRESENT_FIXED_RATE));
    assert(r0.info.refresh_ns == UINT32_C(20000000));

    assert(r1.info.token == 2u && !r1.info.discarded);
    assert(r1.info.presented_ns == base + UINT64_C(2000000));
    assert(r1.queue_done_ns == base + UINT64_C(500000));

    assert(r2.info.token == 1u && r2.info.discarded);
    assert(r2.info.presented_ns == 0u);
    assert((r2.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) == 0u);

    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        assert(atomic_load_explicit(&target.timing.ring[i].state, memory_order_acquire) ==
               WUI_TK_VK_TRACK_FREE);
    }

    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_timeout_hung_and_late_result_slot_accounting(void) {
    stub_env env;
    env_init(&env);
    env.wait2_result = VK_TIMEOUT;
    env.wait2_sleep_ms = 5u;

    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, true, 2u);
    target.timing.test_slice_ns = UINT64_C(5000000);
    target.timing.test_hung_bound_ns = UINT64_C(30000000);

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    /* Frame 1 hangs until hung bound B. */
    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_saw_id2 && env.present_last_id2 == 1u && env.present_saw_timing);
    assert(log_wait_count(&log, 1u, 1000u));

    wui_tk_gpu_present_report r0 = {0};
    assert(log_get(&log, 0u, &r0));
    assert(r0.info.token == 1u && r0.info.discarded);
    assert((r0.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);
    /* Slot counter must NOT be decremented by timeout. */
    wui_tk_vk_timing_lock_collect(&target);
    assert(target.sc.outstanding_timed == 1u);
    wui_tk_vk_timing_unlock_collect(&target);

    /* Frame 2 fills the 2nd timing slot; frame 3 must go untimed without rebuilding. */
    wui_tk_vk_timing_lock_collect(&target);
    target.timing.test_hung_bound_ns = UINT64_C(500000000);
    wui_tk_vk_timing_unlock_collect(&target);
    assert(wui_tk_vk_present(&target, 1u, 1u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_saw_id2 && env.present_last_id2 == 2u && env.present_saw_timing);
    assert(!target.needs_rebuild);

    assert(wui_tk_vk_present(&target, 2u, 2u, 4u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_saw_id2 && env.present_last_id2 == 3u);
    assert(!env.present_saw_timing);
    assert(!target.needs_rebuild);
    assert(log_count(&log) == 2u);
    wui_tk_gpu_present_report r1 = {0};
    assert(log_get(&log, 1u, &r1));
    assert(r1.info.token == 3u && r1.info.discarded);
    assert((r1.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);

    /* Late reportComplete for frame 1 must drop the duplicate report and free its timing slot. */
    stub_past_batch late = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 1u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = wui_tk_time_now_ns(),
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &late);
    wui_tk_vk_timing_collect_inline(&target);
    assert(log_count(&log) == 2u);
    wui_tk_vk_timing_lock_collect(&target);
    assert(target.sc.outstanding_timed == 1u);
    wui_tk_vk_timing_unlock_collect(&target);

    /* Frame 4 can attach timing again because slot 1 was freed. */
    assert(wui_tk_vk_present(&target, 0u, 0u, 5u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_saw_id2 && env.present_last_id2 == 4u && env.present_saw_timing);

    wui_tk_vk_timing_destroy(&target);
    assert(log_count(&log) == 4u);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_ring_full_untracked_no_rebuild(void) {
    stub_env env;
    env_init(&env);
    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, WUI_TK_VK_TIMING_RING_CAP);
    target.timing.waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    for (uint32_t i = 0u; i < WUI_TK_VK_TIMING_RING_CAP; i++) {
        assert(wui_tk_vk_present(&target, 0u, 0u, 2u + i, false, false, &hook) ==
               WUI_TK_VK_PRESENT_SHOWN);
        assert(env.present_saw_id2 && env.present_saw_timing);
    }
    assert(log_count(&log) == 0u);

    /* 33rd present finds the ring full: untimed, no rebuild, synchronous UNTRACKED report. */
    target.sc.timing_queue_size = WUI_TK_VK_TIMING_RING_CAP + 4u;
    assert(wui_tk_vk_present(&target, 0u, 0u, 100u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_saw_id2 && env.present_last_id2 == WUI_TK_VK_TIMING_RING_CAP + 1u);
    assert(!env.present_saw_timing);
    assert(!target.needs_rebuild);
    assert(log_count(&log) == 1u);
    wui_tk_gpu_present_report r = {0};
    assert(log_get(&log, 0u, &r));
    assert(r.info.token == WUI_TK_VK_TIMING_RING_CAP + 1u && r.info.discarded);
    assert((r.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);

    wui_tk_vk_timing_destroy(&target);
    assert(log_count(&log) == WUI_TK_VK_TIMING_RING_CAP + 1u);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_switch_to_newest_id_after_timeout(void) {
    stub_env env;
    env_init(&env);
    env.wait2_result = VK_TIMEOUT;
    env.wait2_block_until_release = true;

    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, true, 6u);
    target.timing.test_slice_ns = UINT64_C(6000000);
    target.timing.test_hung_bound_ns = UINT64_C(40000000);

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    while (!atomic_load_explicit(&env.wait2_in_call, memory_order_acquire)) {
        sleep_ms(1u);
    }
    assert(atomic_load_explicit(&env.wait2_last_id, memory_order_acquire) == 1u);

    /* Present frame 2 while waiter is blocked in slice for frame 1, then release slice as TIMEOUT. */
    assert(wui_tk_vk_present(&target, 1u, 1u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    env_lock(&env);
    env.wait2_block_until_release = false;
    env.wait2_sleep_ms = 5u;
    env_unlock(&env);
    atomic_store_explicit(&env.wait2_release, true, memory_order_release);

    uint64_t deadline = wui_tk_time_now_ns() + UINT64_C(1000000000);
    while (atomic_load_explicit(&env.wait2_last_id, memory_order_acquire) != 2u) {
        assert(wui_tk_time_now_ns() < deadline);
        sleep_ms(1u);
    }

    /* Let frame 1 hit B (40ms) while frame 2 stays alive; then deliver SHOWN for frame 2. */
    assert(log_wait_count(&log, 1u, 1000u));
    wui_tk_gpu_present_report r0 = {0};
    assert(log_get(&log, 0u, &r0));
    assert(r0.info.token == 1u && r0.info.discarded);
    assert((r0.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);

    /* Present frame 3 (fresh B), deliver SHOWN via wait2 SUCCESS. */
    wui_tk_vk_timing_lock_collect(&target);
    target.timing.test_hung_bound_ns = UINT64_C(500000000);
    wui_tk_vk_timing_unlock_collect(&target);
    assert(wui_tk_vk_present(&target, 2u, 2u, 4u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    uint64_t shown_t = wui_tk_time_now_ns();
    stub_past_batch ok_b = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 3u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = shown_t,
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &ok_b);
    env_lock(&env);
    env.wait2_result = VK_SUCCESS;
    env_unlock(&env);

    deadline = wui_tk_time_now_ns() + UINT64_C(1000000000);
    bool saw_shown_3 = false;
    while (!saw_shown_3 && wui_tk_time_now_ns() < deadline) {
        uint32_t n = log_count(&log);
        for (uint32_t i = 0u; i < n; i++) {
            wui_tk_gpu_present_report ri = {0};
            if (log_get(&log, i, &ri) && ri.info.token == 3u) {
                assert(!ri.info.discarded && ri.info.presented_ns == shown_t);
                saw_shown_3 = true;
                break;
            }
        }
        if (!saw_shown_3) {
            sleep_ms(1u);
        }
    }
    assert(saw_shown_3);

    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_present_and_wait_error_rows(void) {
    stub_env env;
    env_init(&env);
    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 6u);
    target.timing.waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    /* OUT_OF_DATE -> DISCARDED (not UNTRACKED), needs_rebuild. */
    env.next_present_result = VK_ERROR_OUT_OF_DATE_KHR;
    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) ==
           WUI_TK_VK_PRESENT_NOT_SHOWN);
    assert(target.needs_rebuild);
    assert(log_count(&log) == 1u);
    wui_tk_gpu_present_report r = {0};
    assert(log_get(&log, 0u, &r));
    assert(r.info.discarded && (r.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) == 0u);
    target.needs_rebuild = false;
    target.sc.outstanding_timed = 0u;

    /* SURFACE_LOST -> DISCARDED | UNTRACKED, surface_lost, needs_rebuild. */
    env.next_present_result = VK_ERROR_SURFACE_LOST_KHR;
    assert(wui_tk_vk_present(&target, 0u, 0u, 3u, false, false, &hook) ==
           WUI_TK_VK_PRESENT_NOT_SHOWN);
    assert(target.needs_rebuild && target.surface_lost);
    assert(log_count(&log) == 2u);
    assert(log_get(&log, 1u, &r));
    assert(r.info.discarded && (r.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);
    target.needs_rebuild = false;
    target.surface_lost = false;
    target.sc.outstanding_timed = 0u;

    /* PRESENT_TIMING_QUEUE_FULL -> DISCARDED | UNTRACKED, slot freed, needs_rebuild. */
    env.next_present_result = VK_ERROR_PRESENT_TIMING_QUEUE_FULL_EXT;
    assert(wui_tk_vk_present(&target, 0u, 0u, 4u, false, false, &hook) ==
           WUI_TK_VK_PRESENT_NOT_SHOWN);
    assert(target.needs_rebuild && target.sc.outstanding_timed == 0u);
    assert(log_count(&log) == 3u);
    assert(log_get(&log, 2u, &r));
    assert(r.info.discarded && (r.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);
    target.needs_rebuild = false;

    /* OUT_OF_HOST_MEMORY and OUT_OF_DEVICE_MEMORY -> DISCARDED | UNTRACKED, slot freed. */
    env.next_present_result = VK_ERROR_OUT_OF_HOST_MEMORY;
    assert(wui_tk_vk_present(&target, 0u, 0u, 5u, false, false, &hook) ==
           WUI_TK_VK_PRESENT_NOT_SHOWN);
    assert(target.sc.outstanding_timed == 0u);
    assert(log_get(&log, 3u, &r));
    assert(r.info.discarded && (r.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);

    env.next_present_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    assert(wui_tk_vk_present(&target, 0u, 0u, 6u, false, false, &hook) ==
           WUI_TK_VK_PRESENT_NOT_SHOWN);
    assert(target.sc.outstanding_timed == 0u);
    assert(log_get(&log, 4u, &r));
    assert(r.info.discarded && (r.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);

    /* DEVICE_LOST resolves the failing present AND every earlier pending entry of the target. */
    assert(wui_tk_vk_present(&target, 0u, 0u, 7u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(log_count(&log) == 5u);
    env.next_present_result = VK_ERROR_DEVICE_LOST;
    assert(wui_tk_vk_present(&target, 1u, 1u, 8u, false, false, &hook) ==
           WUI_TK_VK_PRESENT_NOT_SHOWN);
    assert(atomic_load_explicit(&ctx.device_lost, memory_order_acquire));
    assert(log_count(&log) == 7u);
    wui_tk_gpu_present_report r5, r6;
    assert(log_get(&log, 5u, &r5) && log_get(&log, 6u, &r6));
    assert(r5.info.discarded && (r5.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);
    assert(r6.info.discarded && (r6.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);
    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);

    /* Waiter OUT_OF_DATE / SURFACE_LOST / DEVICE_LOST paths. */
    VkResult wait_errs[3] = {
        VK_ERROR_OUT_OF_DATE_KHR,
        VK_ERROR_SURFACE_LOST_KHR,
        VK_ERROR_DEVICE_LOST,
    };
    for (uint32_t k = 0u; k < 3u; k++) {
        env_init(&env);
        env.wait2_result = wait_errs[k];
        setup_target(&ctx, &target, true, 6u);
        log_init(&log);
        hc = (hook_ctx){ .log = &log, .track = true };
        hook = (wui_tk_gpu_present_hook){ test_prepare, test_report, &hc };

        assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) ==
               WUI_TK_VK_PRESENT_SHOWN);
        assert(log_wait_count(&log, 1u, 1000u));
        assert(log_get(&log, 0u, &r));
        assert(r.info.discarded && (r.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);
        if (wait_errs[k] == VK_ERROR_DEVICE_LOST) {
            assert(atomic_load_explicit(&ctx.device_lost, memory_order_acquire));
        }
        wui_tk_vk_timing_destroy(&target);
        log_destroy(&log);
        env_destroy(&env);
    }
}

static void test_detach_without_waiting_and_u5b_grace_collection(void) {
    stub_env env;
    env_init(&env);
    env.wait2_result = VK_TIMEOUT;
    env.wait2_block_until_release = true;

    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, true, 6u);
    target.timing.test_slice_ns = UINT64_C(80000000);
    target.timing.test_hung_bound_ns = UINT64_C(400000000);

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    VkSwapchainKHR sc1 = target.sc.swapchain;
    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    while (!atomic_load_explicit(&env.wait2_in_call, memory_order_acquire)) {
        sleep_ms(1u);
    }
    assert(wui_tk_vk_timing_chain_is_busy(&target, 1u));

    /* Recreate swapchain while waiter is blocked inside vkWaitForPresent2KHR(sc1). */
    target.needs_rebuild = true;
    uint64_t t0 = wui_tk_time_now_ns();
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    uint64_t elapsed_ms = (wui_tk_time_now_ns() - t0) / UINT64_C(1000000);
    assert(elapsed_ms < 40u); /* Detached without waiting for the blocked waiter slice. */
    assert(!atomic_load_explicit(&env.past_called_during_create, memory_order_acquire));
    assert(target.sc.swapchain != sc1 && target.sc.generation == 2u);
    assert(target.retire_count == 1u && target.retired[0].swapchain == sc1);
    /* U5=b: frame 1 stays pending for grace collection; sc1 is not destroyed yet. */
    assert(log_count(&log) == 0u);
    assert(env.destroyed_sc_count == 0u);

    /* Grace collection delivers SHOWN for frame 1 on retired sc1. */
    uint64_t shown_t = wui_tk_time_now_ns();
    stub_past_batch grace = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = sc1,
            .present_id = 1u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = shown_t,
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &grace);
    wui_tk_vk_target_retire_pass(&target);
    assert(log_count(&log) == 1u);
    wui_tk_gpu_present_report r0 = {0};
    assert(log_get(&log, 0u, &r0));
    assert(r0.info.token == 1u && !r0.info.discarded && r0.info.presented_ns == shown_t);

    /* Waiter is still in vkWaitForPresent2KHR(sc1), so retire_pass must NOT destroy sc1 yet. */
    assert(target.retire_count == 1u);
    assert(env.destroyed_sc_count == 0u);

    /* Release waiter; once busy_chain clears, retire_pass destroys sc1 safely. */
    atomic_store_explicit(&env.wait2_release, true, memory_order_release);
    uint64_t deadline = wui_tk_time_now_ns() + UINT64_C(1000000000);
    while (wui_tk_vk_timing_chain_is_busy(&target, 1u)) {
        assert(wui_tk_time_now_ns() < deadline);
        sleep_ms(1u);
    }
    wui_tk_vk_target_retire_pass(&target);
    assert(target.retire_count == 0u);
    assert(env.destroyed_sc_count == 1u && env.destroyed_scs[0] == sc1);
    assert(!env.destroyed_while_wait2_busy);

    /* Subcase 7b: retired chain entry expires at hung bound B and then retires. */
    wui_tk_vk_timing_lock_collect(&target);
    target.timing.test_hung_bound_ns = UINT64_C(25000000);
    wui_tk_vk_timing_unlock_collect(&target);
    env_lock(&env);
    env.wait2_block_until_release = false;
    env.wait2_sleep_ms = 5u;
    env_unlock(&env);
    VkSwapchainKHR sc2 = target.sc.swapchain;
    assert(wui_tk_vk_present(&target, 0u, 0u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    target.needs_rebuild = true;
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    assert(target.retire_count == 1u && target.retired[0].swapchain == sc2);
    assert(log_wait_count(&log, 2u, 1000u));
    wui_tk_gpu_present_report r1 = {0};
    assert(log_get(&log, 1u, &r1));
    assert(r1.info.token == 2u && r1.info.discarded);
    assert((r1.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);
    wui_tk_vk_target_retire_pass(&target);
    assert(target.retire_count == 0u);

    wui_tk_vk_timing_stop_and_flush(&target);
    wui_tk_vk_target_destroy_swapchain(&target);
    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

#ifdef _WIN32
static DWORD WINAPI delayed_wait2_release_main(LPVOID arg) {
#else
static void *delayed_wait2_release_main(void *arg) {
#endif
    stub_env *env = (stub_env *)arg;
    sleep_ms(15u);
    atomic_store_explicit(&env->wait2_release, true, memory_order_release);
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

static void test_retire_list_eviction_waits_for_busy_chain(void) {
    stub_env env;
    env_init(&env);
    env.wait2_result = VK_TIMEOUT;
    env.wait2_block_until_release = true;

    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, true, 6u);
    target.timing.test_slice_ns = UINT64_C(80000000);
    target.timing.test_hung_bound_ns = UINT64_C(500000000);

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    /* Block waiter on sc1, then retire WUI_TK_VK_RETIRE_MAX swapchains with pending entries. */
    VkSwapchainKHR sc1 = target.sc.swapchain;
    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    while (!atomic_load_explicit(&env.wait2_in_call, memory_order_acquire)) {
        sleep_ms(1u);
    }

    for (uint32_t i = 0u; i < WUI_TK_VK_RETIRE_MAX; i++) {
        target.needs_rebuild = true;
        assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
        if (i + 1u < WUI_TK_VK_RETIRE_MAX) {
            assert(wui_tk_vk_present(&target, 0u, 0u, 3u + i, false, false, &hook) ==
                   WUI_TK_VK_PRESENT_SHOWN);
        }
    }
    assert(target.retire_count == WUI_TK_VK_RETIRE_MAX);
    assert(target.retired[0].swapchain == sc1);
    assert(env.destroyed_sc_count == 0u);

    /* Trigger a 5th rebuild while sc1 is still busy in wait2; a helper releases wait2 after 15ms. */
#ifdef _WIN32
    HANDLE rel_th = CreateThread(NULL, 0, delayed_wait2_release_main, &env, 0, NULL);
    assert(rel_th != NULL);
#else
    pthread_t rel_th;
    assert(pthread_create(&rel_th, NULL, delayed_wait2_release_main, &env) == 0);
#endif
    target.needs_rebuild = true;
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
#ifdef _WIN32
    assert(WaitForSingleObject(rel_th, INFINITE) == WAIT_OBJECT_0);
    (void)CloseHandle(rel_th);
#else
    assert(pthread_join(rel_th, NULL) == 0);
#endif
    assert(!env.destroyed_while_wait2_busy);
    assert(env.destroyed_sc_count >= 1u && env.destroyed_scs[0] == sc1);
    assert(log_count(&log) >= 1u);

    wui_tk_vk_timing_stop_and_flush(&target);
    wui_tk_vk_target_destroy_swapchain(&target);
    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_target_destroy_joins_within_slice(void) {
    stub_env env;
    env_init(&env);
    env.wait2_result = VK_TIMEOUT;
    env.wait2_sleep_uses_timeout = true;

    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, true, 6u);
    target.timing.test_slice_ns = UINT64_C(20000000);
    target.timing.test_hung_bound_ns = UINT64_C(1000000000);

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    while (!atomic_load_explicit(&env.wait2_in_call, memory_order_acquire)) {
        sleep_ms(1u);
    }

    uint64_t t0 = wui_tk_time_now_ns();
    wui_tk_vk_timing_stop_and_flush(&target);
    uint64_t elapsed_ms = (wui_tk_time_now_ns() - t0) / UINT64_C(1000000);
    assert(elapsed_ms < 250u); /* Bounded by slice S (20ms), far below hung bound B (1s). */
    assert(!target.timing.waiter_started);
    assert(log_count(&log) == 1u);
    wui_tk_gpu_present_report r = {0};
    assert(log_get(&log, 0u, &r));
    assert(r.info.token == 1u && r.info.discarded);
    assert((r.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);

    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_received_ns_refresh_hint_and_counters(void) {
    stub_env env;
    env_init(&env);
    env.timing_props_result = VK_NOT_READY;
    env.timing_refresh_duration = 0u;
    env.timing_refresh_interval = 0u;
    env.wait2_result = VK_SUCCESS;
    env.wait2_sleep_ms = 8u;

    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, true, 6u);
    assert(!target.sc.has_timing_props);
    uint32_t props_calls_before = atomic_load_explicit(&env.timing_props_calls, memory_order_acquire);

    report_log log;
    log_init(&log);
    hook_ctx hc = {
        .log = &log,
        .track = true,
        .refresh_hint_ns = UINT64_C(16666667),
    };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    uint64_t shown1 = wui_tk_time_now_ns();
    stub_past_batch b1 = {
        .result = VK_SUCCESS,
        .timing_props_counter = 1u,
        .time_domains_counter = 0u,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 1u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = shown1,
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b1);
    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(log_wait_count(&log, 1u, 1000u));

    uint64_t wait_ret_ns = atomic_load_explicit(&env.wait2_last_return_ns, memory_order_acquire);
    wui_tk_gpu_present_report r0 = {0};
    assert(log_get(&log, 0u, &r0));
    assert(!r0.info.discarded);
    assert(r0.info.refresh_ns == UINT32_C(16666667));
    assert((r0.info.flags & (WUI_TK_HOST_PRESENT_FIXED_RATE |
                             WUI_TK_HOST_PRESENT_VARIABLE_RATE)) == 0u);
    assert(r0.info.received_ns >= wait_ret_ns);
    assert(r0.info.received_ns - wait_ret_ns < UINT64_C(20000000));
    assert(atomic_load_explicit(&target.timing.timing_props_dirty, memory_order_acquire));

    /* Driver now provides VRR timing properties; UI thread re-queries at frame start. */
    env_lock(&env);
    env.timing_props_result = VK_SUCCESS;
    env.timing_refresh_duration = UINT64_C(20000000);
    env.timing_refresh_interval = UINT64_MAX;
    env.timing_props_counter = 1u;
    env_unlock(&env);

    wui_tk_vk_timing_frame_start(&target);
    assert(atomic_load_explicit(&env.timing_props_calls, memory_order_acquire) ==
           props_calls_before + 1u);
    assert(target.sc.has_timing_props);
    assert(target.sc.refresh_duration_ns == UINT64_C(20000000));

    uint64_t shown2 = wui_tk_time_now_ns();
    stub_past_batch b2 = {
        .result = VK_SUCCESS,
        .timing_props_counter = 1u,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 2u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = shown2,
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b2);
    assert(wui_tk_vk_present(&target, 1u, 1u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(log_wait_count(&log, 2u, 1000u));

    wui_tk_gpu_present_report r1 = {0};
    assert(log_get(&log, 1u, &r1));
    assert(!r1.info.discarded);
    assert(r1.info.refresh_ns == UINT32_C(20000000));
    assert((r1.info.flags & WUI_TK_HOST_PRESENT_VARIABLE_RATE) != 0u);
    assert((r1.info.flags & WUI_TK_HOST_PRESENT_FIXED_RATE) == 0u);

    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

typedef struct seqlock_stress_arg {
    wui_tk_vk_cal_seqlock *sl;
    atomic_bool stop;
} seqlock_stress_arg;

#ifdef _WIN32
static DWORD WINAPI seqlock_writer_main(LPVOID arg) {
#else
static void *seqlock_writer_main(void *arg) {
#endif
    seqlock_stress_arg *sa = (seqlock_stress_arg *)arg;
    for (uint64_t k = 1u; k <= 20000u; k++) {
        wui_tk_vk_cal_snapshot snap = {
            .offset_ns = (int64_t)(k * 1000u),
            .max_deviation_ns = k,
            .domain = VK_TIME_DOMAIN_SWAPCHAIN_LOCAL_EXT,
            .domain_id = k,
            .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
            .time_domains_counter = k / 10u,
            .valid = true,
        };
        wui_tk_vk_cal_publish(sa->sl, &snap);
    }
    atomic_store_explicit(&sa->stop, true, memory_order_release);
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

static void test_calibration_offsets_deviation_and_seqlock(void) {
    stub_env env;
    env_init(&env);
    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 6u);
    target.timing.waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    /* 10a + 10b: PRESENT_STAGE_LOCAL with 3 samples (dev 200us, 80us, 120us -> picks 80us). */
    env.cal_samples[0] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1000500000),
        .max_deviation = UINT64_C(200000), .result = VK_SUCCESS,
    };
    env.cal_samples[1] = (stub_cal_sample){
        .ts_other = UINT64_C(2000000000), .ts_host = UINT64_C(2000250000), /* offset +250us */
        .max_deviation = UINT64_C(80000), .result = VK_SUCCESS,
    };
    env.cal_samples[2] = (stub_cal_sample){
        .ts_other = UINT64_C(3000000000), .ts_host = UINT64_C(3000900000),
        .max_deviation = UINT64_C(120000), .result = VK_SUCCESS,
    };
    env.cal_sample_count = 3u;
    env.cal_sample_idx = 0u;

    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b1 = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 1u,
            .domain = VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT,
            .domain_id = 42u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = UINT64_C(5000000000),
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b1);
    wui_tk_vk_timing_collect_inline(&target);

    assert(env.cal_calls == 3u);
    assert(env.cal_last_domain == VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT);
    assert(env.cal_last_had_sc_info);
    assert(env.cal_last_sc == target.sc.swapchain);
    assert(env.cal_last_stage == VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT);
    assert(env.cal_last_domain_id == 42u);

    wui_tk_gpu_present_report r0 = {0};
    assert(log_get(&log, 0u, &r0));
    assert(!r0.info.discarded);
    assert(r0.info.presented_ns == UINT64_C(5000250000));
    assert((r0.info.flags & WUI_TK_HOST_PRESENT_VSYNC) != 0u);
    assert((r0.info.flags & WUI_TK_HOST_PRESENT_ESTIMATED) == 0u);

    wui_tk_vk_cal_snapshot snap = {0};
    assert(wui_tk_vk_cal_read(&target.timing.cal_seqlock, &snap));
    assert(snap.offset_ns == 250000 && snap.max_deviation_ns == 80000u && snap.domain_id == 42u);

    /* 10c: SWAPCHAIN_LOCAL with dev <= 50us stops at 1 sample, presentStage == 0. */
    env.cal_calls = 0u;
    env.cal_samples[0] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(999900000), /* offset -100us */
        .max_deviation = UINT64_C(20000), .result = VK_SUCCESS,
    };
    env.cal_sample_count = 1u;
    env.cal_sample_idx = 0u;

    assert(wui_tk_vk_present(&target, 1u, 1u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b2 = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 2u,
            .domain = VK_TIME_DOMAIN_SWAPCHAIN_LOCAL_EXT,
            .domain_id = 9u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = UINT64_C(6000000000),
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b2);
    wui_tk_vk_timing_collect_inline(&target);

    assert(env.cal_calls == 1u);
    assert(env.cal_last_had_sc_info && env.cal_last_stage == 0u && env.cal_last_domain_id == 9u);
    wui_tk_gpu_present_report r1 = {0};
    assert(log_get(&log, 1u, &r1));
    assert(r1.info.presented_ns == UINT64_C(5999900000));

    /* 10d: CLOCK_MONOTONIC_RAW (pNext == NULL) with dev > 1ms sets ESTIMATED and clears VSYNC,
     * and timeDomainsCounter bump invalidates seqlock and triggers UI re-query. */
    env.cal_calls = 0u;
    for (uint32_t i = 0u; i < 3u; i++) {
        env.cal_samples[i] = (stub_cal_sample){
            .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1000050000),
            .max_deviation = UINT64_C(2000000), .result = VK_SUCCESS,
        };
    }
    env.cal_sample_count = 3u;
    env.cal_sample_idx = 0u;
    uint32_t dom_calls_before = atomic_load_explicit(&env.domain_calls, memory_order_acquire);

    assert(wui_tk_vk_present(&target, 2u, 2u, 4u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b3 = {
        .result = VK_SUCCESS,
        .time_domains_counter = 2u,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 3u,
            .domain = VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_KHR,
            .domain_id = 0u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = UINT64_C(7000000000),
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b3);
    wui_tk_vk_timing_collect_inline(&target);

    assert(env.cal_calls == 3u);
    assert(env.cal_last_domain == VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_KHR);
    assert(!env.cal_last_had_sc_info);
    wui_tk_gpu_present_report r2 = {0};
    assert(log_get(&log, 2u, &r2));
    assert(!r2.info.discarded && r2.info.presented_ns == UINT64_C(7000050000));
    assert((r2.info.flags & WUI_TK_HOST_PRESENT_ESTIMATED) != 0u);
    assert((r2.info.flags & WUI_TK_HOST_PRESENT_VSYNC) == 0u);
    assert(atomic_load_explicit(&target.timing.time_domains_dirty, memory_order_acquire));
    /* Calibration in the same batch as a timeDomainsCounter bump must not re-publish valid. */
    assert(!wui_tk_vk_cal_read(&target.timing.cal_seqlock, &snap));

    /* UI-thread frame start re-queries time domains and leaves cal_seqlock invalidated. */
    env.domains_counter = 2u;
    wui_tk_vk_timing_frame_start(&target);
    assert(atomic_load_explicit(&env.domain_calls, memory_order_acquire) > dom_calls_before);
    assert(!atomic_load_explicit(&target.timing.time_domains_dirty, memory_order_acquire));
    assert(!wui_tk_vk_cal_read(&target.timing.cal_seqlock, &snap));

    /* 10e: Concurrent writer thread stress on seqlock (zero torn reads under TSan). */
    seqlock_stress_arg sa = { .sl = &target.timing.cal_seqlock };
    atomic_init(&sa.stop, false);
#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, seqlock_writer_main, &sa, 0, NULL);
    assert(th != NULL);
#else
    pthread_t th;
    assert(pthread_create(&th, NULL, seqlock_writer_main, &sa) == 0);
#endif
    uint64_t reads = 0u;
    while (!atomic_load_explicit(&sa.stop, memory_order_acquire)) {
        wui_tk_vk_cal_snapshot s = {0};
        if (wui_tk_vk_cal_read(&target.timing.cal_seqlock, &s)) {
            if (s.domain == VK_TIME_DOMAIN_SWAPCHAIN_LOCAL_EXT && s.domain_id > 0u) {
                assert(s.offset_ns == (int64_t)(s.domain_id * 1000u));
                assert(s.max_deviation_ns == s.domain_id);
                assert(s.time_domains_counter == s.domain_id / 10u);
                reads++;
            }
        }
    }
#ifdef _WIN32
    assert(WaitForSingleObject(th, INFINITE) == WAIT_OBJECT_0);
    (void)CloseHandle(th);
#else
    assert(pthread_join(th, NULL) == 0);
#endif
    wui_tk_vk_cal_snapshot final_s = {0};
    assert(wui_tk_vk_cal_read(&target.timing.cal_seqlock, &final_s));
    assert(final_s.domain_id == 20000u && final_s.offset_ns == 20000000);
    (void)reads;

    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_fallback_collector_without_present_wait2(void) {
    stub_env env;
    env_init(&env);
    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 6u);
    target.timing.test_slice_ns = UINT64_C(10000000);      /* r = 5ms */
    target.timing.test_hung_bound_ns = UINT64_C(40000000); /* B = 40ms */

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    /* Frame 1 completes on fallback timed sleep without ever calling WaitForPresent2KHR. */
    uint64_t shown_t = wui_tk_time_now_ns();
    stub_past_batch b1 = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 1u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = shown_t,
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b1);
    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(log_wait_count(&log, 1u, 1000u));
    assert(atomic_load_explicit(&env.wait2_calls, memory_order_acquire) == 0u);
    wui_tk_gpu_present_report r0 = {0};
    assert(log_get(&log, 0u, &r0));
    assert(r0.info.token == 1u && !r0.info.discarded && r0.info.presented_ns == shown_t);

    /* Frame 2 never produces a timing result; fallback expires it at hung bound B. */
    assert(wui_tk_vk_present(&target, 1u, 1u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(log_wait_count(&log, 2u, 1000u));
    assert(atomic_load_explicit(&env.wait2_calls, memory_order_acquire) == 0u);
    wui_tk_gpu_present_report r1 = {0};
    assert(log_get(&log, 1u, &r1));
    assert(r1.info.token == 2u && r1.info.discarded);
    assert((r1.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);

    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_wait2_out_of_date_after_detach_preserves_u5b_grace(void) {
    stub_env env;
    env_init(&env);
    env.wait2_result = VK_ERROR_OUT_OF_DATE_KHR;
    env.wait2_block_until_release = true;

    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, true, 6u);
    target.timing.test_slice_ns = UINT64_C(80000000);
    target.timing.test_hung_bound_ns = UINT64_C(400000000);

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    VkSwapchainKHR sc1 = target.sc.swapchain;
    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    while (!atomic_load_explicit(&env.wait2_in_call, memory_order_acquire)) {
        sleep_ms(1u);
    }

    /* Detach and retire sc1 under U5=b while wait2 is in flight, then let wait2 return
     * VK_ERROR_OUT_OF_DATE_KHR. The retired entry must stay alive for grace collection. */
    target.needs_rebuild = true;
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    assert(target.retire_count == 1u && target.retired[0].swapchain == sc1);
    atomic_store_explicit(&env.wait2_release, true, memory_order_release);

    uint64_t deadline = wui_tk_time_now_ns() + UINT64_C(1000000000);
    while (wui_tk_vk_timing_chain_is_busy(&target, 1u)) {
        assert(wui_tk_time_now_ns() < deadline);
        sleep_ms(1u);
    }
    assert(log_count(&log) == 0u);
    assert(target.retire_count == 1u);

    /* Grace collection then resolves the retired entry as SHOWN and retires sc1. */
    uint64_t shown_t = wui_tk_time_now_ns();
    stub_past_batch grace = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = sc1,
            .present_id = 1u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = shown_t,
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &grace);
    wui_tk_vk_target_retire_pass(&target);
    assert(log_count(&log) == 1u);
    wui_tk_gpu_present_report r0 = {0};
    assert(log_get(&log, 0u, &r0));
    assert(r0.info.token == 1u && !r0.info.discarded && r0.info.presented_ns == shown_t);
    assert(target.retire_count == 0u);

    wui_tk_vk_timing_stop_and_flush(&target);
    wui_tk_vk_target_destroy_swapchain(&target);
    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_submitting_resolves_on_concurrent_loss(void) {
    VkResult faults[2] = { VK_ERROR_OUT_OF_DATE_KHR, VK_ERROR_DEVICE_LOST };
    for (uint32_t k = 0u; k < 2u; k++) {
        stub_env env;
        env_init(&env);
        wui_tk_gpu_context ctx;
        wui_tk_gpu_target target;
        setup_target(&ctx, &target, false, 6u);
        target.timing.waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;

        report_log log;
        log_init(&log);
        hook_ctx hc = { .log = &log, .track = true };
        wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };
        wui_tk_gpu_present_request req = {
            .flags = WUI_TK_GPU_PRESENT_TRACK,
            .token = 77u + k,
            .cookie = (void *)(uintptr_t)(0x7000u + k),
            .frame_start_ns = wui_tk_time_now_ns(),
        };

        bool attach = false;
        int32_t idx = wui_tk_vk_timing_begin_present(
            &target, 1u, WUI_TK_VK_MODE_FIFO, &hook, &req, 0u, &attach);
        assert(idx >= 0 && attach);

        /* Concurrent collector hits OUT_OF_DATE or DEVICE_LOST while slot is in SUBMITTING. */
        stub_past_batch err_b = { .result = faults[k], .count = 0u };
        env_push_past(&env, &err_b);
        wui_tk_vk_timing_collect_inline(&target);
        assert(log_count(&log) == 0u);
        assert(target.sc.timing_retired_failed);
        if (faults[k] == VK_ERROR_DEVICE_LOST) {
            assert(atomic_load_explicit(&ctx.device_lost, memory_order_acquire));
        }

        /* finish_present must resolve SUBMITTING immediately instead of stranding in PENDING. */
        uint64_t submit_ns = wui_tk_time_now_ns();
        wui_tk_vk_timing_finish_present(&target, idx, 1u, VK_SUCCESS, submit_ns, &hook, &req, 0u);
        assert(log_count(&log) == 1u);
        wui_tk_gpu_present_report r = {0};
        assert(log_get(&log, 0u, &r));
        assert(r.info.token == req.token && r.info.discarded);
        assert((r.info.flags & WUI_TK_HOST_PRESENT_UNTRACKED) != 0u);
        assert(atomic_load_explicit(&target.timing.ring[idx].state, memory_order_acquire) !=
               WUI_TK_VK_TRACK_PENDING);

        wui_tk_vk_timing_destroy(&target);
        log_destroy(&log);
        env_destroy(&env);
    }
}

static void test_target_encoding_and_qpc(void) {
    /* Inverse QPC conversion exactness, zero guards, and overflow guard. */
    assert(wui_tk_vk_ns_to_qpc(0u, UINT64_C(10000000)) == 0u);
    assert(wui_tk_vk_ns_to_qpc(UINT64_C(1000000000), 0u) == 0u);
    assert(wui_tk_vk_ns_to_qpc(UINT64_C(1234567890), UINT64_C(10000000)) == UINT64_C(12345678));
    assert(wui_tk_vk_ns_to_qpc(UINT64_C(20000000), UINT64_C(24000000)) == UINT64_C(480000));
    assert(wui_tk_vk_ns_to_qpc(UINT64_MAX, UINT64_C(2000000000)) == 0u);

    stub_env env;
    env_init(&env);
    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 6u);
    target.sc.timing_abs = true;

    wui_tk_gpu_present_request req = {
        .target_ns = UINT64_C(5000000000),
        .flags = WUI_TK_GPU_PRESENT_TRACK | WUI_TK_GPU_PRESENT_NEAREST,
    };
    uint64_t ttime = 0u;
    VkPresentTimingInfoFlagsEXT tflags = 0u;

    /* Native host time domain encodes directly without calibration. */
    assert(wui_tk_vk_timing_encode_target(&target, &req, &ttime, &tflags));
    assert(ttime == req.target_ns);
    assert(tflags == VK_PRESENT_TIMING_INFO_PRESENT_AT_NEAREST_REFRESH_CYCLE_BIT_EXT);

    req.flags = WUI_TK_GPU_PRESENT_TRACK;
    assert(wui_tk_vk_timing_encode_target(&target, &req, &ttime, &tflags));
    assert(ttime == req.target_ns && tflags == 0u);

    /* Local domain requires valid calibration matching counter, domain, id, and stage. */
    target.sc.target_domain = VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT;
    target.sc.target_domain_id = 42u;
    target.sc.target_domain_stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT;
    target.sc.time_domains_counter = 5u;
    assert(!wui_tk_vk_timing_encode_target(&target, &req, &ttime, &tflags));
    assert(ttime == 0u && tflags == 0u);

    wui_tk_vk_cal_snapshot cal = {
        .offset_ns = INT64_C(1000000000),
        .domain = VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT,
        .domain_id = 42u,
        .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
        .time_domains_counter = 5u,
        .valid = true,
    };
    wui_tk_vk_cal_publish(&target.timing.cal_seqlock, &cal);
    req.flags = WUI_TK_GPU_PRESENT_TRACK | WUI_TK_GPU_PRESENT_NEAREST;
    assert(wui_tk_vk_timing_encode_target(&target, &req, &ttime, &tflags));
    assert(ttime == UINT64_C(4000000000));
    assert(tflags == VK_PRESENT_TIMING_INFO_PRESENT_AT_NEAREST_REFRESH_CYCLE_BIT_EXT);

    /* Underflow guard: target_ns <= positive offset omits target. */
    req.target_ns = UINT64_C(1000000000);
    assert(!wui_tk_vk_timing_encode_target(&target, &req, &ttime, &tflags));
    assert(ttime == 0u && tflags == 0u);

    /* Negative offset adds |offset| and guards overflow. */
    cal.offset_ns = -INT64_C(250000000);
    wui_tk_vk_cal_publish(&target.timing.cal_seqlock, &cal);
    req.target_ns = UINT64_C(5000000000);
    assert(wui_tk_vk_timing_encode_target(&target, &req, &ttime, &tflags));
    assert(ttime == UINT64_C(5250000000));
    req.target_ns = UINT64_MAX - UINT64_C(100);
    assert(!wui_tk_vk_timing_encode_target(&target, &req, &ttime, &tflags));

    /* Stale time_domains_counter or time_domains_dirty omits target. */
    req.target_ns = UINT64_C(5000000000);
    target.sc.time_domains_counter = 6u;
    assert(!wui_tk_vk_timing_encode_target(&target, &req, &ttime, &tflags));
    target.sc.time_domains_counter = 5u;
    atomic_store_explicit(&target.timing.time_domains_dirty, true, memory_order_release);
    assert(!wui_tk_vk_timing_encode_target(&target, &req, &ttime, &tflags));
    atomic_store_explicit(&target.timing.time_domains_dirty, false, memory_order_release);

    /* Unsupported device-tick domain omits target. */
    target.sc.target_domain = VK_TIME_DOMAIN_DEVICE_KHR;
    assert(!wui_tk_vk_timing_encode_target(&target, &req, &ttime, &tflags));

    wui_tk_vk_timing_destroy(&target);
    env_destroy(&env);
}

static void test_mailbox_fifo_switch_and_flr_targets(void) {
    stub_env env;
    env_init(&env);
    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 6u);
    target.timing.waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;
    target.sc.timing_abs = true;
    target.sc.mode_plan = (wui_tk_vk_mode_plan){
        .create_mode = WUI_TK_VK_MODE_MAILBOX,
        .switchable = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX) |
                      WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO) |
                      WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE),
        .untargeted = WUI_TK_VK_MODE_MAILBOX,
        .targeted = WUI_TK_VK_MODE_FIFO,
        .unpaced = WUI_TK_VK_MODE_IMMEDIATE,
    };
    target.sc.current_mode = WUI_TK_VK_MODE_MAILBOX;

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    /* 1. Untargeted synced present uses MAILBOX and advertises CAP_TARGET. */
    hc.req_target_ns = 0u;
    hc.req_extra_flags = 0u;
    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert((hc.last_caps & WUI_TK_GPU_PRESENT_CAP_TARGET) != 0u);
    assert(env.present_saw_mode && env.present_last_mode == VK_PRESENT_MODE_MAILBOX_KHR);
    assert(env.present_saw_timing && env.present_last_timing.targetTime == 0u &&
           env.present_last_timing.flags == 0u);
    assert(target.sc.current_mode == WUI_TK_VK_MODE_MAILBOX);

    /* 2. First targeted present switches MAILBOX -> FIFO and MUST omit targetTime on the
     * switching present (VUID-VkPresentTimingsInfoEXT-pSwapchains-12235) while still echoing
     * planned target_ns in the tracked report. */
    uint64_t t1 = wui_tk_time_now_ns() + UINT64_C(20000000);
    hc.req_target_ns = t1;
    hc.req_extra_flags = WUI_TK_GPU_PRESENT_NEAREST;
    assert(wui_tk_vk_present(&target, 1u, 1u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_saw_mode && env.present_last_mode == VK_PRESENT_MODE_FIFO_KHR);
    assert(env.present_saw_timing && env.present_last_timing.targetTime == 0u &&
           env.present_last_timing.flags == 0u);
    assert(target.sc.current_mode == WUI_TK_VK_MODE_FIFO);

    /* 3. Second targeted present is already in FIFO, so it applies targetTime + NEAREST. */
    uint64_t t2 = t1 + UINT64_C(20000000);
    hc.req_target_ns = t2;
    hc.req_extra_flags = WUI_TK_GPU_PRESENT_NEAREST;
    assert(wui_tk_vk_present(&target, 2u, 2u, 4u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_saw_mode && env.present_last_mode == VK_PRESENT_MODE_FIFO_KHR);
    assert(env.present_saw_timing && env.present_last_timing.targetTime == t2 &&
           env.present_last_timing.flags ==
               VK_PRESENT_TIMING_INFO_PRESENT_AT_NEAREST_REFRESH_CYCLE_BIT_EXT);

    /* 4. Unpaced / resize transaction clears CAP_TARGET, switches to IMMEDIATE, omits target. */
    assert(wui_tk_vk_present(&target, 0u, 0u, 5u, false, true, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert((hc.last_caps & WUI_TK_GPU_PRESENT_CAP_TARGET) == 0u);
    assert(env.present_saw_mode && env.present_last_mode == VK_PRESENT_MODE_IMMEDIATE_KHR);
    assert(env.present_saw_timing && env.present_last_timing.targetTime == 0u &&
           env.present_last_timing.flags == 0u);

    /* Deliver result for present 2 (the switching present) and verify report echoes t1. */
    stub_past_batch b = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 2u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = t1,
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b);
    wui_tk_vk_timing_collect_inline(&target);
    assert(log_count(&log) == 1u);
    wui_tk_gpu_present_report r = {0};
    assert(log_get(&log, 0u, &r));
    assert(r.target_ns == t1 && !r.info.discarded);

    /* 5. FIFO_LATEST_READY accepts targetTime on the very first targeted present. */
    target.sc.mode_plan = (wui_tk_vk_mode_plan){
        .create_mode = WUI_TK_VK_MODE_FIFO_LATEST_READY,
        .switchable = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_LATEST_READY) |
                      WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE),
        .untargeted = WUI_TK_VK_MODE_FIFO_LATEST_READY,
        .targeted = WUI_TK_VK_MODE_FIFO_LATEST_READY,
        .unpaced = WUI_TK_VK_MODE_IMMEDIATE,
    };
    target.sc.current_mode = WUI_TK_VK_MODE_FIFO_LATEST_READY;
    uint64_t t3 = t2 + UINT64_C(20000000);
    hc.req_target_ns = t3;
    hc.req_extra_flags = WUI_TK_GPU_PRESENT_NEAREST;
    assert(wui_tk_vk_present(&target, 1u, 1u, 6u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_saw_mode &&
           env.present_last_mode == VK_PRESENT_MODE_FIFO_LATEST_READY_KHR);
    assert(env.present_saw_timing && env.present_last_timing.targetTime == t3 &&
           env.present_last_timing.flags ==
               VK_PRESENT_TIMING_INFO_PRESENT_AT_NEAREST_REFRESH_CYCLE_BIT_EXT);

    /* 6. Per-mode target cap intersection: MAILBOX reports abs=false while FIFO reports abs=true;
     * ensure_swapchain must still enable targets and populate sc.timing_abs from FIFO. */
    ctx.timing_abs = true;
    env.surf_has_mailbox = true;
    env.surf_fifo_abs = true;
    env.surf_fifo_rel = false;
    target.needs_rebuild = true;
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    assert(target.sc.mode_plan.create_mode == WUI_TK_VK_MODE_FIFO);
    assert(target.sc.mode_plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    assert(target.sc.mode_plan.targeted == WUI_TK_VK_MODE_FIFO);
    assert(target.sc.timing_abs && !target.sc.timing_rel);

    /* 7. Disjoint image-count bounds across MAILBOX (min=4) and FIFO (max=3): fallback restores
     * the requested initial mode (MAILBOX for synced, IMMEDIATE for unpaced) so subsequent
     * ensure_swapchain() calls do not enter a per-frame rebuild loop. */
    env.surf_has_immediate = true;
    env.surf_fifo_max_images = 3u;
    env.surf_mailbox_min_images = 4u;
    env.surf_immediate_min_images = 4u;
    target.needs_rebuild = true;
    uint32_t creates_before = env.create_swapchain_calls;
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    assert(env.create_swapchain_calls == creates_before + 1u);
    assert(env.last_create_mode == VK_PRESENT_MODE_MAILBOX_KHR);
    assert(env.last_create_min_images >= 4u);
    assert(target.sc.mode_plan.create_mode == WUI_TK_VK_MODE_MAILBOX);
    assert(target.sc.mode_plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    assert(target.sc.mode_plan.targeted == WUI_TK_VK_MODE_COUNT);
    assert(target.sc.mode_plan.unpaced == WUI_TK_VK_MODE_COUNT);
    assert(target.sc.mode_plan.switchable == WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX));
    assert(!target.sc.timing_abs && !target.sc.timing_rel);
    /* Second synced ensure_swapchain() must keep the swapchain without rebuilding. */
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    assert(env.create_swapchain_calls == creates_before + 1u);
    assert(!target.needs_rebuild);

    /* Unpaced disjoint fallback restores IMMEDIATE without a rebuild loop. */
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, true, false));
    assert(env.create_swapchain_calls == creates_before + 2u);
    assert(env.last_create_mode == VK_PRESENT_MODE_IMMEDIATE_KHR);
    assert(env.last_create_min_images >= 4u);
    assert(target.sc.mode_plan.create_mode == WUI_TK_VK_MODE_IMMEDIATE);
    assert(target.sc.mode_plan.unpaced == WUI_TK_VK_MODE_IMMEDIATE);
    assert(target.sc.mode_plan.untargeted == WUI_TK_VK_MODE_COUNT);
    assert(target.sc.mode_plan.targeted == WUI_TK_VK_MODE_COUNT);
    assert(target.sc.mode_plan.switchable == WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE));
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, true, false));
    assert(env.create_swapchain_calls == creates_before + 2u);
    assert(!target.needs_rebuild);

    wui_tk_vk_timing_stop_and_flush(&target);
    wui_tk_vk_target_destroy_swapchain(&target);
    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_relative_targets_and_reset(void) {
    stub_env env;
    env_init(&env);
    env.domains[0] = VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT;
    env.domain_ids[0] = 0u;
    env.surf_has_mailbox = true;
    env.surf_fifo_abs = false;
    env.surf_fifo_rel = true;

    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 16u);
    ctx.timing_abs = false;
    ctx.timing_rel = true;
    target.timing.waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;
    target.needs_rebuild = true;
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    /* Subtest submits > 6 presents without draining past results; widen the mock queue. */
    target.sc.timing_queue_size = 16u;
    assert(target.sc.mode_plan.create_mode == WUI_TK_VK_MODE_FIFO);
    assert(target.sc.mode_plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    assert(target.sc.mode_plan.targeted == WUI_TK_VK_MODE_FIFO);
    assert(!target.sc.timing_abs && target.sc.timing_rel);
    assert(target.sc.prev_target_ns == 0u);

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    /* 0. Untargeted present switches to MAILBOX so the next targeted present switches back. */
    assert(wui_tk_vk_present(&target, 0u, 0u, 1u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(target.sc.current_mode == WUI_TK_VK_MODE_MAILBOX);
    assert(target.sc.prev_target_ns == 0u);

    /* 1. First targeted present switches MAILBOX -> FIFO: targetTime omitted, seeds prev_target. */
    uint64_t t1 = UINT64_C(1000000000);
    hc.req_target_ns = t1;
    hc.req_extra_flags = WUI_TK_GPU_PRESENT_NEAREST;
    assert(wui_tk_vk_present(&target, 1u, 1u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert((hc.last_caps & WUI_TK_GPU_PRESENT_CAP_TARGET) != 0u);
    assert(env.present_last_timing.targetTime == 0u && env.present_last_timing.flags == 0u);
    assert(target.sc.prev_target_ns == t1);

    /* 2. Next targeted present applies relative delta T2 - T1 with RELATIVE | NEAREST. */
    uint64_t t2 = t1 + UINT64_C(20000000);
    hc.req_target_ns = t2;
    assert(wui_tk_vk_present(&target, 1u, 1u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_last_timing.targetTime == UINT64_C(20000000));
    assert(env.present_last_timing.flags ==
           (VK_PRESENT_TIMING_INFO_PRESENT_AT_RELATIVE_TIME_BIT_EXT |
            VK_PRESENT_TIMING_INFO_PRESENT_AT_NEAREST_REFRESH_CYCLE_BIT_EXT));
    assert(target.sc.prev_target_ns == t2);

    /* 3. Non-monotonic targets (== prev and strictly smaller stale target < prev) omit targetTime
     * and flags and never move prev_target_ns backwards. */
    hc.req_target_ns = t2;
    assert(wui_tk_vk_present(&target, 2u, 2u, 4u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_last_timing.targetTime == 0u && env.present_last_timing.flags == 0u);
    assert(target.sc.prev_target_ns == t2);

    hc.req_target_ns = t2 - UINT64_C(5000000);
    assert(wui_tk_vk_present(&target, 0u, 0u, 5u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_last_timing.targetTime == 0u && env.present_last_timing.flags == 0u);
    assert(target.sc.prev_target_ns == t2);

    /* 3b. A target rejected because time_domains_dirty turns true after refresh_ui_props omits
     * targetTime and does not advance prev_target_ns unapplied; once the next present refreshes
     * domains, the same target applies delta against t2. */
    uint64_t t3 = t2 + UINT64_C(20000000);
    hc.dirty_target_once = &target;
    hc.req_target_ns = t3;
    assert(wui_tk_vk_present(&target, 1u, 1u, 6u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_last_timing.targetTime == 0u && env.present_last_timing.flags == 0u);
    assert(target.sc.prev_target_ns == t2);

    hc.req_target_ns = t3;
    assert(wui_tk_vk_present(&target, 2u, 2u, 7u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_last_timing.targetTime == UINT64_C(20000000));
    assert(env.present_last_timing.flags ==
           (VK_PRESENT_TIMING_INFO_PRESENT_AT_RELATIVE_TIME_BIT_EXT |
            VK_PRESENT_TIMING_INFO_PRESENT_AT_NEAREST_REFRESH_CYCLE_BIT_EXT));
    assert(target.sc.prev_target_ns == t3);

    /* 4. Failed present preserves prev_target_ns. */
    env.next_present_result = VK_ERROR_OUT_OF_HOST_MEMORY;
    hc.req_target_ns = t3 + UINT64_C(20000000);
    assert(wui_tk_vk_present(&target, 0u, 0u, 8u, false, false, &hook) ==
           WUI_TK_VK_PRESENT_NOT_SHOWN);
    assert(target.sc.prev_target_ns == t3);

    /* 5. Untargeted present switches to MAILBOX and clears prev_target_ns. */
    hc.req_target_ns = 0u;
    hc.req_extra_flags = 0u;
    assert(wui_tk_vk_present(&target, 1u, 1u, 9u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(env.present_last_mode == VK_PRESENT_MODE_MAILBOX_KHR);
    assert(target.sc.prev_target_ns == 0u);

    /* 6. Swapchain recreation clears prev_target_ns. */
    hc.req_target_ns = t3 + UINT64_C(40000000);
    assert(wui_tk_vk_present(&target, 2u, 0u, 10u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(target.sc.prev_target_ns == t3 + UINT64_C(40000000));
    target.needs_rebuild = true;
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    assert(target.sc.prev_target_ns == 0u);

    wui_tk_vk_timing_stop_and_flush(&target);
    wui_tk_vk_target_destroy_swapchain(&target);
    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_vrr_timing_props_and_x11_override(void) {
    stub_env env;
    env_init(&env);
    const uint64_t p144 = UINT64_C(6944444);
    env.timing_refresh_duration = p144;
    env.timing_refresh_interval = UINT64_MAX;
    env.timing_props_counter = 1u;

    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 8u);
    target.timing.waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;
    target.sc.timing_abs = true;

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true, .refresh_hint_ns = UINT64_C(16666667) };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    /* 1. VRR: refreshInterval == UINT64_MAX -> info.rate and report both VARIABLE_RATE. */
    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(hc.last_rate == WUI_TK_HOST_PRESENT_VARIABLE_RATE);
    assert(hc.last_refresh_ns == (uint32_t)p144);

    uint64_t t0 = UINT64_C(10000000000);
    stub_past_batch b1 = {
        .result = VK_SUCCESS,
        .timing_props_counter = 2u,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 1u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = t0,
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b1);
    wui_tk_vk_timing_collect_inline(&target);
    assert(log_count(&log) == 1u);
    wui_tk_gpu_present_report r0 = {0};
    assert(log_get(&log, 0u, &r0));
    assert((r0.info.flags & WUI_TK_HOST_PRESENT_VARIABLE_RATE) != 0u);
    assert((r0.info.flags & WUI_TK_HOST_PRESENT_FIXED_RATE) == 0u);
    assert(r0.info.refresh_ns == (uint32_t)p144);

    /* X11 override: host rewrites VRR Vulkan report to ESTIMATED | FIXED_RATE and resets pacer
     * with FIXED_RATE_ONLY -> pacer plans a FIXED grid at refreshDuration with NEAREST. */
    wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, UINT64_C(16666667), WUI_TK_HOST_PACER_FIXED_RATE_ONLY);
    wui_tk_host_presentation x11_info = r0.info;
    x11_info.flags &= ~(WUI_TK_HOST_PRESENT_VARIABLE_RATE | WUI_TK_HOST_PRESENT_VSYNC |
                        WUI_TK_HOST_PRESENT_HW_CLOCK | WUI_TK_HOST_PRESENT_HW_COMPLETION);
    x11_info.flags |= WUI_TK_HOST_PRESENT_FIXED_RATE | WUI_TK_HOST_PRESENT_ESTIMATED;
    wui_tk_host_note_presentation(&pacer, &(wui_tk_host_pacer_sample){
        .frame_start_ns = t0 - UINT64_C(5000000),
        .submit_ns = t0 - UINT64_C(3000000),
        .presented_ns = t0,
        .refresh_ns = x11_info.refresh_ns,
        .flags = x11_info.flags,
    });
    wui_tk_host_frame_plan fplan = {0};
    wui_tk_host_plan_frame(&pacer, t0 + UINT64_C(1000000), WUI_TK_HOST_FRAME_CONTINUOUS,
                           WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET,
                           0u, &fplan);
    assert(fplan.flags == WUI_TK_GPU_PRESENT_NEAREST);
    assert(fplan.target_ns > t0 && (fplan.target_ns - t0) % p144 == 0u);

    /* 2. Dynamic timingPropertiesCounter bump: VRR with refreshDuration == 0 still sets
     * VARIABLE_RATE in info and falls back to hint for report refresh_ns. */
    env.timing_refresh_duration = 0u;
    env.timing_refresh_interval = UINT64_MAX;
    env.timing_props_counter = 2u;
    assert(wui_tk_vk_present(&target, 1u, 1u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(hc.last_rate == WUI_TK_HOST_PRESENT_VARIABLE_RATE && hc.last_refresh_ns == 0u);

    /* 3. Counter bump to FIXED, then stepped UNKNOWN. */
    env.timing_refresh_duration = UINT64_C(16666667);
    env.timing_refresh_interval = UINT64_C(16666667);
    env.timing_props_counter = 3u;
    atomic_store_explicit(&target.timing.timing_props_dirty, true, memory_order_release);
    assert(wui_tk_vk_present(&target, 2u, 2u, 4u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(hc.last_rate == WUI_TK_HOST_PRESENT_FIXED_RATE &&
           hc.last_refresh_ns == UINT32_C(16666667));

    env.timing_refresh_duration = UINT64_C(16666667);
    env.timing_refresh_interval = UINT64_C(33333334);
    env.timing_props_counter = 4u;
    atomic_store_explicit(&target.timing.timing_props_dirty, true, memory_order_release);
    assert(wui_tk_vk_present(&target, 0u, 0u, 5u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(hc.last_rate == 0u && hc.last_refresh_ns == UINT32_C(16666667));

    wui_tk_vk_timing_stop_and_flush(&target);
    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_calibration_ttl_reuse_expiry_and_invalidation(void) {
    stub_env env;
    env_init(&env);
    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 16u);
    target.timing.waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;
    target.timing.test_cal_ttl_ns = UINT64_C(40000000); /* 40 ms TTL */

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    /* 1. Initial calibration caches both QUEUE_OPERATIONS_END and display_stage. */
    env.cal_samples[0] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1000250000), /* +250us */
        .max_deviation = UINT64_C(20000), .result = VK_SUCCESS,
    };
    env.cal_sample_count = 1u;
    env.cal_sample_idx = 0u;

    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b1 = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 1u,
            .domain = VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT,
            .domain_id = 42u,
            .stage_count = 2u,
            .stages = {
                { .stage = VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT, .time = UINT64_C(4000000000) },
                { .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT, .time = UINT64_C(5000000000) },
            },
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b1);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 2u);
    wui_tk_gpu_present_report r0 = {0};
    assert(log_get(&log, 0u, &r0));
    assert(!r0.info.discarded);
    assert(r0.queue_done_ns == UINT64_C(4000250000));
    assert(r0.info.presented_ns == UINT64_C(5000250000));

    /* 2. Second batch within TTL reuses cached offsets for both stages with zero cal calls. */
    assert(wui_tk_vk_present(&target, 1u, 1u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b2 = b1;
    b2.items[0].present_id = 2u;
    b2.items[0].stages[0].time = UINT64_C(4100000000);
    b2.items[0].stages[1].time = UINT64_C(5100000000);
    env_push_past(&env, &b2);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 2u);
    wui_tk_gpu_present_report r1 = {0};
    assert(log_get(&log, 1u, &r1));
    assert(r1.queue_done_ns == UINT64_C(4100250000));
    assert(r1.info.presented_ns == UINT64_C(5100250000));

    /* 3. Domain-ID mismatch misses cache and populates an independent slot. */
    env.cal_samples[0] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1000400000), /* +400us */
        .max_deviation = UINT64_C(20000), .result = VK_SUCCESS,
    };
    env.cal_sample_idx = 0u;
    assert(wui_tk_vk_present(&target, 2u, 2u, 4u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b3 = b1;
    b3.items[0].present_id = 3u;
    b3.items[0].domain_id = 43u;
    env_push_past(&env, &b3);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 4u);
    wui_tk_gpu_present_report r2 = {0};
    assert(log_get(&log, 2u, &r2));
    assert(r2.queue_done_ns == UINT64_C(4000400000));
    assert(r2.info.presented_ns == UINT64_C(5000400000));

    /* Returning to domain_id 42 within TTL still hits the 4-entry cache. */
    assert(wui_tk_vk_present(&target, 0u, 0u, 5u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b4 = b1;
    b4.items[0].present_id = 4u;
    env_push_past(&env, &b4);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 4u);
    wui_tk_gpu_present_report r3 = {0};
    assert(log_get(&log, 3u, &r3));
    assert(r3.info.presented_ns == UINT64_C(5000250000));

    /* 4. TTL expiry forces fresh calibration with the updated offset. */
    sleep_ms(55u);
    env.cal_samples[0] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1000600000), /* +600us */
        .max_deviation = UINT64_C(20000), .result = VK_SUCCESS,
    };
    env.cal_sample_idx = 0u;
    assert(wui_tk_vk_present(&target, 1u, 1u, 6u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b5 = b1;
    b5.items[0].present_id = 5u;
    env_push_past(&env, &b5);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 6u);
    wui_tk_gpu_present_report r4 = {0};
    assert(log_get(&log, 4u, &r4));
    assert(r4.queue_done_ns == UINT64_C(4000600000));
    assert(r4.info.presented_ns == UINT64_C(5000600000));

    /* 5. timeDomainsCounter bump immediately invalidates the cache even within TTL. */
    env.cal_samples[0] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1000700000), /* +700us */
        .max_deviation = UINT64_C(20000), .result = VK_SUCCESS,
    };
    env.cal_sample_idx = 0u;
    assert(wui_tk_vk_present(&target, 2u, 2u, 7u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b6 = b1;
    b6.time_domains_counter = 5u;
    b6.items[0].present_id = 6u;
    env_push_past(&env, &b6);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 8u);
    assert(atomic_load_explicit(&target.timing.time_domains_dirty, memory_order_acquire));
    wui_tk_gpu_present_report r5 = {0};
    assert(log_get(&log, 5u, &r5));
    assert(r5.info.presented_ns == UINT64_C(5000700000));

    /* UI refresh clears dirty and keeps the cache invalidated so the next batch re-calibrates. */
    env.domains_counter = 5u;
    wui_tk_vk_timing_refresh_ui_props(&target);
    assert(!atomic_load_explicit(&target.timing.time_domains_dirty, memory_order_acquire));
    env.cal_samples[0] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1000800000), /* +800us */
        .max_deviation = UINT64_C(20000), .result = VK_SUCCESS,
    };
    env.cal_sample_idx = 0u;
    assert(wui_tk_vk_present(&target, 0u, 0u, 8u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b7 = b1;
    b7.time_domains_counter = 5u;
    b7.items[0].present_id = 7u;
    env_push_past(&env, &b7);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 10u);
    wui_tk_gpu_present_report r6 = {0};
    assert(log_get(&log, 6u, &r6));
    assert(r6.info.presented_ns == UINT64_C(5000800000));

    /* 6. Swapchain recreation starts with an empty calibration cache even within TTL. */
    target.needs_rebuild = true;
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    env.cal_samples[0] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1000900000), /* +900us */
        .max_deviation = UINT64_C(20000), .result = VK_SUCCESS,
    };
    env.cal_sample_idx = 0u;
    assert(wui_tk_vk_present(&target, 0u, 0u, 9u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    stub_past_batch b8 = b1;
    b8.time_domains_counter = 5u;
    b8.items[0].swapchain = target.sc.swapchain;
    b8.items[0].present_id = 8u;
    env_push_past(&env, &b8);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 12u);
    wui_tk_gpu_present_report r7 = {0};
    assert(log_get(&log, 7u, &r7));
    assert(r7.info.presented_ns == UINT64_C(5000900000));

    /* 7. Retired swapchain: timeDomainsCounter bump invalidates the retired chain's cache
     * without marking the new active swapchain dirty, then subsequent grace batches reuse
     * the refreshed retired cache within TTL. */
    target.timing.test_cal_ttl_ns = UINT64_C(500000000); /* 500 ms TTL */
    VkSwapchainKHR retiring_sc = target.sc.swapchain;
    assert(wui_tk_vk_present(&target, 1u, 1u, 10u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(wui_tk_vk_present(&target, 2u, 2u, 11u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    target.needs_rebuild = true;
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    assert(target.retire_count == 1u);
    assert(target.retired[0].swapchain == retiring_sc);
    assert(target.retired[0].time_domains_counter == 5u);

    env.cal_samples[0] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1001100000), /* +1100us */
        .max_deviation = UINT64_C(20000), .result = VK_SUCCESS,
    };
    env.cal_sample_count = 1u;
    env.cal_sample_idx = 0u;
    stub_past_batch b9 = b1;
    b9.time_domains_counter = 6u;
    b9.items[0].swapchain = retiring_sc;
    b9.items[0].present_id = 9u;
    env_push_past(&env, &b9);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 14u);
    assert(target.retire_count == 1u);
    assert(target.retired[0].time_domains_counter == 6u);
    assert(!atomic_load_explicit(&target.timing.time_domains_dirty, memory_order_acquire));
    wui_tk_gpu_present_report r8 = {0};
    assert(log_get(&log, 8u, &r8));
    assert(r8.queue_done_ns == UINT64_C(4001100000));
    assert(r8.info.presented_ns == UINT64_C(5001100000));

    stub_past_batch b10 = b1;
    b10.time_domains_counter = 6u;
    b10.items[0].swapchain = retiring_sc;
    b10.items[0].present_id = 10u;
    env_push_past(&env, &b10);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 14u);
    wui_tk_gpu_present_report r9 = {0};
    assert(log_get(&log, 9u, &r9));
    assert(r9.queue_done_ns == UINT64_C(4001100000));
    assert(r9.info.presented_ns == UINT64_C(5001100000));

    /* 8. Multi-pass VK_INCOMPLETE collection resets the per-call batch_cal table when
     * timeDomainsCounter changes between pass 0 and pass 1. */
    assert(wui_tk_vk_present(&target, 0u, 0u, 12u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(wui_tk_vk_present(&target, 1u, 1u, 13u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    env.cal_samples[0] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1001200000), /* +1200us */
        .max_deviation = UINT64_C(20000), .result = VK_SUCCESS,
    };
    env.cal_samples[1] = env.cal_samples[0];
    env.cal_samples[2] = (stub_cal_sample){
        .ts_other = UINT64_C(1000000000), .ts_host = UINT64_C(1001500000), /* +1500us */
        .max_deviation = UINT64_C(20000), .result = VK_SUCCESS,
    };
    env.cal_samples[3] = env.cal_samples[2];
    env.cal_sample_count = 4u;
    env.cal_sample_idx = 0u;

    stub_past_batch b11 = b1;
    b11.result = VK_INCOMPLETE;
    b11.time_domains_counter = 5u;
    b11.items[0].swapchain = target.sc.swapchain;
    b11.items[0].present_id = 11u;
    stub_past_batch b12 = b1;
    b12.result = VK_SUCCESS;
    b12.time_domains_counter = 6u;
    b12.items[0].swapchain = target.sc.swapchain;
    b12.items[0].present_id = 12u;
    env_push_past(&env, &b11);
    env_push_past(&env, &b12);
    wui_tk_vk_timing_collect_inline(&target);
    assert(env.cal_calls == 18u);
    assert(atomic_load_explicit(&target.timing.time_domains_dirty, memory_order_acquire));
    wui_tk_gpu_present_report r10 = {0};
    assert(log_get(&log, 10u, &r10));
    assert(r10.queue_done_ns == UINT64_C(4001200000));
    assert(r10.info.presented_ns == UINT64_C(5001200000));
    wui_tk_gpu_present_report r11 = {0};
    assert(log_get(&log, 11u, &r11));
    assert(r11.queue_done_ns == UINT64_C(4001500000));
    assert(r11.info.presented_ns == UINT64_C(5001500000));

    wui_tk_vk_timing_stop_and_flush(&target);
    wui_tk_vk_target_destroy_swapchain(&target);
    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);
}

static void test_waiter_active_inline_collect_skip_and_fallbacks(void) {
    stub_env env;
    env_init(&env);
    env.wait2_block_until_release = true;
    env.wait2_result = VK_SUCCESS;

    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, true, 2u); /* timing_queue_size == 2 */

    report_log log;
    log_init(&log);
    hook_ctx hc = { .log = &log, .track = true };
    wui_tk_gpu_present_hook hook = { test_prepare, test_report, &hc };

    /* 1. Waiter active, outstanding (1) < queue_size (2), retire_count == 0 -> skips inline. */
    assert(wui_tk_vk_present(&target, 0u, 0u, 2u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    while (!atomic_load_explicit(&env.wait2_in_call, memory_order_acquire)) {
        sleep_ms(1u);
    }
    uint32_t past_before = atomic_load_explicit(&env.past_calls, memory_order_acquire);
    for (int i = 0; i < 5; i++) {
        wui_tk_vk_timing_frame_start(&target);
    }
    assert(atomic_load_explicit(&env.past_calls, memory_order_acquire) == past_before);

    /* 2. Queue full (outstanding == 2 == queue_size): F9 protection forces inline collect. */
    assert(wui_tk_vk_present(&target, 1u, 1u, 3u, false, false, &hook) == WUI_TK_VK_PRESENT_SHOWN);
    assert(atomic_load_explicit(&target.timing.active_outstanding_timed, memory_order_acquire) == 2u);
    uint64_t shown_t = wui_tk_time_now_ns();
    stub_past_batch b1 = {
        .result = VK_SUCCESS,
        .count = 1u,
        .items = {{
            .swapchain = target.sc.swapchain,
            .present_id = 1u,
            .domain = WUI_TK_VK_HOST_TIME_DOMAIN,
            .domain_id = 7u,
            .stage_count = 1u,
            .stages = {{
                .stage = VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                .time = shown_t,
            }},
            .complete = VK_TRUE,
        }},
    };
    env_push_past(&env, &b1);
    wui_tk_vk_timing_frame_start(&target);
    uint32_t past_after_full = atomic_load_explicit(&env.past_calls, memory_order_acquire);
    assert(past_after_full > past_before);
    assert(log_count(&log) == 1u);
    assert(atomic_load_explicit(&target.timing.active_outstanding_timed, memory_order_acquire) == 1u);

    /* Once below full again, frame_start resumes skipping inline collection. */
    wui_tk_vk_timing_frame_start(&target);
    assert(atomic_load_explicit(&env.past_calls, memory_order_acquire) == past_after_full);

    /* 3. Retired swapchain present (retire_count > 0): U5=b forces inline collect. */
    target.needs_rebuild = true;
    assert(wui_tk_vk_target_ensure_swapchain(&target, 320u, 200u, false, false));
    assert(target.retire_count == 1u);
    uint32_t past_before_retire = atomic_load_explicit(&env.past_calls, memory_order_acquire);
    wui_tk_vk_timing_frame_start(&target);
    assert(atomic_load_explicit(&env.past_calls, memory_order_acquire) > past_before_retire);

    atomic_store_explicit(&env.wait2_release, true, memory_order_release);
    wui_tk_vk_timing_stop_and_flush(&target);
    wui_tk_vk_target_destroy_swapchain(&target);
    wui_tk_vk_timing_destroy(&target);
    log_destroy(&log);
    env_destroy(&env);

    /* 4. Non-AUTO waiter modes and !uses_present_wait2 never skip inline collection. */
    const uint32_t modes[3] = {
        WUI_TK_VK_WAITER_INLINE_ONLY,
        WUI_TK_VK_WAITER_FALLBACK,
        WUI_TK_VK_WAITER_AUTO,
    };
    const bool wait2_flags[3] = { true, true, false };
    for (int k = 0; k < 3; k++) {
        stub_env env2;
        env_init(&env2);
        wui_tk_gpu_context ctx2;
        wui_tk_gpu_target target2;
        setup_target(&ctx2, &target2, wait2_flags[k], 6u);
        target2.timing.waiter_mode = modes[k];
        target2.timing.test_slice_ns = UINT64_C(200000000);
        report_log log2;
        log_init(&log2);
        hook_ctx hc2 = { .log = &log2, .track = true };
        wui_tk_gpu_present_hook hook2 = { test_prepare, test_report, &hc2 };

        assert(wui_tk_vk_present(&target2, 0u, 0u, 2u, false, false, &hook2) ==
               WUI_TK_VK_PRESENT_SHOWN);
        uint32_t before = atomic_load_explicit(&env2.past_calls, memory_order_acquire);
        wui_tk_vk_timing_frame_start(&target2);
        assert(atomic_load_explicit(&env2.past_calls, memory_order_acquire) > before);

        wui_tk_vk_timing_stop_and_flush(&target2);
        wui_tk_vk_timing_destroy(&target2);
        log_destroy(&log2);
        env_destroy(&env2);
    }
}

static void test_observed_completed_serial_reuse(void) {
    stub_env env;
    env_init(&env);
    wui_tk_gpu_context ctx;
    wui_tk_gpu_target target;
    setup_target(&ctx, &target, false, 6u);
    ctx.frame_semaphore = (VkSemaphore)(uintptr_t)0x900u;
    ctx.vk.AcquireNextImageKHR = stub_acquire_next_image;

    wui_tk_vk_swapchain *sc = &target.sc;
    sc->views[0] = (VkImageView)(uintptr_t)0x400u;
    sc->views_ready = 1u;
    sc->acquire_count = 3u;
    for (uint32_t i = 0u; i < 3u; i++) {
        sc->acquire_sems[i] = (VkSemaphore)(uintptr_t)(0x500u + i);
        sc->acquire_gate_serial[i] = 5u + i;
        sc->acquire_in_flight[i] = false;
    }
    for (uint32_t i = 0u; i < 3u; i++) {
        sc->present_slots[i].state = WUI_TK_VK_PSLOT_SERIAL;
        sc->present_slots[i].gate_serial = 5u + i;
    }

    /* 1. Cached observed_completed >= gate satisfies both acquire_image and acquire_present_slot
     * with zero vkGetSemaphoreCounterValue queries. */
    uint64_t observed = 5u;
    uint32_t img = 0u, acq = 0u, pslot = 0u;
    VkResult vr = VK_SUCCESS;
    assert(wui_tk_vk_acquire_image(&target, 0u, &observed, &img, &acq, &vr));
    assert(acq == 0u && vr == VK_SUCCESS);
    assert(wui_tk_vk_acquire_present_slot(&target, img, &observed, &pslot));
    assert(pslot == 0u);
    assert(atomic_load_explicit(&env.sem_counter_calls, memory_order_acquire) == 0u);

    /* 2. Stale observed_completed refreshes once on acquire_image and propagates the new value
     * to acquire_present_slot without a second query. */
    env.sem_counter_val = 6u;
    sc->acquire_in_flight[0] = false;
    sc->acquire_gate_serial[0] = 6u;
    sc->present_slots[0].state = WUI_TK_VK_PSLOT_SERIAL;
    sc->present_slots[0].gate_serial = 6u;
    observed = 4u;
    assert(wui_tk_vk_acquire_image(&target, 0u, &observed, &img, &acq, &vr));
    assert(observed == 6u);
    assert(atomic_load_explicit(&env.sem_counter_calls, memory_order_acquire) == 1u);
    assert(wui_tk_vk_acquire_present_slot(&target, img, &observed, &pslot));
    assert(atomic_load_explicit(&env.sem_counter_calls, memory_order_acquire) == 1u);

    wui_tk_vk_timing_destroy(&target);
    env_destroy(&env);
}

int main(void) {
    test_formulas_and_qpc();
    test_partial_out_of_order_and_duplicate();
    test_timeout_hung_and_late_result_slot_accounting();
    test_ring_full_untracked_no_rebuild();
    test_switch_to_newest_id_after_timeout();
    test_present_and_wait_error_rows();
    test_detach_without_waiting_and_u5b_grace_collection();
    test_retire_list_eviction_waits_for_busy_chain();
    test_wait2_out_of_date_after_detach_preserves_u5b_grace();
    test_submitting_resolves_on_concurrent_loss();
    test_target_destroy_joins_within_slice();
    test_received_ns_refresh_hint_and_counters();
    test_calibration_offsets_deviation_and_seqlock();
    test_calibration_ttl_reuse_expiry_and_invalidation();
    test_waiter_active_inline_collect_skip_and_fallbacks();
    test_observed_completed_serial_reuse();
    test_fallback_collector_without_present_wait2();
    test_target_encoding_and_qpc();
    test_mailbox_fifo_switch_and_flr_targets();
    test_relative_targets_and_reset();
    test_vrr_timing_props_and_x11_override();
    puts("vk_timing_ring_test: all cases passed");
    return 0;
}
